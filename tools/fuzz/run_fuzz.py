#!/usr/bin/env python3
"""Runs the libFuzzer targets of tests/fuzz one after another (Linux, clang).

    python3 -I tools/fuzz/run_fuzz.py [--time 300] [--jobs 8] [--build] [target ...]

--build configures and builds the preset linux-fuzz first (WPLUS_QT_DIR: the Qt to use, e.g.
~/Qt/6.8.3/gcc_64; WPLUS_CLANG_FLAGS: extra clang flags, found by itself when empty). Each
target starts from its corpus in build/linux-fuzz/corpus/<target> (kept between runs) plus its
seed folders in assets-test. Findings (crashes, timeouts, out-of-memory) land in
build/linux-fuzz/findings/<target>/; reproduce one with
    WPLUS_FUZZ_TARGET=<target> build/linux-fuzz/wplus_fuzz <file>
and, once fixed, copy it to tests/fuzz/findings/<target>/, where the CTest wplus_fuzz_replay
runs it in every build.

Runs on CPUs 2-31 (CPU 0/1 of this machine compute wrongly at times) under a memory limit.
"""
import argparse
import glob
import os
import shutil
import subprocess
import sys
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BUILD = os.path.join(ROOT, "build", "linux-fuzz")
FUZZER = os.path.join(BUILD, "wplus_fuzz")
ASSETS = os.path.join(ROOT, "assets-test")
# The same folders as tests/fuzz/CMakeLists.txt gives wplus_fuzz_replay.
SEEDS = {
    "archive": ["archives"],
    "decoder": [],
    "binary": ["binary-formats"],
    "executable": ["binary-formats", "disassembly", "hashes"],
    "disassembler": ["disassembly"],
    "encoding": ["samples"],
    "text": ["samples", "api", "markdown-demo"],
    "languages": ["languages"],
    "yara": ["languages"],
    "template": ["templates"],
    "userfiles": [],
    "network": [],
}
TARGETS = list(SEEDS)
# Text targets: long inputs only make each run slower.
MAX_LEN = {"text": 65536, "languages": 65536, "yara": 65536, "template": 65536, "userfiles": 262144, "encoding": 262144, "network": 65536}


def clang_flags():
    """clang picks the newest GCC folder, which may lack libstdc++: point it at one that has it."""
    for d in sorted(glob.glob("/usr/lib/gcc/x86_64-linux-gnu/*"),
                    key=lambda p: [int(x) for x in os.path.basename(p).split(".") if x.isdigit()], reverse=True):
        if glob.glob(f"/usr/include/c++/{os.path.basename(d)}/vector"):
            return f"--gcc-install-dir={d}"
    return ""


def build():
    env = dict(os.environ, WPLUS_CLANG_FLAGS=os.environ.get("WPLUS_CLANG_FLAGS") or clang_flags())
    subprocess.run(["cmake", "--preset", "linux-fuzz"], cwd=ROOT, env=env, check=True, stdout=subprocess.DEVNULL)
    subprocess.run(["taskset", "-c", "2-31", "cmake", "--build", "--preset", "linux-fuzz"], cwd=ROOT, env=env, check=True)


def seed_folders(target):
    """Seed folders; the decoder target gets the packed streams of the archive samples."""
    folders = [os.path.join(ASSETS, s) for s in SEEDS[target]]
    if target == "decoder":
        out = os.path.join(BUILD, "decoder_seeds")
        subprocess.run([os.path.join(BUILD, "wplus_fuzz_replay"), "--decoder-seeds", os.path.join(ASSETS, "archives"), out],
                       env=dict(os.environ, QT_QPA_PLATFORM="offscreen", ASAN_OPTIONS="detect_leaks=0"),
                       stdout=subprocess.DEVNULL, check=False)
        folders.append(out)
    return [f for f in folders if os.path.isdir(f)]


def run(target, seconds, jobs, memory_gb):
    corpus = os.path.join(BUILD, "corpus", target)
    findings = os.path.join(BUILD, "findings", target)
    os.makedirs(corpus, exist_ok=True)
    os.makedirs(findings, exist_ok=True)
    before = set(os.listdir(findings))
    max_len = MAX_LEN.get(target, 1048576)
    cmd = ["systemd-run", "--user", "--scope", "-q", "-p", f"MemoryMax={memory_gb}G", "-p", "MemorySwapMax=0",
           "taskset", "-c", "2-31", FUZZER, f"-max_total_time={seconds}", f"-fork={jobs}", "-ignore_crashes=1",
           "-ignore_timeouts=1", "-ignore_ooms=1", "-rss_limit_mb=2048", "-malloc_limit_mb=2048", "-timeout=20",
           f"-max_len={max_len}", f"-artifact_prefix={findings}/", corpus, *seed_folders(target)]
    env = dict(os.environ, WPLUS_FUZZ_TARGET=target, QT_QPA_PLATFORM="offscreen",
               WPLUS_DICTIONARY_DIR="none", WPLUS_SCHEMA_DIR="none", WPLUS_NO_NETWORK="1", WPLUS_ARCHIVE_TOOLS="none",
               ASAN_OPTIONS="detect_leaks=0:allocator_may_return_null=1",
               UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1")
    log = os.path.join(BUILD, f"fuzz_{target}.log")
    start = time.time()
    with open(log, "w") as out:
        subprocess.run(cmd, env=env, stdout=out, stderr=subprocess.STDOUT)
    new = sorted(set(os.listdir(findings)) - before)
    print(f"{target:12s} {time.time() - start:6.0f} s  corpus {len(os.listdir(corpus)):6d}  new findings {len(new)}"
          + (": " + ", ".join(new) if new else ""), flush=True)
    return new


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("targets", nargs="*", default=TARGETS)
    ap.add_argument("--time", type=int, default=300, help="seconds per target")
    ap.add_argument("--jobs", type=int, default=8, help="parallel fuzzing processes")
    ap.add_argument("--memory", type=int, default=24, help="memory limit for all of them in GB")
    ap.add_argument("--build", action="store_true")
    args = ap.parse_args()
    unknown = [t for t in args.targets if t not in SEEDS]
    if unknown:
        ap.error("unknown targets: " + ", ".join(unknown) + "; known: " + ", ".join(TARGETS))
    if args.build or not os.path.exists(FUZZER):
        build()
    if not os.path.exists(FUZZER):
        sys.exit(f"{FUZZER} is missing: build the preset linux-fuzz")
    total = 0
    for t in args.targets:
        total += len(run(t, args.time, args.jobs, args.memory))
    print(f"{total} new findings" + (f" in {os.path.join(BUILD, 'findings')}" if total else ""))
    return 1 if total else 0


if __name__ == "__main__":
    sys.exit(main())
