# SPDX-License-Identifier: Apache-2.0
"""The MCP server's tools: lampwork_new, lampwork_build, lampwork_run, lampwork_check and lampwork_docs.

Each calls the command line's own functions (not the command line in a subprocess) and answers with the same JSON as
``lampwork <command> --json`` (structuredContent), a short summary that leads with what matters (the first error and
its hint, the failed checks), and for run and check the contact sheet as a PNG. A failure in the game (a build error, a
crash, a failed expectation or check) is a result with isError true: the agent reads it and fixes the game.
"""

from __future__ import annotations

import json
import re
import sys
import traceback
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional, Tuple

from . import board, build, checks, diagnostics, docs, images, new, project, run, schema_check
from .util import CHECKOUT, CommandError, UsageError

Result = Dict[str, Any]
Called = Tuple[Result, Optional[Path]]  # a command's result, and the project's folder (for its pictures)


@dataclass(frozen=True)
class Place:
    """Where the server works: the project a call without "project" means (LAMPWORK_PROJECT, else its folder)."""

    default_project: Path

    def resolve(self, given: Optional[str]) -> Path:
        """A "project" argument as a folder: absolute, or relative to the server's working folder."""
        if not given:
            return self.default_project
        p = Path(given).expanduser()
        return p if p.is_absolute() else Path.cwd() / p


@dataclass(frozen=True)
class Tool:
    """A tool: what tools/list says about it, and how a call is made and summed up."""

    name: str
    title: str
    description: str
    input_schema: Dict[str, Any]
    output_schema: Dict[str, Any]
    annotations: Dict[str, Any]
    call: Callable[[Dict[str, Any], Place], Called]
    summary: Callable[[Result, Optional[str]], str]  # (result, the picture shown or None)
    picture: Optional[Callable[[Result, Path], Optional[Path]]] = None
    quick: bool = False  # read-only and fast: answered at once, not queued behind builds
    json_text: bool = True  # also give the result as JSON text (for clients without structuredContent)

    def listing(self, version: str) -> Dict[str, Any]:
        """The tool as tools/list gives it to a client of this protocol version."""
        out: Dict[str, Any] = {"name": self.name, "description": self.description, "inputSchema": self.input_schema}
        if version >= "2025-06-18":  # (title and outputSchema came with 2025-06-18)
            out["title"] = self.title
            out["outputSchema"] = self.output_schema
        out["annotations"] = dict(self.annotations, title=self.title)
        return out


@dataclass
class Outcome:
    """A tool call's answer, before the protocol shapes it."""

    structured: Result
    text: str
    image: Optional[bytes] = None
    is_error: bool = False
    json_text: bool = True


# ---- the calls ----------------------------------------------------------------------------------------------------


def _project(args: Dict[str, Any], place: Place) -> project.Project:
    return project.discover(str(place.resolve(args.get("project"))))


def docs_checkout(start: Path) -> Path:
    """The Lampwork checkout whose docs a project reads: its lampwork.json's, else this one."""
    root = project.find_root(start)
    if root is not None:
        try:
            return project.load(root).lampwork_dir
        except UsageError:
            pass
    return CHECKOUT


def _call_new(args: Dict[str, Any], place: Place) -> Called:
    folder = place.resolve(args.get("project"))
    r = new.new(str(folder), name=args.get("name"), game_id=args.get("id"), template=args.get("template", "minimal"))
    return r, Path(r["dir"])


def _call_build(args: Dict[str, Any], place: Place) -> Called:
    if args.get("board") or args.get("target") is not None or args.get("installer"):
        board.choose(args.get("target"), bool(args.get("installer")))  # (a wrong target before the project)
        if args.get("sanitize"):
            raise UsageError("--sanitize: the desktop's sanitizer build, not with --board")
        proj = _project(args, place)
        r = board.build(proj, args.get("target"), installer=bool(args.get("installer")), clean=bool(args.get("clean")))
        return r, proj.root
    proj = _project(args, place)
    kind = "sanitize" if args.get("sanitize") else "desktop"
    return build.build(proj, kind, clean=bool(args.get("clean"))), proj.root


def _call_run(args: Dict[str, Any], place: Place) -> Called:
    proj = _project(args, place)
    spec = args.get("scenario")
    if spec and not Path(spec).is_absolute():
        # a scenario named relative to the project, not to wherever the server happens to run
        for c in (proj.root / spec, proj.scenarios_dir / spec, proj.scenarios_dir / (spec + ".json")):
            if c.is_file():
                spec = str(c)
                break
    r = run.run(
        proj,
        spec=spec,
        input_text=args.get("input"),
        seconds=args.get("seconds"),
        seed=args.get("seed"),
        view=args.get("view"),
        sanitize=bool(args.get("sanitize")),
        capture=args.get("capture"),
        words="",
    )
    return r, proj.root


def _call_check(args: Dict[str, Any], place: Place) -> Called:
    proj = _project(args, place)
    return checks.check(proj, full=bool(args.get("full")), only=args.get("only")), proj.root


def _call_docs(args: Dict[str, Any], place: Place) -> Called:
    checkout = docs_checkout(place.resolve(args.get("project")))
    r = docs.docs(checkout, page=args.get("page"), query=args.get("query"), limit=args.get("limit", docs.DEFAULT_LIMIT))
    return r, None


# ---- the pictures -------------------------------------------------------------------------------------------------


def _run_picture(r: Result, root: Path) -> Optional[Path]:
    sheet = r.get("sheet")
    return root / sheet if sheet and (root / sheet).is_file() else None


def _check_picture(r: Result, root: Path) -> Optional[Path]:
    """The sheet of the first failed check's run, else the smoke scenario's: what the agent should look at."""
    failed = [e for c in r.get("checks", []) if not c["ok"] for e in c.get("evidence", [])]
    passed = sorted((e for c in r.get("checks", []) for e in c.get("evidence", [])), key=lambda e: "/smoke/" not in e)
    for e in failed + passed:
        if e.endswith("sheet.png") and (root / e).is_file():
            return root / e
    return None


# ---- the summaries ------------------------------------------------------------------------------------------------


# The command line's advice, in the tools' words.
_TOOL_WORDS = (
    ("lampwork docs --query ", "lampwork_docs query: "),
    ("lampwork docs --page ", "lampwork_docs page: "),
    ("pass --project DIR", "pass project"),
    ("lampwork new <dir>", "lampwork_new"),
    ("then lampwork build --clean", "then lampwork_build with clean: true"),
    ("run lampwork build", "call lampwork_build"),
    ("run it with --sanitize", "call lampwork_run with sanitize: true"),
    ("lampwork run --sanitize finds", "lampwork_run with sanitize: true finds"),
    ("--project ", "project "),
)
# The command line's options an argument's error may name, as the tools' arguments are named.
_OPTIONS = re.compile(
    r"(?<![\w-])--(input|seconds|seed|capture|view|sanitize|scenario|name|id|template|full|only|board|target|"
    r"installer|clean)\b"
)


def _for_tools(text: str) -> str:
    for cli, tool in _TOOL_WORDS:
        text = text.replace(cli, tool)
    return text


def _diag(d: Dict[str, Any]) -> str:
    return "  " + _for_tools(diagnostics.format_one(d)).replace("\n", "\n  ")


def summary_new(r: Result, shown: Optional[str]) -> str:
    return "\n".join(
        [
            f'Made "{r["title"]}" ({r["id"]}, class {r["class"]}) in {r["dir"]} from the {r["template"]} template.',
            "Files: " + ", ".join(r["files"]) + ".",
            f"Next: read game/{r['id']}.cpp and AGENTS.md there, then call lampwork_build, lampwork_run and "
            f'lampwork_check with project "{r["dir"]}".',
            *([r["note"][:1].upper() + r["note"][1:] + "."] if r.get("note") else []),
        ]
    )


def summary_build(r: Result, shown: Optional[str] = None) -> str:
    if r.get("kind") == "board":
        return summary_board(r)
    diags = r.get("diagnostics", [])
    if r["ok"]:
        lines = [
            f"Built ({r['kind']}) in {r['seconds']:.1f} s, "
            + (f"{r['warnings']} warnings:" if r["warnings"] else "no warnings.")
        ]
        lines += [_diag(d) for d in diags[:5]]
        if r.get("environment_note"):
            lines.append(f"({r['environment_note']}.)")
        if r.get("targets", {}).get("run"):
            lines.append(f"Runner: {r['targets']['run']}. Next: lampwork_run, and look at its contact sheet.")
        return "\n".join(lines)
    errors = [d for d in diags if d["severity"] == "error"]
    if errors:
        lines = [f"Build FAILED: {r['errors']} errors. Fix the first one first:", _diag(errors[0])]
        rest = [d for d in diags if d is not errors[0]][:5]
        if rest:
            lines.append("Then:")
            lines += [_diag(d) for d in rest]
    else:
        lines = ["Build FAILED, with no compiler message found; the end of its log:"]
        lines += ["  | " + t for t in r.get("tail", [])[-15:]]
    lines.append(f"The whole log: {r['log']}")
    return "\n".join(lines)


def summary_board(r: Result) -> str:
    """A board build's summary: what was made and built, or the first error, then how it goes on the board."""
    what = board.describe(r["target"], r["installer"])
    diags = r.get("diagnostics", [])
    if not r.get("built") and "not_built" in r:
        lines = [f"Made the app for {what} in {r['app_dir']}; not built: {r['not_built']}. To build it by hand:"]
        lines += ["  " + c for c in r["commands"]]
    elif r["ok"]:
        lines = [
            f"Built the app for {what} in {r['app_dir']}, in {r['seconds']:.1f} s, "
            + (f"{r['warnings']} warnings in the game's and Lampwork's sources:" if r["warnings"] else "no warnings.")
        ]
        lines += [_diag(d) for d in diags[:5]]
        image = r.get("image")
        if image:
            share = f", {100 * image['share']:.1f}% of {image['partition']}" if image.get("share") else ""
            lines.append(f"Image: {image['path']}, {image['bytes']:,} bytes{share}.")
        hot = r.get("iram")
        if hot:
            lines.append(
                f"The engine's hot code is in IRAM ({hot['bytes']:,} bytes)."
                if hot["ok"]
                else f"The engine's hot code isn't all in IRAM (in flash: {', '.join(hot['in_flash']) or 'none'})."
            )
            if hot.get("not_linked"):
                lines.append(f"Not linked (the game uses none of their code): {', '.join(hot['not_linked'])}.")
    else:
        errors = [d for d in diags if d["severity"] == "error"]
        if errors:
            lines = [f"Board build FAILED: {r['errors']} errors. Fix the first one first:", _diag(errors[0])]
            lines += [_diag(d) for d in diags if d is not errors[0]][:5]
        else:
            lines = ["Board build FAILED, with no compiler message found; the end of its log:"]
            lines += ["  | " + t for t in r.get("tail", [])[-15:]]
        lines.append(f"The whole log: {r['log']}")
    lines += r.get("notes", [])
    if r["ok"]:
        lines.append(r["install"]["how"])
        lines += ["  " + c for c in r["install"]["commands"]]
    if r["install"].get("warning"):
        lines.append(r["install"]["warning"])
    return "\n".join(lines)


def _hud_line(hud: Dict[str, Any]) -> str:
    shown = {k: v for k, v in hud.items() if k not in ("score", "buttons")}
    return ", ".join(f"{k} {json.dumps(v, ensure_ascii=False)}" for k, v in shown.items())


def summary_run(r: Result, shown: Optional[str]) -> str:
    if "build" in r:
        return "Nothing ran: the build failed.\n" + summary_build(r["build"])
    dropped = [f"Dropped (the run is cut short): {d}." for d in r.get("dropped", [])]
    if "crash" in r:
        error = _for_tools(r["error"])
        lines = [error[:1].upper() + error[1:] + "."] + dropped
        lines += ["  " + s for s in (r.get("sanitizer") or r["crash"]["stderr"][-8:])[:8]]
        lines.append(f"Again (in a shell): {r['repro']}")
        return "\n".join(lines)
    lines: List[str] = []
    failed = [x for x in r["expect"] if not x["ok"]]
    if failed:
        lines.append(f"FAILED: {len(failed)} of {len(r['expect'])} expectations:")
        lines += [f"  {x['detail']}" for x in failed]
    if r.get("sanitizer"):
        lines.append("The sanitizer reported:")
        lines += ["  " + s for s in r["sanitizer"][:6]]
    for w in r["warnings"][:6]:
        fix = checks.WARNING_FIX.get(w["kind"])
        lines.append(f"Warning {w['kind']} at frame {w['frame']}: {w['detail']}" + (f" (fix: {fix})" if fix else ""))
    over = r["over"]
    ended = f"over at {over['seconds']:g} s ({r['ending'] or 'no ending text'})" if over["over"] else "not over"
    lines.append(f"{r['run_id']}: {r['frames_run']} frames ({r['seconds_run']:g} s), score {r['score']}, {ended}.")
    lines += dropped
    if r["events"]:
        lines.append("Events: " + ", ".join(f"{k} x{v}" for k, v in r["events"].items()) + ".")
    hud = _hud_line(r["hud"])
    if hud:
        lines.append("HUD at the end: " + hud + ".")
    if r.get("inspect"):
        cut = " (cut at 256 bytes: the keys after it are lost)" if r.get("inspect_cut") else ""
        lines.append(f"inspect() at the end{cut}: {r['inspect']}")
    if r.get("menu"):
        lines.append(f"A menu is open at the end: {json.dumps(r['menu'].get('title', ''), ensure_ascii=False)}.")
    b = r.get("board")
    if b:
        over = f"; {b['over']} frames over" if b["over"] else ""
        lines.append(
            f"Board estimate (a rough guide, about 9 ms off on scenes it wasn't fitted to; not a measurement): p95 "
            f"{b['ms_p95']:.1f} ms of the {b['budget_ms']:g} ms budget, most from {b['dominant']}{over}."
        )
    if r["expect"] and not failed:
        lines.append(f"Expectations: all {len(r['expect'])} held.")
    elif not r["expect"]:
        lines.append('No expectations: give the scenario an "expect" list to make this run a test.')
    for d in r.get("build_warnings", [])[:3]:
        lines.append("Build warning:" + _diag(d)[1:])
    times = ", ".join(f"{c['seconds']:g}s" for c in r["captures"][:12]) + (" ..." if len(r["captures"]) > 12 else "")
    where = "shown below" if shown else "not shown"
    lines.append(f"Contact sheet ({where}): {r['sheet']}, captures at {times}. Report: {r['report']}.")
    return "\n".join(lines)


def summary_check(r: Result, shown: Optional[str]) -> str:
    failed = [c for c in r["checks"] if not c["ok"]]
    passed = [c["name"] for c in r["checks"] if c["ok"]]
    which = " (full)" if r["full"] else ""
    if failed:
        lines = [f"Check FAILED: {len(failed)} of {len(r['checks'])} checks{which} failed:"]
        for c in failed:
            lines.append(f"  {c['name']}: {_for_tools(c['detail'])}")
            if c.get("repro"):
                lines.append(f"    again (in a shell): {c['repro']}")
        if passed:
            lines.append("Passed: " + ", ".join(passed) + ".")
    else:
        lines = [f"Check passed: all {len(passed)} checks{which} in {r['seconds']:.1f} s: " + ", ".join(passed) + "."]
        if not r["full"]:
            lines.append("Before calling the game done, run lampwork_check with full: true too.")
    for c in r["checks"]:
        if c.get("warning"):
            lines.append(f"Warning from {c['name']}: {_for_tools(c['detail'])}")
        elif c["name"] == "board_budget" and c["ok"] and not c.get("skipped"):
            lines.append(f"board_budget: {_for_tools(c['detail'])}")
    if shown:
        lines.append(f"Contact sheet shown below: {shown}.")
    return "\n".join(lines)


def summary_docs(r: Result, shown: Optional[str]) -> str:
    if "pages" in r:
        lines = ["Pages (lampwork_docs page: NAME, or the resource lampwork://docs/NAME):"]
        pad = max((len(p["name"]) for p in r["pages"]), default=0) + 1
        lines += [f"  {p['name']:<{pad}} {p['title']} ({p['file']}, {p['lines']} lines)" for p in r["pages"]]
        lines.append(
            "Headers (searched by lampwork_docs query: WORDS; read with page: NAME, or lampwork://headers/NAME):"
        )
        lines += [f"  {Path(h).name}: {r.get('about', {}).get(h, '')}".rstrip(": ") for h in r["headers"]]
        return "\n".join(lines)
    return docs.format_result(r)


# ---- the schemas --------------------------------------------------------------------------------------------------

PROJECT = {
    "type": "string",
    "minLength": 1,
    "description": "the game project's folder, absolute or relative to the server's working folder (default: "
    "LAMPWORK_PROJECT, else the server's working folder); a folder inside a project works too",
}
IMAGE = {
    "type": "boolean",
    "default": True,
    "description": "return the contact sheet as an image (false: only its path, to save context)",
}
_FAILED = {
    "error": {"type": "string", "description": "what went wrong, and what to do about it"},
    "usage": {"type": "boolean", "description": "true when the call itself was wrong: an argument, a file it names"},
}
DIAGNOSTIC = {
    "type": "object",
    "properties": {
        "file": {"type": ["string", "null"], "description": "relative to the project when inside it; null: the linker"},
        "line": {"type": ["integer", "null"]},
        "col": {"type": ["integer", "null"]},
        "severity": {"type": "string", "enum": ["error", "warning"]},
        "message": {"type": "string"},
        "hint": {"type": "string", "description": "a likely fix"},
        "notes": {"type": "array", "items": {"type": "object"}},
    },
    "required": ["file", "line", "col", "severity", "message"],
}
BUILD = {
    "ok": {"type": "boolean"},
    "kind": {"type": "string", "enum": [*build.KINDS, "board"], "description": "board: lampwork_build with board"},
    "build_dir": {"type": "string"},
    "configured": {"type": "boolean", "description": "CMake configured the build folder this time"},
    "seconds": {"type": "number"},
    "log": {"type": "string", "description": "the whole build log"},
    "diagnostics": {"type": "array", "items": DIAGNOSTIC, "description": "errors first, at most 20"},
    "truncated": {"type": "boolean"},
    "errors": {"type": "integer"},
    "warnings": {"type": "integer", "description": "the compiler's and linker's, not counting the environment's"},
    "environment": {"type": "integer", "description": "linker notes about this machine's set-up (LDFLAGS)"},
    "environment_note": {"type": "string"},
    "targets": {
        "type": "object",
        "properties": {"run": {"type": ["string", "null"]}, "play": {"type": ["string", "null"]}},
    },
    "tail": {"type": "array", "items": {"type": "string"}, "description": "the log's end, when no message was found"},
}
# A board build's own (lampwork_build with board): the app made, and when ESP-IDF was there to build it, how that went.
BOARD = {
    "target": {"type": "string", "enum": list(board.TARGETS)},
    "board": {"type": ["string", "null"], "description": "the board's name; null: headless, on a null board"},
    "installer": {"type": "boolean", "description": "built for the ESP-Mosaico's own installer"},
    "app_dir": {"type": "string", "description": "the ESP-IDF app, made afresh each time: build/board/<target>..."},
    "files": {"type": "array", "items": {"type": "string"}, "description": "the app's files"},
    "written": {"type": "array", "items": {"type": "string"}, "description": "those that changed this time"},
    "built": {"type": "boolean", "description": "ESP-IDF built it this time"},
    "not_built": {"type": "string", "description": "why ESP-IDF didn't run: it isn't set up where the server runs"},
    "commands": {"type": "array", "items": {"type": "string"}, "description": "the shell commands that build it"},
    "install": {
        "type": "object",
        "properties": {
            "how": {"type": "string"},
            "commands": {"type": "array", "items": {"type": "string"}},
            "warning": {"type": "string", "description": "what never to run on this board"},
        },
    },
    "notes": {"type": "array", "items": {"type": "string"}, "description": "what has and hasn't run on this target"},
    "other_warnings": {"type": "integer", "description": "warnings in ESP-IDF's and its components' sources"},
    "image": {
        "type": ["object", "null"],
        "properties": {
            "path": {"type": "string"},
            "bytes": {"type": "integer"},
            "partition": {"type": "string"},
            "partition_bytes": {"type": "integer"},
            "share": {"type": "number", "description": "of the partition, 0..1"},
        },
    },
    "iram": {
        "type": ["object", "null"],
        "description": "where the linker put the engine's hot code: ok when all of it is in IRAM",
        "properties": {
            "ok": {"type": "boolean"},
            "bytes": {"type": "integer"},
            "in_flash": {"type": "array", "items": {"type": "string"}},
            "not_linked": {"type": "array", "items": {"type": "string"}},
        },
    },
}


def _output(props: Dict[str, Any], *forms: List[str]) -> Dict[str, Any]:
    """An output schema: ok always, then one of the result's forms, or a failure ({ok: false, error, usage})."""
    return {
        "type": "object",
        "properties": {"ok": {"type": "boolean", "description": "false: something needs fixing"}, **props, **_FAILED},
        "required": ["ok"],
        "anyOf": [*({"required": list(f)} for f in forms), {"required": ["error"]}],
    }


def _input(props: Dict[str, Any], required: Tuple[str, ...] = ()) -> Dict[str, Any]:
    schema: Dict[str, Any] = {"type": "object", "properties": props, "additionalProperties": False}
    if required:
        schema["required"] = list(required)
    return schema


NEW_OUT = _output(
    {
        "dir": {"type": "string", "description": "the project's folder (absolute)"},
        "id": {"type": "string"},
        "title": {"type": "string"},
        "class": {"type": "string", "description": "the game's C++ class"},
        "template": {"type": "string"},
        "files": {"type": "array", "items": {"type": "string"}},
        "next": {"type": "array", "items": {"type": "string"}, "description": "the command lines to run next"},
        "note": {"type": "string", "description": "why no .mcp.json was written (a lampwork run by uvx)"},
    },
    ["dir", "id", "title", "class", "template", "files", "next"],
)
BUILD_OUT = _output(
    {**BUILD, **BOARD},
    ["kind", "build_dir", "seconds", "log", "diagnostics", "errors", "warnings", "targets"],
    ["kind", "target", "app_dir", "files", "built", "commands", "install"],
)
RUN_OUT = _output(
    {
        "run_id": {"type": "string", "description": "the run's name: its files are in runs/<run_id>/"},
        "dir": {"type": "string"},
        "scenario": {"type": "string"},
        "description": {"type": "string"},
        "seed": {"type": "integer"},
        "mode": {"type": "string", "enum": ["play", "demo", "bot"]},
        "frames": {"type": "integer", "description": "the frames asked for (30 a second)"},
        "dropped": {
            "type": "array",
            "items": {"type": "string"},
            "description": "inputs, captures and expectations a shorter run (seconds) left out: those after its end, "
            "and, when it is shorter than the scenario, the expectations about the whole run (not judged)",
        },
        "game": {"type": "object", "properties": {"id": {"type": "string"}, "title": {"type": "string"}}},
        "frames_run": {"type": "integer"},
        "seconds_run": {"type": "number"},
        "over": {"type": "object", "description": "{over, frame, seconds}: whether and when over() turned true"},
        "ending": {"type": "string"},
        "score": {"type": "number"},
        "progress": {"type": "number"},
        "hud": {"type": "object", "description": "the HUD at the end: the fields the game set"},
        "inspect": {
            "type": "string",
            "description": "the game's inspect() readout at the end (key=value pairs; report.json has it per capture)",
        },
        "inspect_cut": {"type": "boolean", "description": "true: the readout filled its 256 bytes and was cut there"},
        "menu": {"type": "object"},
        "events": {"type": "object", "additionalProperties": {"type": "integer"}, "description": "EV_*: count"},
        "taps": {"type": "array"},
        "expect": {
            "type": "array",
            "items": {
                "type": "object",
                "properties": {"ok": {"type": "boolean"}, "detail": {"type": "string"}},
                "required": ["ok", "detail"],
            },
        },
        "expect_ok": {"type": ["boolean", "null"], "description": "null: the scenario has no expectations"},
        "warnings": {"type": "array", "items": {"type": "object"}, "description": "the runner's (HUD limits, ...)"},
        "captures": {
            "type": "array",
            "items": {
                "type": "object",
                "properties": {"frame": {"type": "integer"}, "seconds": {"type": "number"}, "file": {"type": "string"}},
                "required": ["frame", "seconds", "file"],
            },
        },
        "sheet": {"type": "string", "description": "the contact sheet: every capture, labelled"},
        "report": {"type": "string", "description": "report.json: everything the run recorded"},
        "timing": {"type": "object"},
        "board": {
            "type": "object",
            "description": "{ms_p50, ms_p95, ms_max, budget_ms, over, dominant, note}: each frame's time on a board "
            "estimated from what it drew (a rough guide fitted to five of Ridgeback's scenes, about 9 ms off on "
            "others; not a measurement); "
            "report.json's draw has the counters",
        },
        "allocations": {"type": "object"},
        "stack": {"type": "object"},
        "sanitizer": {"type": "array", "items": {"type": "string"}},
        "crash": {
            "type": "object",
            "description": "{how (SIGSEGV, ...), in (step(), render(), ...), frame, demo (in the title demo), "
            "frames_done, stderr}",
        },
        "repro": {"type": "string", "description": "the runner's command line, to play it again"},
        "built": {"type": "boolean", "description": "the game was built first (a source was newer)"},
        "build_warnings": {"type": "array", "items": DIAGNOSTIC},
        "build": {"type": "object", "description": "the failed build's result (as lampwork_build's)"},
    },
    ["run_id", "frames_run", "score", "events", "expect", "warnings", "captures", "sheet", "report", "repro"],
    ["run_id", "crash", "repro"],
)
CHECK_OUT = _output(
    {
        "full": {"type": "boolean"},
        "passed": {"type": "integer"},
        "failed": {"type": "integer"},
        "warnings": {"type": "integer", "description": "checks that passed with a warning (board_budget)"},
        "seconds": {"type": "number"},
        "checks": {
            "type": "array",
            "items": {
                "type": "object",
                "properties": {
                    "name": {"type": "string"},
                    "ok": {"type": "boolean"},
                    "detail": {"type": "string", "description": "for a failure: what to fix"},
                    "evidence": {"type": "array", "items": {"type": "string"}},
                    "repro": {"type": "string", "description": "a command that shows it again"},
                    "skipped": {"type": "boolean"},
                    "warning": {"type": "boolean", "description": "passed, but worth a look (board_budget)"},
                },
                "required": ["name", "ok", "detail", "evidence", "repro"],
            },
        },
    },
    ["full", "passed", "failed", "seconds", "checks"],
)
DOCS_OUT = _output(
    {
        "pages": {"type": "array", "items": {"type": "object"}},
        "headers": {"type": "array", "items": {"type": "string"}},
        "about": {
            "type": "object",
            "additionalProperties": {"type": "string"},
            "description": "each header: what it holds, in a line",
        },
        "hint": {"type": "string"},
        "page": {"type": "string"},
        "file": {"type": "string"},
        "title": {"type": "string"},
        "text": {"type": "string"},
        "query": {"type": "string"},
        "count": {"type": "integer"},
        "closest": {"type": "boolean", "description": "nothing had every word: these have the most of them"},
        "truncated": {"type": "boolean"},
        "results": {
            "type": "array",
            "items": {
                "type": "object",
                "properties": {
                    "kind": {"type": "string"},
                    "symbol": {"type": "string"},
                    "signature": {"type": "string"},
                    "file": {"type": "string"},
                    "line": {"type": "integer"},
                    "snippet": {"type": "string"},
                    "about": {"type": "string", "description": "the header's overview (its first result only)"},
                    "partial": {
                        "type": "boolean",
                        "description": "true: it has only some of the words (after the few that have all of them)",
                    },
                },
                "required": ["kind", "symbol", "signature", "file", "line", "snippet"],
            },
        },
    },
    ["pages", "headers"],
    ["page", "file", "title", "text"],
    ["query", "count", "truncated", "results"],
)

WRITES = {"readOnlyHint": False, "destructiveHint": False, "openWorldHint": False}

TOOLS: Tuple[Tool, ...] = (
    Tool(
        name="lampwork_new",
        title="Make a game project",
        description=(
            "Make a Lampwork game project in a new or empty folder, outside the Lampwork checkout, from a template ("
            + ", ".join(sorted(new.templates()))
            + ": pick the one nearest the idea; the template argument says what each is): a small working game "
            "(game/<id>.cpp), CMakeLists.txt, lampwork.json, scenarios (smoke.json, idle.json and the template's own), "
            "README.md, AGENTS.md (the rules a game follows, and what to change first) and .mcp.json (not when "
            "this lampwork runs from uvx). Nothing is overwritten. Then read game/<id>.cpp and AGENTS.md, and change the game toward the idea."
        ),
        input_schema=_input(
            {
                "project": dict(
                    PROJECT,
                    description="the new project's folder: new or empty, outside the Lampwork "
                    "checkout (absolute, or relative to the server's working folder; default: "
                    "LAMPWORK_PROJECT, else the server's working folder)",
                ),
                "name": {
                    "type": "string",
                    "minLength": 1,
                    "maxLength": 32,
                    "description": 'the title players see, e.g. "Marble Hill" (default: from the folder\'s name)',
                },
                "id": {
                    "type": "string",
                    "pattern": project.ID_SCHEMA,
                    "description": f"the game's id: {project.ID_RULE} (default: from the folder's name)",
                },
                "template": {
                    "type": "string",
                    "enum": sorted(new.templates()),
                    "default": "minimal",
                    "description": "the template to start from: "
                    + "; ".join(f"{k}: {v}" for k, v in sorted(new.templates().items())),
                },
            }
        ),
        output_schema=NEW_OUT,
        annotations=dict(WRITES, idempotentHint=False),
        call=_call_new,
        summary=summary_new,
    ),
    Tool(
        name="lampwork_build",
        title="Build the game",
        description=(
            "Compile the game for the desktop with CMake (-Wall -Wextra -Werror on the game's sources). A failed "
            "build is a result with isError true: its diagnostics (file, line, col, message, and a hint for common "
            "mistakes) come errors first; fix the first one first. lampwork_run builds by itself when a source "
            "changed, so call this to see errors early. With board: make the game an ESP-IDF app for a chip in "
            "build/board/<target>[-installer]/ and, when ESP-IDF is set up where the server runs (idf.py on PATH), "
            "build it (minutes the first time); else the result gives the commands. It never flashes a board: the "
            "result says how to put the build on one."
        ),
        input_schema=_input(
            {
                "project": PROJECT,
                "sanitize": {
                    "type": "boolean",
                    "default": False,
                    "description": "the AddressSanitizer and UndefinedBehaviorSanitizer build (build/sanitize)",
                },
                "clean": {
                    "type": "boolean",
                    "default": False,
                    "description": "start the build folder afresh (with board: the app's)",
                },
                "board": {
                    "type": "boolean",
                    "default": False,
                    "description": "make the game an ESP-IDF app for a board and build it with ESP-IDF when it is "
                    "set up (docs page board)",
                },
                "target": {
                    "type": "string",
                    "enum": list(board.TARGETS),
                    "description": "the chip, with board: esp32s31 (the ESP-Mosaico; the default), esp32p4 "
                    "(headless, no board) or esp32s3 (the ESP32-S3-BOX-3, whose glue has never been compiled)",
                },
                "installer": {
                    "type": "boolean",
                    "default": False,
                    "description": "with board, for the ESP-Mosaico's own installer (ESP-Iris; esp32s31 only)",
                },
            }
        ),
        output_schema=BUILD_OUT,
        annotations=dict(WRITES, idempotentHint=True),
        call=_call_build,
        summary=summary_build,
    ),
    Tool(
        name="lampwork_run",
        title="Play a scenario",
        description=(
            "Play a scenario headless (fixed seed and 1/30 s steps, so a run repeats exactly) and return what "
            "happened: score, events, the HUD at the end, warnings, each expectation's result, and the contact sheet "
            "(the captures with the HUD, as a board shows them) as an image. Look at it: is the scene what you "
            "meant? A scenario is a file in scenarios/ (by name, e.g. smoke) or a path; input adds compact input, "
            'e.g. "y=1@0s-4s; x=0.5@2s-3s; action@5s; tap=120,200@6s" (held from-to, one-frame at). Files go to '
            "runs/<name>/. Builds first when a source changed. Failed expectations or a crash give isError true."
        ),
        input_schema=_input(
            {
                "project": PROJECT,
                "scenario": {
                    "type": "string",
                    "minLength": 1,
                    "description": "a scenario: a name in scenarios/ (smoke) or a path (default: scenarios/smoke.json; "
                    "with only input, a 10 s run)",
                },
                "input": {
                    "type": "string",
                    "minLength": 1,
                    "description": 'compact input, items split by ";", each <what>@<when>: "y=1@0s-4s", '
                    '"x=-0.6 absolute=1@8s-9s", "action@6s", "tap=120,200@5s", "button=0@3s", "choice=1@4s"',
                },
                "seconds": {
                    "type": "number",
                    "exclusiveMinimum": 0,
                    "maximum": 1800,
                    "description": "how long to play (overrides the scenario's; shorter, it leaves out what comes after "
                    "its end and doesn't judge the expectations about the whole run)",
                },
                "seed": {"type": "integer", "description": "the seed (overrides the scenario's)"},
                "view": {
                    "type": "string",
                    "enum": ["panel", "frame", "both"],
                    "description": "the pictures: panel (with the HUD, doubled), frame (240 x 240), or both",
                },
                "capture": {
                    "type": "string",
                    "minLength": 1,
                    "description": 'when to take pictures (overrides the scenario\'s): "every=0.5s", "0,1.8s,4.3s,end" '
                    'or "every=1s,end" (at most 120 a run)',
                },
                "sanitize": {
                    "type": "boolean",
                    "default": False,
                    "description": "play the sanitizer build: says where a crash comes from",
                },
                "image": IMAGE,
            }
        ),
        output_schema=RUN_OUT,
        annotations=dict(WRITES, idempotentHint=True),
        call=_call_run,
        summary=summary_run,
        picture=_run_picture,
    ),
    Tool(
        name="lampwork_check",
        title="Check the game",
        description=(
            "Run the checks every finished game passes: build_strict, deterministic, not_blank, input_matters, "
            "moves, demo_never_ends, reset_after_demo, no_play_alloc, hud_limits, save_roundtrip, expectations "
            "(every scenario's) and board_budget (only warns: frames whose board estimate is over 33 ms). full adds "
            "sanitize, dt_robust, stack_24k and frame_320x240. Each failed check says what to fix and gives a "
            "command that shows it again; isError is true while any fails. A game is done when this passes, with "
            "full too."
        ),
        input_schema=_input(
            {
                "project": PROJECT,
                "full": {"type": "boolean", "default": False, "description": "add the slow checks"},
                "only": {
                    "type": "array",
                    "items": {"type": "string", "enum": list(checks.NAMES)},
                    "minItems": 1,
                    "uniqueItems": True,
                    "description": "only these checks",
                },
                "image": IMAGE,
            }
        ),
        output_schema=CHECK_OUT,
        annotations=dict(WRITES, idempotentHint=True),
        call=_call_check,
        summary=summary_check,
        picture=_check_picture,
    ),
    Tool(
        name="lampwork_docs",
        title="Read the docs",
        description=(
            "Read Lampwork's docs and search its public headers, so the engine's API comes from its source, not "
            "from memory. query: words (e.g. draw_box, Camera poly, Hud meter_name) give declarations with "
            "file:line, signature and the comment above them (and each header's overview with its first result), "
            "and matching doc sections. page: a page (cli, scenarios, checks, mcp, ...) or a header "
            "(lampwork_terrain.h); with query, the one to search. Neither: the list of pages and headers."
        ),
        input_schema=_input(
            {
                "project": dict(
                    PROJECT,
                    description="a game project: its Lampwork checkout's docs are read "
                    "(default: LAMPWORK_PROJECT, else the server's working folder; else this checkout)",
                ),
                "page": {
                    "type": "string",
                    "minLength": 1,
                    "description": "a page or a header (lampwork_3d.h) to read, or to search within",
                },
                "query": {"type": "string", "minLength": 1, "description": "words to look for"},
                "limit": {
                    "type": "integer",
                    "minimum": 1,
                    "maximum": 50,
                    "default": docs.DEFAULT_LIMIT,
                    "description": "the most results",
                },
            }
        ),
        output_schema=DOCS_OUT,
        annotations={"readOnlyHint": True, "destructiveHint": False, "idempotentHint": True, "openWorldHint": False},
        call=_call_docs,
        summary=summary_docs,
        quick=True,
        json_text=False,  # (its text already holds the whole result)
    ),
)
BY_NAME: Dict[str, Tool] = {t.name: t for t in TOOLS}


def _failure(tool: str, message: str, usage: bool) -> Outcome:
    message = _OPTIONS.sub(r"\1", _for_tools(message))
    return Outcome({"ok": False, "error": message, "usage": usage}, f"{tool} failed: {message}", is_error=True)


def call(tool: Tool, arguments: Dict[str, Any], place: Place) -> Outcome:
    """Calls a tool. Wrong arguments and the game's failures come back as an Outcome with is_error, not raised."""
    problems = schema_check.check(arguments, tool.input_schema, "arguments")
    if problems:
        return _failure(tool.name, "; ".join(problems), True)
    try:
        result, root = tool.call(arguments, place)
    except UsageError as e:
        return _failure(tool.name, str(e), True)
    except (CommandError, OSError) as e:
        return _failure(tool.name, str(e), False)
    except Exception as e:  # (a bug here, not in the game: the server goes on, the log has the trace)
        traceback.print_exc(file=sys.stderr)
        return _failure(
            tool.name, f"internal error ({e.__class__.__name__}: {e}): a bug in lampwork, not the game", False
        )
    picture = tool.picture(result, root) if tool.picture and root and arguments.get("image", True) else None
    png = images.small_png(picture) if picture else None
    shown = picture.relative_to(root).as_posix() if png and picture and root else None
    return Outcome(
        structured=result,
        text=tool.summary(result, shown),
        image=png,
        is_error=not result.get("ok", False),
        json_text=tool.json_text,
    )
