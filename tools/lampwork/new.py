# SPDX-License-Identifier: Apache-2.0
"""lampwork new: a game project, made from a template, in a folder of its own outside the Lampwork checkout.

A template is a folder under tools/lampwork/templates/ with a template.json ({"description", "sources"}) and the
project's files. Its text is written with these words replaced: template_id (the game's id), Template Title (its
title), TemplateGame (its class) and @LAMPWORK_DIR@ (this checkout, relative to the project where it can be);
template_id in a file's name too. lampwork.json and .mcp.json (this machine's command line for MCP clients) are
written here. An installed lampwork (pip, pipx, uv tool or uvx) records no checkout in lampwork.json, so the project
builds against whichever lampwork runs it, and writes .mcp.json only when a lampwork command on PATH will last.
"""

from __future__ import annotations

import json
import os
import re
import shutil
from pathlib import Path
from typing import Any, Dict, List, Optional

from .project import FORMAT, PROJECT_FILE, check_id, check_title
from .util import CHECKOUT, INSTALLED, UsageError, cli_words, command_line, installed_command

TEMPLATES = Path(__file__).resolve().parent / "templates"
MANIFEST = "template.json"


def templates() -> Dict[str, str]:
    """The templates there are: name: description."""
    out = {}
    for d in sorted(TEMPLATES.iterdir()) if TEMPLATES.is_dir() else []:
        m = d / MANIFEST
        if m.is_file():
            out[d.name] = json.loads(m.read_text(encoding="utf-8")).get("description", "")
    return out


def default_id(folder: Path) -> str:
    """An id from a folder's name: "Marble-Hill 2" -> "marble_hill_2"."""
    base = re.sub(r"[^a-z0-9]+", "_", folder.name.lower()).strip("_")
    if base and not base[0].isalpha():
        base = "game_" + base
    return base[:24].rstrip("_")


def default_title(folder: Path) -> str:
    """A title from a folder's name: "marble-hill" -> "Marble Hill"."""
    words = [w for w in re.split(r"[^A-Za-z0-9]+", folder.name) if w]
    return " ".join(w[:1].upper() + w[1:] for w in words)[:32].strip() or "New Game"


def class_name(game_id: str) -> str:
    """The game's C++ class: "marble_hill" -> "MarbleHillGame"."""
    camel = "".join(p[:1].upper() + p[1:] for p in game_id.split("_") if p)
    return camel if camel.endswith("Game") else camel + "Game"


def recorded_checkout(checkout: Path, target: Path) -> str:
    """The checkout as lampwork.json records it: relative to the project (so neither names this machine's folders,
    and the two can move together), or absolute where no relative path leads there (another drive)."""
    try:
        return Path(os.path.relpath(checkout.resolve(), target.resolve())).as_posix()
    except ValueError:
        return checkout.resolve().as_posix()


def mcp_server_command(installed: bool = INSTALLED) -> Optional[List[str]]:
    """The command line an MCP client starts this lampwork's server with, as a project's .mcp.json records it:
    python3 and this checkout's tools/lampwork, or for an installed lampwork the lampwork command on PATH. None when
    an installed lampwork has no such command that lasts (uvx runs it from uv's cache)."""
    if not installed:
        return cli_words("mcp")
    found = installed_command()
    return [found, "mcp"] if found else None


def _inside(path: Path, folder: Path) -> bool:
    try:
        path.relative_to(folder)
        return True
    except ValueError:
        return False


def new(
    folder: str,
    name: Optional[str] = None,
    game_id: Optional[str] = None,
    template: str = "minimal",
    checkout: Path = CHECKOUT,
    installed: bool = INSTALLED,
) -> Dict[str, Any]:
    """Makes the project; the result lists its files and what to do next."""
    target = Path(folder).expanduser().resolve()
    if target.exists() and not target.is_dir():
        raise UsageError(f"{target} is a file: give a new or empty folder")
    if target.is_dir() and any(target.iterdir()):
        raise UsageError(f"{target} isn't empty: give a new or empty folder (nothing is overwritten)")
    if _inside(target, checkout.resolve()):
        raise UsageError(
            f"{target} is inside the Lampwork checkout: make game projects outside it (e.g. ../{target.name}); "
            "they build against the checkout from there"
        )
    if not target.parent.is_dir():
        raise UsageError(f"{target.parent} doesn't exist: make it first, or give a folder in one that does")
    found = templates()
    if template not in found:
        raise UsageError(f'no template "{template}" (templates: {", ".join(found) or "none"})')
    gid = game_id or default_id(target)
    why = check_id(gid)
    if why:
        raise UsageError(why + ("" if game_id else " (made from the folder's name: pass --id)"))
    title = name or default_title(target)
    why = check_title(title)
    if why:
        raise UsageError(f"--name: {why}")
    cls = class_name(gid)
    src = TEMPLATES / template
    manifest = json.loads((src / MANIFEST).read_text(encoding="utf-8"))
    # (an installed lampwork's sources live in its package, which an upgrade or uv's cache can move: none recorded)
    recorded = None if installed else recorded_checkout(checkout, target)
    words = {"template_id": gid, "Template Title": title, "TemplateGame": cls, "@LAMPWORK_DIR@": recorded or ""}

    def fill(text: str) -> str:
        for k, v in words.items():
            text = text.replace(k, v)
        return text

    written: List[str] = []
    try:
        target.mkdir(exist_ok=True)
        for path in sorted(p for p in src.rglob("*") if p.is_file() and p.name != MANIFEST):
            if "__pycache__" in path.parts:
                continue
            shown = fill(path.relative_to(src).as_posix())
            out = target / shown
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_text(fill(path.read_text(encoding="utf-8")), encoding="utf-8")
            written.append(shown)
    except OSError as e:
        why = f"can't write {target}: {e.strerror or e}"
        if not Path(folder).expanduser().is_absolute():  # (an MCP client may start the server in /, say)
            why += f" ({folder} was taken from {Path.cwd()}, the folder lampwork runs in: give an absolute path)"
        raise UsageError(why) from e
    project: Dict[str, Any] = {
        "lampwork_project": FORMAT,
        "id": gid,
        "title": title,
        "sources": [fill(s) for s in manifest.get("sources", [])],
    }
    if recorded is not None:
        project["lampwork_dir"] = recorded
    (target / PROJECT_FILE).write_text(json.dumps(project, indent=2) + "\n", encoding="utf-8")
    written.append(PROJECT_FILE)
    server = mcp_server_command(installed)
    if server:
        mcp = {"mcpServers": {"lampwork": {"command": server[0], "args": server[1:]}}}
        (target / ".mcp.json").write_text(json.dumps(mcp, indent=2) + "\n", encoding="utf-8")
        written.append(".mcp.json")
    lw = cli_words()
    out: Dict[str, Any] = {
        "ok": True,
        "dir": str(target),
        "id": gid,
        "title": title,
        "class": cls,
        "template": template,
        "files": sorted(written),
        "next": [
            command_line([*lw, "build", "--project", str(target)]),
            command_line([*lw, "run", "smoke", "--project", str(target)]),
            command_line([*lw, "check", "--project", str(target)]),
        ],
    }
    if not server:
        out["note"] = (
            "no .mcp.json: this lampwork runs from uv's cache (uvx), which can be emptied, and no other lampwork "
            "command is on PATH; lampwork mcp --setup prints an MCP client's setup"
        )
    return out


def typed_next(r: Dict[str, Any], installed: bool = INSTALLED) -> Optional[List[str]]:
    """The next steps as a person types them when the lampwork on PATH is this checkout's bin/lampwork (or, for an
    installed lampwork, a lampwork command that lasts): cd into the project, then lampwork build, run and check. None
    when it isn't (r["next"], whole command lines, then)."""
    if installed:
        if installed_command() is None:
            return None
    else:
        found = shutil.which("lampwork")
        ours = {(CHECKOUT / "bin" / name).resolve() for name in ("lampwork", "lampwork.cmd")}
        if not found or Path(found).resolve() not in ours:
            return None
    try:
        where = os.path.relpath(r["dir"])
    except ValueError:  # (another drive)
        where = r["dir"]
    return [command_line(["cd", where]), "lampwork build", "lampwork run smoke", "lampwork check"]


def format_result(r: Dict[str, Any]) -> str:
    """new's result for people."""
    lines = [f"made {r['title']} ({r['id']}, class {r['class']}) in {r['dir']} from the {r['template']} template:"]
    lines += [f"  {f}" for f in r["files"]]
    if r.get("note"):
        lines.append(r["note"])
    lines.append("next:")
    lines += [f"  {c}" for c in typed_next(r) or r["next"]]
    return "\n".join(lines)
