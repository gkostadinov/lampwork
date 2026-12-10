# SPDX-License-Identifier: Apache-2.0
"""What the commands share: their two kinds of failure, paths shown relative to the project, and the engine's sources
(the checkout)."""

from __future__ import annotations

import os
import shlex
import shutil
import sys
from pathlib import Path
from typing import Iterable, Optional, Union

from . import VERSION


def is_checkout(path: Path) -> bool:
    """Whether path holds Lampwork's sources a game builds against: the engine and lampwork_add_game()."""
    return (path / "components" / "lampwork" / "lampwork.h").is_file() and (
        path / "cmake" / "LampworkGame.cmake"
    ).is_file()


def sources_of(package: Path) -> Path:
    """The engine's sources the lampwork package in this folder builds games against: the Lampwork checkout it is
    part of (tools/lampwork/ is two levels down), else the copy of the sources an installed package carries in its
    _tree/ folder (pyproject.toml says which files)."""
    return package.parents[1] if is_checkout(package.parents[1]) else package / "_tree"


# The package's own folder (tools/lampwork/ in a checkout), for the repro commands the tools print.
CLI = Path(__file__).resolve().parent
# The engine's sources games build against, called the checkout (in an installed package, its own copy of them).
CHECKOUT = sources_of(CLI)
# Whether this lampwork was installed as a package (pip, pipx, uv tool or uvx), not run from a checkout.
INSTALLED = CHECKOUT != CLI.parents[1]
# The repository on GitHub, and the uvx line that runs its lampwork with no clone (and no install), pinned to
# this version's tag so a client stays on one engine (docs say the same; test_mcp_setup checks they agree).
REPOSITORY = "https://github.com/gkostadinov/lampwork"
UVX = ["uvx", "--from", f"git+{REPOSITORY}@v{VERSION}", "lampwork"]


class UsageError(Exception):
    """The command was asked for wrongly (a bad option, scenario or project file): exit status 2."""


class CommandError(Exception):
    """The command ran and failed in a way that has no result of its own (exit status 1)."""


def rel(path: Union[str, Path], base: Optional[Path]) -> str:
    """path relative to base when it is inside it (forward slashes), else absolute."""
    p = Path(path)
    if base is not None:
        try:
            return p.resolve().relative_to(base.resolve()).as_posix()
        except ValueError:
            pass
    return str(p.resolve())


def command_line(words: Iterable[str]) -> str:
    """A command as one line someone can paste into a shell (quoted for this platform)."""
    words = [str(w) for w in words]
    if os.name == "nt":
        return " ".join('"%s"' % w if (" " in w or not w) else w for w in words)
    return " ".join(shlex.quote(w) for w in words)


def cli_words(*args: str) -> list:
    """The words that run this command line again: python3 <checkout>/tools/lampwork <args>; for an installed
    lampwork, this Python with -m lampwork; for one uvx runs from uv's cache, which can be emptied, the uvx line."""
    if INSTALLED:  # (looked up when called, so a test can change it)
        return [*UVX, *args] if from_cache() else [sys.executable, "-m", "lampwork", *args]
    exe = "python3" if os.name != "nt" else "python"
    return [exe, str(CLI), *args]


def in_cache(command: Path) -> bool:
    """Whether a command runs from a cache, which can be emptied at any time: a folder above its environment (the
    folder its bin/ is in) is marked by a CACHEDIR.TAG, as uv's cache is, where uvx makes its environments. (uv marks
    each environment it makes too, a uv tool install's among them, so the environment's own mark doesn't count.)"""
    env = command.resolve().parent.parent
    return any((d / "CACHEDIR.TAG").is_file() for d in env.parents)


def from_cache() -> bool:
    """Whether this lampwork runs from a cache (uvx's environment in uv's cache): see in_cache."""
    own = own_bin()
    return own is not None and in_cache(own / exe_name("lampwork"))


def installed_command() -> Optional[str]:
    """For an installed lampwork, the lampwork command on PATH as found (links kept, so an upgrade keeps it), unless
    it runs from a cache; None when there is no such command. A checkout's is bin/lampwork instead."""
    found = shutil.which("lampwork")
    return found if found and not in_cache(Path(found)) else None


def own_bin() -> Optional[Path]:
    """For an installed lampwork in a virtual environment of its own (uvx's, a uv tool's or pipx's), that
    environment's folder of programs (bin/, or Scripts\\ on Windows); None for a checkout, or for a lampwork installed
    into a Python's own folders."""
    if not INSTALLED or sys.prefix == sys.base_prefix:
        return None
    return Path(sys.prefix) / ("Scripts" if os.name == "nt" else "bin")


def child_path(path: Optional[str] = None) -> str:
    """PATH (this process's, or path) without own_bin(), for the programs lampwork starts and the PATH it prints. uvx
    puts its environment's bin/ first on PATH, so a program with #!/usr/bin/env python, such as ESP-IDF's idf.py, would
    run under lampwork's Python, which has none of its modules; and that folder is in a cache that can be emptied."""
    path = os.environ.get("PATH", "") if path is None else path
    own = own_bin()
    if own is None:
        return path
    mine = os.path.normcase(os.path.realpath(str(own)))
    kept = [p for p in path.split(os.pathsep) if not p or os.path.normcase(os.path.realpath(p)) != mine]
    return os.pathsep.join(kept)


def exe_name(name: str) -> str:
    """An executable's file name on this platform."""
    return name + ".exe" if sys.platform == "win32" else name
