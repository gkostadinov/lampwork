# SPDX-License-Identifier: Apache-2.0
"""A game project: a folder with a lampwork.json project file, found from the current directory upwards.

lampwork.json (written by ``lampwork new``; CMakeLists.txt reads the same file)::

    {
      "lampwork_project": 1,
      "id": "marble",
      "title": "Marble Hill",
      "sources": ["game/marble.cpp"],
      "lampwork_dir": "../lampwork"
    }

- id: lower-case letters, digits and '_', 2 to 24 characters, starting with a letter; the same id as the game's
  LAMPWORK_GAME(Class, "id", "Title") line. The executables are <id>_run and <id>_play.
- title: what players see, at most 32 characters.
- sources: the game's C++ files, relative to the project (add new ones here).
- lampwork_dir: the Lampwork checkout the game builds against, relative to the project (as lampwork new writes it,
  so the project can move with its checkout) or absolute. The LAMPWORK_DIR environment variable overrides it. When
  it names no checkout (a project copied elsewhere) and LAMPWORK_DIR isn't set, the checkout this lampwork runs from
  is used, with a line on stderr saying so.
"""

from __future__ import annotations

import json
import os
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import List, Optional

from .util import CHECKOUT, UsageError

PROJECT_FILE = "lampwork.json"
FORMAT = 1
ID_PATTERN = re.compile(r"[a-z][a-z0-9_]{1,23}")  # (a whole id: fullmatch)
ID_SCHEMA = f"^{ID_PATTERN.pattern}$"  # (JSON Schema's patterns aren't anchored)
ID_RULE = '2 to 24 of a-z, 0-9 and "_", starting with a letter (e.g. "marble_hill")'
TITLE_MAX = 32


@dataclass
class Project:
    """A loaded lampwork.json and where things go: build/<kind>/ for builds, runs/<name>/ for runs."""

    root: Path
    id: str
    title: str
    sources: List[str]
    lampwork_dir: Path
    data: dict = field(default_factory=dict)

    @property
    def file(self) -> Path:
        return self.root / PROJECT_FILE

    def build_dir(self, kind: str = "desktop") -> Path:
        """Where a build goes: desktop, sanitize or w320 (the 320 x 240 frame)."""
        return self.root / "build" / kind

    @property
    def runs_dir(self) -> Path:
        return self.root / "runs"

    @property
    def scenarios_dir(self) -> Path:
        return self.root / "scenarios"


def check_id(game_id: str) -> Optional[str]:
    """Why game_id can't be a game's id, or None when it can."""
    if not isinstance(game_id, str) or not ID_PATTERN.fullmatch(game_id):
        return f"{json.dumps(game_id)} isn't a game id: {ID_RULE}"
    return None


def check_title(title: str) -> Optional[str]:
    """Why title can't be a game's title, or None when it can."""
    if not title or not title.strip():
        return "the title is empty"
    if len(title) > TITLE_MAX:
        return f"the title is {len(title)} characters: at most {TITLE_MAX}"
    if any(c in title for c in '"\\') or any(ord(c) < 32 for c in title):
        return "the title can't hold quotes, backslashes or control characters"
    return None


def find_root(start: Path) -> Optional[Path]:
    """The nearest folder from start upwards that holds lampwork.json."""
    p = start.resolve()
    if p.is_file():
        p = p.parent
    for d in (p, *p.parents):
        if (d / PROJECT_FILE).is_file():
            return d
    return None


def lampwork_checkout(recorded: Optional[str], root: Optional[Path] = None) -> Path:
    """The Lampwork checkout to build against: $LAMPWORK_DIR, else the project's lampwork_dir (relative to the project
    root), else this one."""
    env = os.environ.get("LAMPWORK_DIR")
    if env:
        return Path(env).expanduser().resolve()
    if recorded:
        path = Path(recorded).expanduser()
        if not path.is_absolute() and root is not None:
            path = root / path
        return path.resolve()
    return CHECKOUT


def is_checkout(path: Path) -> bool:
    """Whether path is a Lampwork checkout (the engine and lampwork_add_game() are there)."""
    return (path / "components" / "lampwork" / "lampwork.h").is_file() and (
        path / "cmake" / "LampworkGame.cmake"
    ).is_file()


def load(root: Path) -> Project:
    """Reads and checks root/lampwork.json; UsageError says what is wrong and how to fix it."""
    path = root / PROJECT_FILE
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError) as e:
        raise UsageError(f"can't read {path}: {e}") from None
    except json.JSONDecodeError as e:
        raise UsageError(f"{path} isn't valid JSON: line {e.lineno}, column {e.colno}: {e.msg}") from None
    if not isinstance(data, dict):
        raise UsageError(f"{path} must hold a JSON object")
    if data.get("lampwork_project") != FORMAT:
        raise UsageError(f'{path}: "lampwork_project" must be {FORMAT} (the project file\'s format)')
    game_id = data.get("id")
    why = check_id(game_id) if isinstance(game_id, str) else '"id" must be a string'
    if why:
        raise UsageError(f"{path}: {why}")
    title = data.get("title")
    why = check_title(title) if isinstance(title, str) else '"title" must be a string'
    if why:
        raise UsageError(f"{path}: {why}")
    sources = data.get("sources")
    if not isinstance(sources, list) or not sources or not all(isinstance(s, str) and s for s in sources):
        raise UsageError(f'{path}: "sources" must list the game\'s C++ files, e.g. ["game/{game_id}.cpp"]')
    for s in sources:
        if Path(s).is_absolute() or ".." in Path(s).parts:
            raise UsageError(f'{path}: source "{s}" must be a path inside the project')
        if not (root / s).is_file():
            raise UsageError(f'{path}: source "{s}" doesn\'t exist: make it, or take it out of "sources"')
    recorded = data.get("lampwork_dir")
    if recorded is not None and not isinstance(recorded, str):
        raise UsageError(f'{path}: "lampwork_dir" must be a path')
    checkout = lampwork_checkout(recorded, root)
    if not is_checkout(checkout) and not os.environ.get("LAMPWORK_DIR") and is_checkout(CHECKOUT):
        print(
            f'lampwork: "lampwork_dir" in {path} names no Lampwork checkout ({checkout}): using the one this lampwork '
            f'runs from, {CHECKOUT} (fix "lampwork_dir", or set LAMPWORK_DIR)',
            file=sys.stderr,
        )
        checkout = CHECKOUT
    if not is_checkout(checkout):
        raise UsageError(
            f"Lampwork isn't at {checkout}: set the LAMPWORK_DIR environment variable to a Lampwork checkout, or fix "
            f'"lampwork_dir" in {path}'
        )
    return Project(root=root.resolve(), id=game_id, title=title, sources=sources, lampwork_dir=checkout, data=data)


def discover(start: Optional[str]) -> Project:
    """The project at or above start (default: the current directory)."""
    begin = Path(start or os.getcwd())
    if not begin.exists():
        raise UsageError(f"--project {start}: no such folder")
    root = find_root(begin)
    if root is None:
        raise UsageError(
            f"no {PROJECT_FILE} in {begin.resolve()} or a folder above it: run this in a game project, pass "
            "--project DIR, or make one with: lampwork new <dir>"
        )
    return load(root)
