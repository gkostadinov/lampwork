# SPDX-License-Identifier: Apache-2.0
"""The programs the tools start: stopped with everything they started, and a build folder's lock."""

import contextlib
import io
import json
import os
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path

from lampwork import procs
from lampwork.util import CommandError

POSIX = os.name == "posix"


class Run(unittest.TestCase):
    def tearDown(self):
        procs.reset()

    def test_output_and_status(self):
        code, out, err = procs.run([sys.executable, "-c", "import sys; print('out'); sys.stderr.write('err')"], 30)
        self.assertEqual((code, out.strip(), err), (0, "out", "err"))
        code, out, _ = procs.run(
            [sys.executable, "-c", "import sys; sys.stderr.write('both'); sys.exit(3)"], 30, merge=True
        )
        self.assertEqual((code, out), (3, "both"))

    @unittest.skipUnless(POSIX, "process groups as POSIX has them")
    def test_a_timeout_stops_the_whole_tree(self):
        with tempfile.TemporaryDirectory() as tmp:
            pid_file = Path(tmp) / "child"
            # a program that starts another, as a build tool starts compilers
            script = f"sleep 30 & echo $! > {pid_file}; wait"
            started = time.monotonic()
            code, _, err = procs.run(["sh", "-c", script], 1)
            self.assertEqual(code, 124)
            self.assertIn("stopped after 1 s", err)
            self.assertLess(time.monotonic() - started, 1 + procs.GRACE + 2)
            child = int(pid_file.read_text().strip())
            time.sleep(0.1)
            self.assertFalse(_running(child), "the program's own child is still running")

    @unittest.skipUnless(POSIX, "process groups as POSIX has them")
    def test_stop_ends_a_running_command_and_refuses_the_next(self):
        result = {}

        def go():
            try:
                procs.run(["sh", "-c", "sleep 30 & wait"], 60)
            except procs.Stopped as e:
                result["stopped"] = str(e)

        t = threading.Thread(target=go)
        t.start()
        deadline = time.monotonic() + 5
        while not procs._live and time.monotonic() < deadline:
            time.sleep(0.01)
        started = time.monotonic()
        procs.stop(wait=True)
        t.join(10)
        self.assertFalse(t.is_alive())
        self.assertIn("stopped", result.get("stopped", ""))
        self.assertLess(time.monotonic() - started, procs.GRACE + 2)
        with self.assertRaises(procs.Stopped):
            procs.run([sys.executable, "-c", "pass"], 10)
        procs.reset()
        self.assertEqual(procs.run([sys.executable, "-c", "pass"], 10)[0], 0)


def _running(pid: int) -> bool:
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    # (a child that has ended but whose parent hasn't reaped it yet is a zombie: not running)
    state = subprocess.run(["ps", "-o", "stat=", "-p", str(pid)], capture_output=True, text=True).stdout.strip()
    return bool(state) and not state.startswith("Z")


class Lock(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.lock = Path(self.tmp.name) / "build" / "desktop.lock"

    def tearDown(self):
        self.tmp.cleanup()
        procs.reset()

    def test_held_while_the_block_runs(self):
        with procs.locked(self.lock, "build/desktop", 5):
            self.assertEqual(json.loads(self.lock.read_text())["pid"], os.getpid())
            procs.note_group(self.lock, 12345)
            self.assertEqual(json.loads(self.lock.read_text())["groups"], [12345])
        self.assertFalse(self.lock.exists())

    def test_a_lock_whose_holder_is_gone_is_taken_over(self):
        gone = subprocess.Popen([sys.executable, "-c", "pass"])
        gone.wait()
        self.lock.parent.mkdir(parents=True)
        self.lock.write_text(json.dumps({"pid": gone.pid, "groups": [], "since": time.time()}))
        started = time.monotonic()
        with procs.locked(self.lock, "build/desktop", 5):
            pass
        self.assertLess(time.monotonic() - started, 1)

    def test_a_live_holder_is_waited_for(self):
        holder = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(30)"])
        try:
            self.lock.parent.mkdir(parents=True)
            self.lock.write_text(json.dumps({"pid": holder.pid, "groups": [], "since": time.time()}))
            threading.Timer(0.4, self.lock.unlink).start()  # (the holder's build ends)
            started = time.monotonic()
            notes = io.StringIO()
            with contextlib.redirect_stderr(notes), procs.locked(self.lock, "build/desktop", 30):
                waited = time.monotonic() - started
            self.assertIn("waiting for another build of build/desktop", notes.getvalue())
            self.assertGreater(waited, 0.3)
            self.assertLess(waited, 5)
            # a holder that has held it longer than a build may take is stuck: its lock is taken over
            self.lock.write_text(json.dumps({"pid": holder.pid, "groups": [], "since": time.time() - 60}))
            with procs.locked(self.lock, "build/desktop", 30):
                pass
            # and one whose clock says it began in the future is waited for no longer than the wait
            self.lock.write_text(json.dumps({"pid": holder.pid, "groups": [], "since": time.time() + 60}))
            with self.assertRaises(CommandError) as e, contextlib.redirect_stderr(io.StringIO()):
                with procs.locked(self.lock, "build/desktop", 0.5):
                    pass
            self.assertIn(f"process {holder.pid}", str(e.exception))
        finally:
            holder.kill()
            holder.wait()


if __name__ == "__main__":
    unittest.main()
