# SPDX-License-Identifier: GPL-3.0-or-later
"""Process cleanup shared by the integration drivers: every child they start is
ended and reaped on every path, including failures during startup."""
import os
import shutil
import subprocess
import time

# For what a busy machine may take its time over: far past that, so it only ends a wait for what
# never comes.
PATIENCE = 120


def remove_tree(path, patience=PATIENCE):
    """shutil.rmtree that, on Windows, retries while a file is still held open by a
    process that is on its way out. The retry only paces: removal either succeeds or
    the last error is raised once `patience` seconds have passed, so a process that
    never lets go still fails the test."""
    deadline = time.monotonic() + patience
    while True:
        try:
            shutil.rmtree(path)
            return
        except FileNotFoundError:
            return
        except OSError:
            if os.name != "nt" or time.monotonic() >= deadline:
                raise
            time.sleep(0.1)  # pacing only


def stop(process, timeout=PATIENCE, graceful=True):
    """Ends `process` (SIGTERM when `graceful`, else SIGKILL), waits up to
    `timeout` seconds, then kills it, and always reaps it. Returns the exit
    status; never raises, so it is safe in a `finally` block."""
    if process is None:
        return None
    if process.poll() is None:
        try:
            if graceful:
                process.terminate()
            else:
                process.kill()
            process.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
        except OSError:
            process.wait()
    return process.returncode
