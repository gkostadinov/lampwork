# SPDX-License-Identifier: Apache-2.0
"""Building a game project on the desktop with CMake (and Ninja when it is installed).

Each kind of build has a folder of its own under build/: desktop (the one runs use), sanitize (AddressSanitizer and
UndefinedBehaviorSanitizer) and w320 (the engine built for a 320 x 240 frame). The game's own sources are compiled
with -Wall -Wextra -Werror (lampwork_add_game() with LAMPWORK_WERROR on). A build holds build/<kind>.lock while it
runs, so two (from two terminals, or a server restarted mid-build) never share a folder.
"""

from __future__ import annotations

import os
import re
import shutil
import time
from pathlib import Path
from typing import Any, Dict, Iterator, List, Optional

from . import diagnostics, procs
from .project import Project
from .util import CommandError, exe_name, rel

KINDS = ("desktop", "sanitize", "w320")
BUILD_TYPE = "RelWithDebInfo"
SANITIZE = "-fsanitize=address,undefined -fno-omit-frame-pointer"
LOG = "lampwork-build.log"
CONFIGURE_FAILED = "lampwork-configure-failed"  # (in the build folder while its last configure failed)
TIMEOUT = 1800  # seconds a build may take
_SOURCE = re.compile(r"\.(c|cc|cpp|cxx|h|hh|hpp|hxx|inc|ipp|cmake)$|^CMakeLists\.txt$|^lampwork\.json$")
_SKIP_DIRS = {"build", "runs", ".git", "__pycache__", "node_modules", ".cache"}


def _cmake() -> str:
    exe = shutil.which("cmake")
    if not exe:
        raise CommandError("cmake isn't installed (or not on PATH): install CMake 3.19 or later")
    return exe


def _cache(build_dir: Path) -> Dict[str, str]:
    """CMakeCache.txt's entries (name: value)."""
    out: Dict[str, str] = {}
    try:
        text = (build_dir / "CMakeCache.txt").read_text(encoding="utf-8", errors="replace")
    except OSError:
        return out
    for line in text.splitlines():
        m = re.match(r"^([A-Za-z0-9_.+-]+):[A-Z]+=(.*)$", line)
        if m:
            out[m.group(1)] = m.group(2)
    return out


def configure_args(project: Project, kind: str) -> List[str]:
    """The -D settings a kind of build is configured with."""
    args = [
        f"-DLAMPWORK_DIR={project.lampwork_dir.as_posix()}",
        "-DLAMPWORK_WERROR=ON",
        "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
        f"-DCMAKE_BUILD_TYPE={BUILD_TYPE}",
    ]
    if kind == "sanitize":
        args += [f"-DCMAKE_CXX_FLAGS={SANITIZE}", "-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address,undefined"]
    elif kind == "w320":
        args += ["-DLAMPWORK_FRAME_W=320", "-DLAMPWORK_FRAME_H=240"]
    return args


def executable(project: Project, kind: str = "desktop", what: str = "run") -> Optional[Path]:
    """The built <id>_run or <id>_play, or None (also looked for in a multi-config generator's folders)."""
    d = project.build_dir(kind)
    name = exe_name(f"{project.id}_{what}")
    for p in (d / name, d / BUILD_TYPE / name, d / "Release" / name, d / "Debug" / name):
        if p.is_file():
            return p
    return None


def _inputs(project: Project) -> Iterator[Path]:
    """Every file a build depends on: the project's sources and settings, the engine's and the tools'."""
    for top, dirs, files in os.walk(project.root):
        dirs[:] = [d for d in dirs if d not in _SKIP_DIRS and not d.startswith(".")]
        for f in files:
            if _SOURCE.search(f):
                yield Path(top) / f
    lw = project.lampwork_dir
    for d in (lw / "components" / "lampwork", lw / "tools" / "runner", lw / "cmake"):
        if d.is_dir():
            yield from (p for p in d.iterdir() if p.is_file())
    yield lw / "CMakeLists.txt"


def stale(project: Project, kind: str = "desktop") -> Optional[str]:
    """Why the build is out of date (None: it isn't): no executable yet, or a source newer than it."""
    exe = executable(project, kind)
    if exe is None:
        return "not built yet"
    built = exe.stat().st_mtime
    for p in _inputs(project):
        try:
            if p.stat().st_mtime > built:
                return f"{rel(p, project.root)} changed"
        except OSError:
            continue
    return None


def _run(cmd: List[str], cwd: Path, log: List[str], lock: Path) -> int:
    log.append("$ " + " ".join(cmd))
    code, out, _ = procs.run(cmd, TIMEOUT, cwd=cwd, merge=True, started=lambda pid: procs.note_group(lock, pid))
    log.append(out)
    return code


def _generated(build_dir: Path) -> bool:
    """Whether a configure got as far as writing the build tool's files (Ninja's, a Makefile, a solution)."""
    if (build_dir / "build.ninja").is_file() or (build_dir / "Makefile").is_file():
        return True
    return any(build_dir.glob("*.sln")) or any(build_dir.glob("*.xcodeproj"))


def lock_file(project: Project, kind: str) -> Path:
    """The lock a build of this kind holds (beside its folder, so --clean keeps it)."""
    return project.root / "build" / f"{kind}.lock"


def build(project: Project, kind: str = "desktop", clean: bool = False) -> Dict[str, Any]:
    """Configures (when needed) and builds; the result has ok, the diagnostics and where the executables are."""
    if kind not in KINDS:
        raise ValueError(kind)
    cmake = _cmake()
    lock = lock_file(project, kind)
    with procs.locked(lock, rel(project.build_dir(kind), project.root), TIMEOUT):
        return _build(project, kind, clean, cmake, lock)


def _build(project: Project, kind: str, clean: bool, cmake: str, lock: Path) -> Dict[str, Any]:
    started = time.monotonic()
    d = project.build_dir(kind)
    if clean and d.exists():
        shutil.rmtree(d)
    d.mkdir(parents=True, exist_ok=True)
    log: List[str] = []
    cache = _cache(d)
    configured = False
    status = 0
    failed_before = d / CONFIGURE_FAILED
    # configured again when it never was, the checkout moved, or the last configure stopped short (a mistake in
    # CMakeLists.txt, since fixed): building would only find no build files
    if (
        not cache
        or cache.get("LAMPWORK_DIR") != project.lampwork_dir.as_posix()
        or failed_before.exists()
        or not _generated(d)
    ):
        cmd = [cmake, "-S", str(project.root), "-B", str(d)]
        if not cache and shutil.which("ninja"):
            cmd += ["-G", "Ninja"]
        failed_before.write_text("the last configure failed: the next build configures again\n", encoding="utf-8")
        status = _run(cmd + configure_args(project, kind), project.root, log, lock)
        configured = True
        cache = _cache(d)
        if status == 0:
            failed_before.unlink()
    if status == 0 and kind == "sanitize" and cache.get("CMAKE_CXX_COMPILER_ID") == "MSVC":
        raise CommandError("the sanitize build needs GCC or Clang: MSVC has no UndefinedBehaviorSanitizer")
    if status == 0:
        jobs = str(os.cpu_count() or 2)
        status = _run([cmake, "--build", str(d), "--parallel", jobs, "--config", BUILD_TYPE], project.root, log, lock)
    text = "\n".join(log)
    (d / LOG).write_text(text, encoding="utf-8")
    found = diagnostics.parse(text, build_dir=d, project=project.root)
    if any(x["severity"] == "error" for x in found):
        from .docs import declarations

        diagnostics.suggest(found, sorted({x.symbol.split("::")[-1] for x in declarations(project.lampwork_dir)}))
    result: Dict[str, Any] = {
        "ok": status == 0,
        "kind": kind,
        "build_dir": rel(d, project.root),
        "configured": configured,
        "seconds": round(time.monotonic() - started, 2),
        "log": rel(d / LOG, project.root),
    }
    result.update(diagnostics.summarize(found))
    run_exe, play_exe = executable(project, kind, "run"), executable(project, kind, "play")
    if status == 0 and run_exe is not None:
        os.utime(run_exe)  # (up to date as of now, even where nothing needed linking again)
    result["targets"] = {
        "run": rel(run_exe, project.root) if run_exe else None,
        "play": rel(play_exe, project.root) if play_exe else None,
    }
    if status != 0 and not result["errors"]:
        result["tail"] = [line for line in text.splitlines() if line.strip()][-30:]
    return result


def ensure(project: Project, kind: str = "desktop") -> Optional[Dict[str, Any]]:
    """Builds when the build is out of date; the build's result, or None when it was already up to date."""
    if stale(project, kind) is None:
        return None
    return build(project, kind)


def format_result(r: Dict[str, Any]) -> str:
    """A build's result for people."""
    head = f"build ({r['kind']}): {'ok' if r['ok'] else 'FAILED'} in {r['seconds']:.1f} s"
    if r.get("errors") or r.get("warnings"):
        head += f", {r.get('errors', 0)} errors, {r.get('warnings', 0)} warnings"
    lines = [head]
    for d in r.get("diagnostics", []):
        lines.append("  " + diagnostics.format_one(d).replace("\n", "\n  "))
    if r.get("truncated"):
        lines.append(f"  ... more in {r['log']}")
    if r.get("environment_note"):
        lines.append(f"  ({r['environment_note']})")
    for t in r.get("tail", []):
        lines.append("  | " + t)
    if r["ok"] and r.get("targets", {}).get("run"):
        lines.append(f"  runner: {r['targets']['run']}")
        if r["targets"].get("play"):
            lines.append(f"  player: {r['targets']['play']} (lampwork play)")
        elif r["kind"] == "desktop":
            lines.append("  player: none, as SDL2 wasn't found (for lampwork play: install it, then build --clean)")
    if not r["ok"]:
        lines.append(f"  full log: {r['log']}")
    return "\n".join(lines)
