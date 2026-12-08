# SPDX-License-Identifier: Apache-2.0
"""The programs the tools start (CMake and, through it, the build tool and compilers; the runner; atos): each in a
process group of its own, so that a timeout, a cancelled MCP call or a signal stops the whole tree, not only its first
process, and nothing goes on building after the tools are gone.

The module keeps the processes running right now (and nothing else) so that stop() can reach them from another thread
or a signal handler; once stop() is called, starting another fails with Stopped until reset().
"""

from __future__ import annotations

import json
import os
import signal
import subprocess
import sys
import threading
import time
from contextlib import contextmanager
from pathlib import Path
from typing import Callable, Dict, Iterator, List, Optional, Tuple

from .util import CommandError

GRACE = 3.0  # seconds a stopped tree has to clean up (a build tool stops its compilers) before it is killed

_lock = threading.Lock()
_live: Dict[int, subprocess.Popen] = {}  # pid: the process, while it runs
_stopping = threading.Event()


class Stopped(CommandError):
    """The command was stopped before it finished (cancelled, or the tools are closing)."""


def _group_flags() -> dict:
    if os.name == "nt":
        return {"creationflags": subprocess.CREATE_NEW_PROCESS_GROUP}
    return {"start_new_session": True}


def alive(pid: int) -> bool:
    """Whether a process is running (never signals it: os.kill would end it on Windows)."""
    if pid <= 0:
        return False
    if os.name == "nt":
        import ctypes

        kernel = ctypes.windll.kernel32  # type: ignore[attr-defined]
        handle = kernel.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
        if not handle:
            return kernel.GetLastError() == 5  # (access denied: it exists)
        code = ctypes.c_ulong()
        ok = kernel.GetExitCodeProcess(handle, ctypes.byref(code))
        kernel.CloseHandle(handle)
        return bool(ok) and code.value == 259  # STILL_ACTIVE
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    return True


def _group_alive(pgid: int) -> bool:
    if os.name == "nt":
        return alive(pgid)
    try:
        os.killpg(pgid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    return True


def _end_tree(proc: subprocess.Popen, grace: float) -> None:
    """Stops a process and everything it started: asked first (a build tool then stops its compilers), then killed."""
    if os.name == "nt":
        subprocess.run(["taskkill", "/T", "/F", "/PID", str(proc.pid)], capture_output=True, check=False)
        return
    try:
        os.killpg(proc.pid, signal.SIGTERM)
    except (ProcessLookupError, PermissionError):
        return
    deadline = time.monotonic() + grace
    while time.monotonic() < deadline:
        proc.poll()  # (reaps it when it has ended, so the group can empty)
        if not _group_alive(proc.pid):
            return
        time.sleep(0.05)
    try:
        os.killpg(proc.pid, signal.SIGKILL)
    except (ProcessLookupError, PermissionError):
        pass


def run(
    cmd: List[str],
    timeout: float,
    cwd: Optional[Path] = None,
    env: Optional[Dict[str, str]] = None,
    merge: bool = False,
    started: Optional[Callable[[int], None]] = None,
) -> Tuple[int, str, str]:
    """Runs cmd in a process group of its own, reading nothing; (exit status, stdout, stderr), stderr in stdout when
    merge. After timeout seconds the tree is stopped and the status is 124. Stopped when stop() was called.
    started(pid) is called once it runs."""
    with _lock:  # (started under the lock, so a stop() either sees it or comes before it and stops it starting)
        if _stopping.is_set():
            raise Stopped("stopped: the command was cancelled")
        proc = subprocess.Popen(
            cmd,
            cwd=str(cwd) if cwd else None,
            env=env,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT if merge else subprocess.PIPE,
            text=True,
            errors="replace",
            **_group_flags(),
        )
        _live[proc.pid] = proc
    try:
        if started is not None:
            started(proc.pid)
        try:
            out, err = proc.communicate(timeout=timeout)
            code = proc.returncode
        except subprocess.TimeoutExpired:
            _end_tree(proc, GRACE)
            out, err = proc.communicate()
            code = 124
            err = (err or "") + f"\n(stopped after {timeout:g} s)\n"
    except BaseException:  # (an interrupt, a signal's exit): nothing is left running
        _end_tree(proc, GRACE)
        raise
    finally:
        with _lock:
            _live.pop(proc.pid, None)
    if _stopping.is_set():
        raise Stopped("stopped: the command was cancelled")
    return code, out or "", err or ""


def stop(wait: bool = True) -> None:
    """Stops every process started here and refuses new ones (until reset()). wait: return once they are gone (else
    a thread finishes the job)."""
    with _lock:
        _stopping.set()
        procs = list(_live.values())
    if not procs:
        return

    def end_all() -> None:
        threads = [threading.Thread(target=_end_tree, args=(p, GRACE), daemon=True) for p in procs]
        for t in threads:
            t.start()
        for t in threads:
            t.join()

    if wait:
        end_all()
    else:
        threading.Thread(target=end_all, name="lampwork-stop", daemon=True).start()


def reset() -> None:
    """Lets processes start again after stop() (the next MCP call)."""
    _stopping.clear()


def stopping() -> bool:
    return _stopping.is_set()


def on_signals() -> None:
    """For the command line: a termination signal stops the programs it started before it exits."""

    def handler(signum: int, frame: object) -> None:
        stop(wait=True)
        raise SystemExit(128 + signum)

    for name in ("SIGTERM", "SIGHUP", "SIGBREAK"):
        if hasattr(signal, name):
            try:
                signal.signal(getattr(signal, name), handler)
            except (ValueError, OSError):  # (not the main thread, or not allowed here)
                pass


# ---- a build folder's lock ------------------------------------------------------------------------------------------


@contextmanager
def locked(lock: Path, what: str, wait: float) -> Iterator[None]:
    """Holds lock (a file: who holds it) while the block runs, so two builds never share a folder. A lock whose holder
    and processes are gone, or older than wait, is taken over; a live one is waited for, up to wait seconds."""
    lock.parent.mkdir(parents=True, exist_ok=True)
    started = time.monotonic()
    told = False
    while True:
        try:
            fd = os.open(str(lock), os.O_CREAT | os.O_EXCL | os.O_WRONLY)
        except FileExistsError:
            holder = _holder(lock)
            if not _busy(lock, holder, wait):
                try:
                    lock.unlink()
                except FileNotFoundError:
                    pass
                continue
            if stopping():
                raise Stopped("stopped: the command was cancelled") from None
            holder = holder or {}
            if time.monotonic() - started > wait:
                raise CommandError(
                    f"{what} is still being built by process {holder.get('pid')} after {wait:g} s: stop it, or "
                    f"delete {lock} if nothing is building"
                ) from None
            if not told:
                sys.stderr.write(f"lampwork: waiting for another build of {what} (process {holder.get('pid')})\n")
                told = True
            time.sleep(0.2)
            continue
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump({"pid": os.getpid(), "groups": [], "since": time.time()}, f)
        break
    try:
        yield
    finally:
        try:
            if (_holder(lock) or {}).get("pid") == os.getpid():
                lock.unlink()
        except OSError:
            pass


def note_group(lock: Path, pid: int) -> None:
    """Records in a held lock a process group started under it (its build goes on if this process is killed)."""
    holder = _holder(lock) or {"pid": os.getpid(), "groups": [], "since": time.time()}
    holder["groups"] = [*holder.get("groups", []), pid][-8:]
    try:
        lock.write_text(json.dumps(holder), encoding="utf-8")
    except OSError:
        pass


def _holder(lock: Path) -> Optional[dict]:
    try:
        data = json.loads(lock.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None
    return data if isinstance(data, dict) else None


def _busy(lock: Path, holder: Optional[dict], wait: float) -> bool:
    """Whether a lock is held: its holder, or a process group it started, still runs, and it isn't older than wait.
    One that can't be read yet is held for a few seconds (its holder may be writing it)."""
    if holder is None:
        try:
            return time.time() - lock.stat().st_mtime < 5
        except OSError:
            return False
    since = holder.get("since")
    if isinstance(since, (int, float)) and time.time() - since > wait:
        return False
    pid = holder.get("pid")
    if pid == os.getpid():
        return True  # (this process: another thread's build)
    if isinstance(pid, int) and alive(pid):
        return True
    return any(isinstance(g, int) and _group_alive(g) for g in holder.get("groups") or [])
