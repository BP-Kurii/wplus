#!/usr/bin/env bash
# Linux build and tests with a memory guard: a full rebuild with many compilers made an 8 GB WSL VM hang.
#
#   bash tools/linux/guarded_run.sh [build preset] [test preset]   (default: linux linux-quick)
#
# Runs inside WSL. A guard checks the free memory every 5 s; below WPLUS_MIN_FREE_MB (default
# 700) it stops the compilers and tests before the VM runs out of memory and stops answering.
# Every 30 s a "heartbeat" line shows the free memory and how many compilers/tests run, so the
# watchdog on the Windows side (tools/linux/run_linux.py) sees that the run is alive.
# Exit codes: 0 ok, 1 build or tests failed, 3 stopped by the memory guard, 4 a phase timed out.

set -u
cd "$(dirname "$0")/../.." || exit 1

BUILD_PRESET=${1:-linux}
TEST_PRESET=${2:-linux-quick}
MIN_FREE_MB=${WPLUS_MIN_FREE_MB:-700}
BUILD_TIMEOUT=${WPLUS_BUILD_TIMEOUT:-7200} # seconds
TEST_TIMEOUT=${WPLUS_TEST_TIMEOUT:-3600}
MARKER=build/linux-guard.stopped
rm -f "$MARKER"

free_mb() { awk '/MemAvailable/ { print int($2 / 1024) }' /proc/meminfo; }
stamp() { date +%H:%M:%S; }

guard() {
    local beat=0
    while sleep 5; do
        local free
        free=$(free_mb)
        if [ "$free" -lt "$MIN_FREE_MB" ]; then
            echo "[$(stamp)] WATCHDOG: only ${free} MB free (limit ${MIN_FREE_MB} MB): stopping compilers and tests"
            echo "$free" > "$MARKER"
            pkill -TERM -x ninja; pkill -TERM -x cc1plus; pkill -TERM -x ctest; pkill -TERM -f '/tests/tst_'
            sleep 3
            pkill -KILL -x cc1plus; pkill -KILL -f '/tests/tst_'
            return
        fi
        beat=$((beat + 1))
        if [ $((beat % 6)) -eq 0 ]; then
            echo "[$(stamp)] heartbeat: ${free} MB free, $(pgrep -cx cc1plus) compilers, $(pgrep -cf '/tests/tst_') tests"
        fi
    done
}

guard &
GUARD=$!
trap 'kill $GUARD 2>/dev/null' EXIT

stopped() { [ -f "$MARKER" ]; }

echo "[$(stamp)] configure ($BUILD_PRESET)"
cmake --preset "$BUILD_PRESET" > /dev/null || exit 1

echo "[$(stamp)] build ($BUILD_PRESET)"
timeout "$BUILD_TIMEOUT" cmake --build --preset "$BUILD_PRESET" 2>&1 | grep -E "error|FAILED|warning:"
BUILD_STATUS=${PIPESTATUS[0]}
stopped && { echo "[$(stamp)] RESULT: stopped by the memory guard during the build"; exit 3; }
[ "$BUILD_STATUS" -eq 124 ] && { echo "[$(stamp)] RESULT: the build took longer than ${BUILD_TIMEOUT} s"; exit 4; }
[ "$BUILD_STATUS" -ne 0 ] && { echo "[$(stamp)] RESULT: build failed ($BUILD_STATUS)"; exit 1; }

echo "[$(stamp)] tests ($TEST_PRESET)"
# The API tests talk to a test server on 127.0.0.1. With networkingMode=mirrored, loopback TCP
# does not work in WSL at all: then they are left out, with a note.
EXCLUDE=()
if ! python3 -c "
import socket, threading
s = socket.socket(); s.bind(('127.0.0.1', 0)); s.listen(1)
threading.Thread(target=lambda: s.accept()[0].close(), daemon=True).start()
socket.create_connection(s.getsockname(), timeout=3).close()" 2>/dev/null; then
    echo "[$(stamp)] NOTE: loopback TCP does not work in this VM (networkingMode=mirrored): the tst_api* tests are skipped"
    EXCLUDE=(-E '^tst_api')
fi
QT_QPA_PLATFORM=offscreen timeout "$TEST_TIMEOUT" ctest --preset "$TEST_PRESET" "${EXCLUDE[@]}" 2>&1 | grep -E "Failed|\*\*\*|Timeout|tests passed|tests failed|Total Test time"
TEST_STATUS=${PIPESTATUS[0]}
stopped && { echo "[$(stamp)] RESULT: stopped by the memory guard during the tests"; exit 3; }
[ "$TEST_STATUS" -eq 124 ] && { echo "[$(stamp)] RESULT: the tests took longer than ${TEST_TIMEOUT} s"; exit 4; }
[ "$TEST_STATUS" -ne 0 ] && { echo "[$(stamp)] RESULT: tests failed"; exit 1; }
echo "[$(stamp)] RESULT: ok"
exit 0
