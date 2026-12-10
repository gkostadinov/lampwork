# SPDX-License-Identifier: Apache-2.0
"""The command line: parses it, finds the project, runs a command and prints its result.

Every command takes --project DIR (default: the current folder, or the nearest one above it with a lampwork.json),
and --json (the result as JSON on stdout; the default is a short summary for people), mcp only with --setup (the
server's stdout is the protocol's). Exit status: 0 ok, 1 the command ran and failed (a build error, a failed check or
expectation, a crash), 2 bad usage.
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
import textwrap
import traceback
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional, Tuple

from . import VERSION, board, build, checks, docs, mcp_setup, new, procs, project, run
from .util import CHECKOUT, CommandError, UsageError, rel

EXAMPLES = """commands:
  new DIR        make a game project (from a template) in a new folder
  build          compile the game for the desktop; errors come back as file:line: message
                 (--board: make it an ESP-IDF app for a board, and build that with ESP-IDF)
  run [SCENARIO] play a scenario headless (default scenarios/smoke.json): report, PNGs, a contact sheet
  check          the checks a finished game passes (--full for the slow ones)
  docs           the docs, and a search of the engine's headers (--query draw_box)
  play           open the game in a window (needs SDL2)
  mcp            the MCP server on stdio, for MCP clients (docs/mcp.md); --setup prints a
                 client's setup for it

examples:
  lampwork new ../marble --name "Marble Hill"
  lampwork new ../hill-run --template drive
  lampwork build --project ../marble
  lampwork build --board --installer     (the ESP-Mosaico, for its installer: build/board/esp32s31-installer)
  lampwork run smoke --input "x=-0.5@2s-3s; action@4s" --json
  lampwork check --only deterministic,not_blank
  lampwork docs --query "Hud meter_name"
  lampwork mcp --setup zed             (prints it; changes no settings)
"""


class _Parser(argparse.ArgumentParser):
    """argparse, with its errors raised (so --json can report them as JSON) instead of printed."""

    def error(self, message: str) -> None:  # type: ignore[override]
        raise UsageError(f"{self.prog}: {message}")


def _common(as_json: bool = True) -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(add_help=False)
    p.add_argument("--project", metavar="DIR", default=argparse.SUPPRESS, help="the game project (default: here)")
    if as_json:
        p.add_argument("--json", action="store_true", default=argparse.SUPPRESS, help="print the result as JSON")
    return p


def parser() -> argparse.ArgumentParser:
    """The command line's parser."""
    return _parsers()[0]


def helps() -> List[str]:
    """The --help of lampwork and of each command (the cli docs page)."""
    top, commands = _parsers()
    return [top.format_help()] + [p.format_help() for p in commands.values()]


def _templates_help(found: Dict[str, str]) -> str:
    """new's list of templates, one to a paragraph (the default first): its name, then what it is."""
    lines = ["templates:"]
    width = max((len(k) for k in found), default=0) + 4
    for k in sorted(found, key=lambda k: (k != "minimal", k)):
        text = textwrap.wrap(found[k], 76 - width) or [""]
        lines.append(f"  {k:<{width - 2}}{text[0]}")
        lines += [" " * width + t for t in text[1:]]
    return "\n".join(lines)


def _parsers() -> Tuple[argparse.ArgumentParser, Dict[str, argparse.ArgumentParser]]:
    common = _common()
    top = _Parser(
        prog="lampwork",
        description="Make, build, run and check games made with the Lampwork 3D Engine.",
        epilog=EXAMPLES,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    top.add_argument("--version", action="version", version=f"lampwork {VERSION}")
    top.add_argument("--project", metavar="DIR", default=None, help="the game project (default: here)")
    top.add_argument("--json", action="store_true", default=False, help="print the result as JSON")
    sub = top.add_subparsers(dest="command", metavar="COMMAND", parser_class=_Parser)

    found = new.templates()
    p = sub.add_parser(
        "new",
        parents=[common],
        help="make a game project in a new folder",
        description=textwrap.fill(
            "Makes a game project in a new or empty folder, outside the Lampwork checkout, from a template: a small "
            "game that works (game/<id>.cpp), its scenarios, README.md and AGENTS.md. Pick the template nearest your "
            "idea and change it into your game.",
            78,
        ),
        epilog=_templates_help(found),
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    p.add_argument("dir", help="the new project's folder (new or empty, outside the Lampwork checkout)")
    p.add_argument("--name", help='the title players see (default: from the folder\'s name), e.g. "Marble Hill"')
    p.add_argument("--id", dest="game_id", help="the game's id: 2-24 of a-z, 0-9 and _ (default: from the folder)")
    p.add_argument(
        "--template",
        default="minimal",
        choices=sorted(found) or None,
        metavar="NAME",
        help="the template to start from: " + ", ".join(sorted(found)) + " (default: minimal; below)",
    )

    p = sub.add_parser(
        "build",
        parents=[common],
        help="build the game for the desktop, or for a board",
        description=textwrap.fill(
            "Compiles the game for the desktop (build/desktop). With --board, makes the game an ESP-IDF app for a "
            "chip in build/board/<target>[-installer]/ and, when ESP-IDF is set up in the shell (idf.py on PATH), "
            "builds it with idf.py set-target and build; else says how. It never flashes a board (docs/board.md).",
            78,
            break_on_hyphens=False,
        ),
    )
    p.add_argument("--sanitize", action="store_true", help="the AddressSanitizer and UBSan build (build/sanitize)")
    p.add_argument("--clean", action="store_true", help="start the build folder afresh (with --board: the app's)")
    p.add_argument(
        "--board",
        action="store_true",
        help="make the game an ESP-IDF app for a board, and build it with ESP-IDF when it is set up",
    )
    p.add_argument(
        "--target",
        metavar="CHIP",
        help="the chip, with --board: esp32s31 (the ESP-Mosaico; the default), esp32p4 (headless, no board) or "
        "esp32s3 (the ESP32-S3-BOX-3, whose glue has never been compiled)",
    )
    p.add_argument(
        "--installer",
        action="store_true",
        help="with --board, for the ESP-Mosaico's own installer (ESP-Iris: esp32s31 only)",
    )

    p = sub.add_parser("run", parents=[common], help="play a scenario headless")
    p.add_argument("scenario", nargs="?", help="a scenario file, or a name in scenarios/ (default: smoke)")
    p.add_argument("--input", help='compact input, e.g. "y=1@0s-4s; tap=120,200@5s; action@6s"')
    p.add_argument(
        "--seconds",
        type=float,
        help="how long to play (overrides the scenario; shorter, it leaves out what comes after its end and doesn't "
        "judge the expectations about the whole run)",
    )
    p.add_argument("--seed", type=int, help="the seed (overrides the scenario)")
    p.add_argument("--view", choices=("panel", "frame", "both"), help="the pictures: panel (with the HUD), frame, both")
    p.add_argument(
        "--capture",
        metavar="SPEC",
        help='when to take pictures (overrides the scenario): "every=0.5s", "0,1.8s,4.3s,end" or "every=1s,end"',
    )
    p.add_argument("--out", metavar="DIR", help="where the run's files go (default: runs/<scenario name>)")
    p.add_argument("--sanitize", action="store_true", help="play with the sanitizer build (finds crashes' causes)")

    p = sub.add_parser("check", parents=[common], help="run the checks a finished game passes")
    p.add_argument(
        "--full", action="store_true", help="add the slow checks: " + ", ".join(c.name for c in checks.CHECKS if c.full)
    )
    p.add_argument("--only", metavar="NAMES", help="only these checks, comma-separated: " + ", ".join(checks.NAMES))

    p = sub.add_parser("docs", parents=[common], help="read the docs and search the engine's headers")
    p.add_argument(
        "--page",
        help="a page, or a public header (lampwork_terrain.h), to read; with --query, the one to search (no --page "
        "and no --query: the list)",
    )
    p.add_argument("--query", help="words to look for in the headers' declarations and the pages")
    p.add_argument("--limit", type=int, default=docs.DEFAULT_LIMIT, help="the most results (default 8)")

    p = sub.add_parser("play", parents=[common], help="open the game in a window (SDL2)")
    p.add_argument("--seed", type=int, help="the seed (default 1)")
    p.add_argument("--level", type=int, choices=(0, 1, 2), help="Input::level: 0 easy, 1 normal, 2 hard (default 1)")
    p.add_argument("--demo", action="store_true", help="the title demo")
    p.add_argument("--bot", action="store_true", help="the game's pilot plays a real run")
    p.add_argument("--scale", type=int, choices=(2, 3, 4), help="window pixels per frame pixel")
    p.add_argument("--dim", action="store_true", help="dim the odd rows, as a board's panel")
    p.add_argument("--frames", type=int, help="quit after this many frames")

    p = sub.add_parser(
        "mcp",
        parents=[common],
        help="the MCP server on stdio: the commands as tools, for MCP clients (--project: the default project)",
        description=textwrap.fill(
            "Serves the commands as MCP tools on stdin and stdout until the client goes. --project names the "
            "project a call without one means. With --setup, prints instead what an MCP client needs to start this "
            "server, ready to paste or run; it never changes a client's settings (docs/mcp.md).",
            78,
        ),
        epilog="clients: "
        + ", ".join(mcp_setup.IDS)
        + " (--setup with none: all of them); also "
        + ", ".join(mcp_setup.ALIASES),
    )
    p.add_argument(
        "--setup",
        nargs="?",
        const="all",
        metavar="CLIENT",
        help="print a client's setup for this server (no CLIENT: every client's), and serve nothing",
    )
    p.add_argument(
        "--uvx",
        action="store_true",
        help="with --setup, start the server with uvx from the repository on GitHub, which needs no clone",
    )
    return top, dict(sub.choices)


def _project(args: argparse.Namespace) -> project.Project:
    return project.discover(getattr(args, "project", None))


def _play(args: argparse.Namespace) -> Dict[str, Any]:
    proj = _project(args)
    built = build.ensure(proj)
    if built is not None and not built["ok"]:
        return {"ok": False, "error": "the build failed", "build": built}
    exe = build.executable(proj, "desktop", "play")
    if exe is None:
        raise CommandError(
            "no player was built: it needs SDL2 (macOS: brew install sdl2; Debian/Ubuntu: apt install libsdl2-dev), "
            "then lampwork build --clean"
        )
    cmd = [str(exe)]
    for flag in ("seed", "level", "scale", "frames"):
        v = getattr(args, flag)
        if v is not None:
            cmd += [f"--{flag}", str(v)]
    cmd += [f"--{flag}" for flag in ("demo", "bot", "dim") if getattr(args, flag)]
    # with --json the player's own words go to stderr, so stdout stays one JSON document
    code = subprocess.call(cmd, cwd=str(proj.root), stdout=sys.stderr if getattr(args, "json", False) else None)
    return {"ok": code == 0, "exit_status": code, "command": [rel(exe, proj.root), *cmd[1:]]}


def _dispatch(args: argparse.Namespace) -> Dict[str, Any]:
    c = args.command
    if c == "new":
        return new.new(args.dir, name=args.name, game_id=args.game_id, template=args.template)
    if c == "build":
        if args.board or args.target is not None or args.installer:
            board.choose(args.target, args.installer)  # (a wrong target before looking for the project)
            if args.sanitize:
                raise UsageError("--sanitize: the desktop's sanitizer build, not with --board")
            return board.build(_project(args), args.target, installer=args.installer, clean=args.clean)
        kind = "sanitize" if args.sanitize else "desktop"
        return build.build(_project(args), kind, clean=args.clean)
    if c == "run":
        return run.run(
            _project(args),
            spec=args.scenario,
            input_text=args.input,
            seconds=args.seconds,
            seed=args.seed,
            view=args.view,
            out=args.out,
            sanitize=args.sanitize,
            capture=args.capture,
        )
    if c == "check":
        only = [n.strip() for n in args.only.split(",") if n.strip()] if args.only else None
        return checks.check(_project(args), full=args.full, only=only)
    if c == "docs":
        checkout = CHECKOUT
        root = project.find_root(Path(getattr(args, "project", None) or "."))
        if root is not None:
            try:
                checkout = project.load(root).lampwork_dir
            except UsageError:
                pass
        return docs.docs(checkout, page=args.page, query=args.query, limit=args.limit)
    if c == "play":
        return _play(args)
    if c == "mcp":
        return mcp_setup.setup(args.setup, uvx=args.uvx, project=getattr(args, "project", None))
    raise UsageError("give a command: new, build, run, check, docs or play (lampwork --help)")


FORMATTERS: Dict[str, Callable[[Dict[str, Any]], str]] = {
    "new": new.format_result,
    "build": lambda r: board.format_result(r) if r.get("kind") == "board" else build.format_result(r),
    "run": run.format_result,
    "check": checks.format_result,
    "docs": docs.format_result,
    "play": lambda r: f"player: exit status {r['exit_status']}" if "exit_status" in r else r.get("error", ""),
    "mcp": mcp_setup.format_result,
}


def _print(result: Dict[str, Any], as_json: bool, command: Optional[str]) -> None:
    if as_json:
        sys.stdout.write(json.dumps(result, indent=2, ensure_ascii=False) + "\n")
        return
    if "build" in result and command != "build" and not result.get("ok"):
        sys.stdout.write(result.get("error", "") + "\n" + build.format_result(result["build"]) + "\n")
        return
    fmt = FORMATTERS.get(command or "")
    sys.stdout.write((fmt(result) if fmt else json.dumps(result, indent=2)) + "\n")


def main(argv: Optional[List[str]] = None) -> int:
    """Runs one command; returns the exit status."""
    argv = list(sys.argv[1:] if argv is None else argv)
    as_json = "--json" in argv
    command = None
    try:
        args = parser().parse_args(argv)
        as_json = bool(getattr(args, "json", False))
        command = args.command
        if command is None:
            parser().print_help(sys.stderr)
            return 2
        if command == "mcp" and args.setup is None:  # (it owns stdin and stdout until its client goes)
            if as_json or args.uvx:
                raise UsageError(
                    f"--{'json' if as_json else 'uvx'}: only with --setup (the server's stdout is the protocol's)"
                )
            from .mcp_server import main as serve

            return serve(getattr(args, "project", None))
        result = _dispatch(args)
    except UsageError as e:
        _fail(str(e), as_json, 2)
        return 2
    except CommandError as e:
        _fail(str(e), as_json, 1)
        return 1
    except OSError as e:  # (a file or folder it couldn't read or write)
        _fail(str(e), as_json, 1)
        return 1
    except KeyboardInterrupt:
        procs.stop(wait=True)
        return 130
    except Exception as e:  # (a bug in lampwork: still one JSON document with --json)
        traceback.print_exc(file=sys.stderr)
        _fail(f"internal error ({e.__class__.__name__}: {e}): a bug in lampwork, not the game", as_json, 1)
        return 1
    _print(result, as_json, command)
    return 0 if result.get("ok") else 1


def _fail(message: str, as_json: bool, status: int) -> None:
    if as_json:
        sys.stdout.write(json.dumps({"ok": False, "error": message, "usage": status == 2}, indent=2) + "\n")
    else:
        sys.stderr.write(f"lampwork: {message}\n" if not message.startswith("lampwork") else message + "\n")
