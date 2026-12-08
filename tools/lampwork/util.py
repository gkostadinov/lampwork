# SPDX-License-Identifier: Apache-2.0
"""What the commands share: their two kinds of failure, paths shown relative to the project, and the checkout."""

from __future__ import annotations

import os
import shlex
import sys
from pathlib import Path
from typing import Iterable, Optional, Union

# The Lampwork checkout these tools are part of (tools/lampwork/ is two levels down).
CHECKOUT = Path(__file__).resolve().parents[2]
# How the command line starts, for the repro commands the tools print.
CLI = Path(__file__).resolve().parent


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
    """The words that run this command line again: python3 <checkout>/tools/lampwork <args>."""
    exe = "python3" if os.name != "nt" else "python"
    return [exe, str(CLI), *args]


def exe_name(name: str) -> str:
    """An executable's file name on this platform."""
    return name + ".exe" if sys.platform == "win32" else name
