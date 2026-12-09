"""Runs the Linux build and tests in WSL under a watchdog (a full rebuild once made the VM hang).

    python -I tools/linux/run_linux.py [build preset] [test preset]     (default: linux linux-quick)

Inside the VM, tools/linux/guarded_run.sh stops the build before memory runs out. This side
watches the VM itself: every 30 s it asks the VM for a sign of life (with a time limit). If the
VM does not answer for WPLUS_WSL_HANG_MINUTES (default 3) in a row, or the run prints nothing for
WPLUS_SILENCE_MINUTES (default 20), the run is stopped and the VM shut down with
`wsl --shutdown` (that ends every WSL program). The whole run is limited to
WPLUS_TOTAL_MINUTES (default 180). The output goes to build/linux-run.log and to the console.
Exit codes: those of guarded_run.sh, or 5 when the watchdog stopped a hung VM, 6 total timeout.
"""
import os
import subprocess
import sys
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LOG = os.path.join(ROOT, 'build', 'linux-run.log')
WSL_ROOT = '/mnt/' + ROOT[0].lower() + ROOT[2:].replace('\\', '/')


def minutes(name, default):
    try:
        return float(os.environ.get(name, default))
    except ValueError:
        return float(default)


def environment():
    env = dict(os.environ)
    env['WSL_UTF8'] = '1'  # wsl.exe's own messages in UTF-8, not UTF-16
    return env


def vm_answers():
    try:
        result = subprocess.run(['wsl.exe', '-e', 'true'], timeout=30, capture_output=True, env=environment())
        return result.returncode == 0
    except subprocess.TimeoutExpired:
        return False


def log(handle, text):
    line = time.strftime('[%H:%M:%S] ') + text
    print(line, flush=True)
    handle.write(line + '\n')
    handle.flush()


def main():
    build_preset = sys.argv[1] if len(sys.argv) > 1 else 'linux'
    test_preset = sys.argv[2] if len(sys.argv) > 2 else 'linux-quick'
    hang_limit = minutes('WPLUS_WSL_HANG_MINUTES', 3) * 60
    silence_limit = minutes('WPLUS_SILENCE_MINUTES', 20) * 60
    total_limit = minutes('WPLUS_TOTAL_MINUTES', 180) * 60
    os.makedirs(os.path.dirname(LOG), exist_ok=True)

    with open(LOG, 'w', encoding='utf-8') as handle:
        log(handle, f'watchdog: {build_preset} / {test_preset} in {WSL_ROOT}')
        process = subprocess.Popen(
            ['wsl.exe', '-e', 'bash', f'{WSL_ROOT}/tools/linux/guarded_run.sh', build_preset, test_preset],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=environment())

        started = time.monotonic()
        state = {'last_output': started}
        lock = threading.Lock()

        def read():  # a thread: pipes cannot be read without blocking on Windows
            for line in process.stdout:
                text = line.decode('utf-8', 'replace').rstrip()
                with lock:
                    state['last_output'] = time.monotonic()
                    if text:
                        print(text, flush=True)
                        handle.write(text + '\n')
                        handle.flush()

        reader = threading.Thread(target=read, daemon=True)
        reader.start()
        last_answer = started
        last_probe = 0.0

        while process.poll() is None:
            now = time.monotonic()
            if now - last_probe >= 30:
                last_probe = now
                if vm_answers():
                    last_answer = now
            with lock:
                last_output = state['last_output']
            reason = None
            if now - last_answer >= hang_limit:
                reason = f'the VM has not answered for {int((now - last_answer) / 60)} min'
            elif now - last_output >= silence_limit:
                reason = f'no output for {int((now - last_output) / 60)} min'
            elif now - started >= total_limit:
                reason = f'the run took longer than {int(total_limit / 60)} min'
            if reason:
                with lock:
                    log(handle, f'WATCHDOG: {reason}: stopping the run and shutting the WSL VM down')
                process.kill()
                subprocess.run(['wsl.exe', '--shutdown'], timeout=120, env=environment())
                with lock:
                    log(handle, 'WATCHDOG: WSL VM shut down')
                return 6 if 'longer' in reason else 5
            time.sleep(2)

        reader.join(timeout=10)
        log(handle, f'finished with exit code {process.returncode}')
        return process.returncode


if __name__ == '__main__':
    sys.exit(main())
