# SPDX-License-Identifier: Apache-2.0
"""Running a game headless: a scenario turned into the runner's script, played by <id>_run into runs/<name>/, and its
report.json summed up with the scenario's expectations checked."""

from __future__ import annotations

import json
import os
import re
import shutil
import signal
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Dict, List, Optional

from . import build, expect, procs, scenario
from .project import Project
from .util import CommandError, UsageError, command_line, rel

TIMEOUT = 1800  # seconds a run may take
OLD_FILES = re.compile(
    r"^(report\.json|frames\.txt|sheet\.png|script\.txt|runner\.log|(frame|panel|save)-\d+\.(png|bin))$"
)
RUN_NAME = re.compile(r"[A-Za-z0-9_.+-]{1,64}")  # (whole names: fullmatch)
MADE_BY_RUN = "written by lampwork run"  # (in the first line of the script.txt each run writes)
CRASH = re.compile(r"^crash: (\w+) in (.+?)(?: at frame (\d+)( of the title demo)?)?$", re.M)
# The runner's and the C++ library's own frames in an allocation's call stack, skipped to find the game's.
_NOT_THE_GAME = re.compile(
    r"lampwork::runner::|^operator new|^\(anonymous namespace\)::allocate|^(?:[\w:<>,*& ]+ )?std::|^__|^_?malloc|"
    r"^_Znw|^_ZN8lampwork6runner|^_ZNK?St|^_ZN12_GLOBAL__N_18allocate"
)

# Hud's fields as a game leaves them when it doesn't set them (lampwork.h): a summary shows the others.
DEFAULT_HUD: Dict[str, Any] = {
    "score": 0,
    "lifetime": 0,
    "no_score": False,
    "meter": 1,
    "meter_color": "#FFFFFF",
    "meter_name": "",
    "meter2": 1,
    "meter2_color": "#FFFFFF",
    "meter2_name": "",
    "stage": 0,
    "line": "",
    "toast": "",
    "toast_seq": 0,
    "buttons": [],
    "cargo": -1,
    "map": False,
    "map_marks": 0,
    "map_truck_x": -1,
    "map_truck_y": 0,
    "map_truck_yaw": 0,
    "engine": -1,
    "engine_kind": 0,
    "quiet": False,
    "scan": False,
    "reversing": False,
    "title": "",
    "subtitle": "",
    "ambient_land": 0,
    "call": 0,
    "ground": 0,
    "music": 0,
    "key": 0,
}


@dataclass
class Played:
    """What a run of the runner left: its report (None if it crashed), where, and how it ended."""

    dir: Path
    script: Path
    report: Optional[dict]
    returncode: int
    stderr: str
    command: List[str]
    crash: Optional[Dict[str, Any]] = None
    sanitizer: List[str] = field(default_factory=list)
    kind: str = "desktop"


def made_by_run(out: Path) -> bool:
    """Whether a folder holds an earlier run's files (its script.txt says lampwork run wrote it)."""
    try:
        with open(out / "script.txt", encoding="utf-8", errors="replace") as f:
            first = f.readline()
    except OSError:
        return False
    return first.startswith("# ") and MADE_BY_RUN in first


def prepare(out: Path, shown: str) -> None:
    """Readies a run's folder: a new or empty one, or one an earlier run wrote, whose run files are removed (nothing
    else there is touched). Any other folder is refused, so a run never replaces someone's report.json."""
    if out.exists() and not out.is_dir():
        raise UsageError(f"{shown} is a file: give a folder for the run's files")
    if out.is_dir() and any(out.iterdir()) and not made_by_run(out):
        raise UsageError(
            f"{shown} holds files lampwork run didn't write: give a new or empty folder, or one an earlier run wrote"
        )
    out.mkdir(parents=True, exist_ok=True)
    for p in out.iterdir():
        if p.is_file() and OLD_FILES.match(p.name):
            p.unlink()


def info(exe: Path) -> Dict[str, Any]:
    """<id>_run --info: the game's id, title and frame size."""
    try:
        _, out, _ = procs.run([str(exe), "--info"], 60)
        return json.loads(out)
    except (OSError, ValueError) as e:
        raise CommandError(f"{exe} --info failed: {e}") from None


def _signal_name(code: int) -> str:
    if code < 0:
        try:
            return signal.Signals(-code).name
        except ValueError:
            return f"signal {-code}"
    return f"exit status {code}"


def _frames_done(out: Path) -> int:
    """How far a run that died got: the hashes written, or the last picture taken (the hashes are buffered)."""
    done = 0
    try:
        done = len((out / "frames.txt").read_text(encoding="utf-8").split())
    except OSError:
        pass
    for png in out.glob("*-*.png"):
        tail = png.stem.rsplit("-", 1)[-1]
        if tail.isdigit():
            done = max(done, int(tail) + 1)
    return done


def crashed(crash: Dict[str, Any]) -> str:
    """A crash in words: "crashed (SIGSEGV) in step() at frame 61", or "after at least 61 frames" when the runner
    couldn't say."""
    if crash.get("in"):
        where = f" in {crash['in']}"
        if crash.get("frame") is not None:
            where += f" at frame {crash['frame']}" + (" of the title demo" if crash.get("demo") else "")
        return f"crashed ({crash['how']}){where}"
    n = crash["frames_done"]
    return f"crashed ({crash['how']}) after at least {n} frame{'' if n == 1 else 's'}"


def _crash(code: int, stderr: str, out: Path, sanitizer: List[str]) -> Dict[str, Any]:
    """What the runner's death says: how, and where (its "crash: SIGSEGV in step() at frame 61" line)."""
    crash: Dict[str, Any] = {"how": "a sanitizer stopped it" if sanitizer else _signal_name(code)}
    m = CRASH.search(stderr)
    if m:
        if not sanitizer:
            crash["how"] = m.group(1)
        crash["in"] = m.group(2)
        crash["frame"] = int(m.group(3)) if m.group(3) else None
        crash["demo"] = bool(m.group(4))
    crash["frames_done"] = _frames_done(out)
    if crash.get("frame") is not None and not crash.get("demo"):
        crash["frames_done"] = max(crash["frames_done"], crash["frame"])
    crash["stderr"] = stderr.strip().splitlines()[-20:]
    return crash


def play(project: Project, plan: scenario.Plan, out: Path, kind: str = "desktop") -> Played:
    """Plays a plan with the built runner into out (cleared of an earlier run's files first)."""
    exe = build.executable(project, kind)
    if exe is None:
        raise CommandError(f"no runner built in {rel(project.build_dir(kind), project.root)}: run lampwork build")
    prepare(out, rel(out, project.root))
    script = out / "script.txt"
    script.write_text(plan.text(), encoding="utf-8")
    cmd = [str(exe), str(script), "--out", str(out), "--quiet"]
    env = dict(os.environ)
    if kind == "sanitize":
        env.setdefault("UBSAN_OPTIONS", "print_stacktrace=1:halt_on_error=1")
        env.setdefault("ASAN_OPTIONS", "halt_on_error=1")
    code, _, stderr = procs.run(cmd, TIMEOUT, env=env)
    (out / "runner.log").write_text(stderr, encoding="utf-8")
    # the project's files as the build names them in a sanitizer's report: relative, as everywhere else
    stderr = stderr.replace(project.root.resolve().as_posix() + "/", "")
    shown = [rel(exe, project.root), rel(script, project.root), "--out", rel(out, project.root)]
    played = Played(dir=out, script=script, report=None, returncode=code, stderr=stderr, command=shown, kind=kind)
    played.sanitizer = [
        line for line in stderr.splitlines() if "runtime error:" in line or "Sanitizer" in line or "SUMMARY:" in line
    ][:12]
    if code == 2:
        raise UsageError(f"the runner refused the script ({rel(script, project.root)}): {stderr.strip()}")
    if code == 0:
        try:
            played.report = json.loads((out / "report.json").read_text(encoding="utf-8"))
        except (OSError, ValueError) as e:
            raise CommandError(f"the runner wrote no readable report.json in {rel(out, project.root)}: {e}") from None
        return played
    if code == 1 and not played.sanitizer and not CRASH.search(stderr):
        raise CommandError(f"the runner couldn't read or write a file: {stderr.strip()}")
    played.crash = _crash(code, stderr, out, played.sanitizer)
    return played


def allocation_site(section: Dict[str, Any]) -> Optional[str]:
    """Where an allocation the runner traced came from: the first of the game's functions in its call stack, with its
    file and line when the debug info has them ("MarbleGame::step(float, lampwork::Input const&) at marble.cpp:141"),
    found with atos (macOS) or addr2line (elsewhere); None when nobody can say."""
    stack = section.get("where") or []
    if not stack:
        return None
    exe = stack[0].get("module", "")
    names = _symbolize(stack, exe)
    for frame, name in zip(stack, names):
        if frame.get("module") != exe or not name or _NOT_THE_GAME.search(name):
            continue
        return name
    return None


def _symbolize(stack: List[Dict[str, Any]], exe: str) -> List[Optional[str]]:
    """Each frame's function (and file:line when known), from the executable's symbols and debug info."""
    names: List[Optional[str]] = [f.get("symbol") or None for f in stack]
    mine = [i for i, f in enumerate(stack) if f.get("module") == exe]
    if not mine or not Path(exe).is_file():
        return _demangled(names)
    # (a return address points after its call: one byte back is the call's line)
    addrs = [int(stack[i]["address"], 16) - (1 if i else 0) for i in mine]
    base = int(stack[mine[0]].get("base", "0x0"), 16)
    lines: List[str] = []
    try:
        if sys.platform == "darwin" and shutil.which("atos"):
            code, out, _ = procs.run(["atos", "-o", exe, "-l", hex(base), *map(hex, addrs)], 30)
            lines = [_from_atos(line) for line in out.splitlines()] if code == 0 else []
        else:
            tool = shutil.which("addr2line") or shutil.which("llvm-addr2line")
            if tool:
                offsets = [a - base if _position_independent(exe) else a for a in addrs]
                code, out, _ = procs.run([tool, "-f", "-C", "-e", exe, *map(hex, offsets)], 30)
                pairs = out.splitlines()
                if code == 0:
                    lines = [_from_addr2line(pairs[k], pairs[k + 1]) for k in range(0, len(pairs) - 1, 2)]
    except (OSError, CommandError):
        lines = []
    if len(lines) == len(mine):
        for i, line in zip(mine, lines):
            names[i] = line or names[i]
    return _demangled(names)


def _demangled(names: List[Optional[str]]) -> List[Optional[str]]:
    """Mangled names ("_ZN10MarbleGame4stepEf...") as C++ writes them, with c++filt when there is one."""
    mangled = [i for i, n in enumerate(names) if n and n.startswith("_Z")]
    tool = shutil.which("c++filt") or shutil.which("llvm-cxxfilt")
    if not mangled or not tool:
        return names
    try:
        code, out, _ = procs.run([tool, *(names[i] or "" for i in mangled)], 30)
    except (OSError, CommandError):
        return names
    plain = out.splitlines()
    if code == 0 and len(plain) == len(mangled):
        for i, n in zip(mangled, plain):
            names[i] = n
    return names


def _from_atos(line: str) -> str:
    """atos's "f(int) (in game_run) (game.cpp:12)" as "f(int) at game.cpp:12" (or "f(int)")."""
    m = re.match(r"^(.*?) \(in [^)]*\)(?: \(([^)]*:\d+)\))?", line.strip())
    if not m or m.group(1).startswith("0x"):
        return ""
    return m.group(1) + (f" at {m.group(2)}" if m.group(2) else "")


def _from_addr2line(function: str, place: str) -> str:
    """addr2line's two lines (function, file:line) as "f(int) at game.cpp:12"."""
    if function.strip() in ("", "??"):
        return ""
    file, _, line = place.strip().rpartition(":")
    known = file and file != "??" and line.split(" ")[0].isdigit() and line != "0"
    return function.strip() + (f" at {Path(file).name}:{line.split(' ')[0]}" if known else "")


def _position_independent(exe: str) -> bool:
    """Whether an ELF executable is position-independent (its addresses are offsets from where it was loaded)."""
    try:
        with open(exe, "rb") as f:
            head = f.read(18)
    except OSError:
        return True
    return head[:4] != b"\x7fELF" or head[16] == 3  # ET_DYN


def _rounded(v: Any) -> Any:
    if isinstance(v, float):
        return round(v, 4)
    if isinstance(v, list):
        return [_rounded(x) for x in v]
    if isinstance(v, dict):
        return {k: _rounded(x) for k, x in v.items()}
    return v


def hud_shown(hud: Dict[str, Any]) -> Dict[str, Any]:
    """A HUD sample without the fields a game left as they were (the rest of report.json has them all)."""
    out = {}
    for k, v in hud.items():
        if k in DEFAULT_HUD and DEFAULT_HUD[k] == v:
            continue
        if k not in DEFAULT_HUD and (v == 0 or v is False or v == ""):
            continue
        out[k] = _rounded(v)
    return out


def summary(project: Project, played: Played, plan: scenario.Plan) -> Dict[str, Any]:
    """A run's result: the numbers first, then where its pictures are."""
    root = project.root
    r = played.report or {}
    out: Dict[str, Any] = {
        "ok": played.report is not None,
        "run_id": plan.name,
        "dir": rel(played.dir, root),
        "scenario": plan.source,
    }
    if plan.description:
        out["description"] = plan.description
    out["seed"], out["mode"], out["frames"] = plan.seed, plan.mode, plan.frames
    if plan.dropped:
        out["dropped"] = plan.dropped
    if played.crash:
        out["crash"] = played.crash
        where = (
            "the sanitizer's report says where (all of it in runner.log)"
            if played.kind == "sanitize"
            else "run it with --sanitize to find where"
        )
        out["error"] = f"the game {crashed(played.crash)}: {where}"
        if played.sanitizer:
            out["sanitizer"] = played.sanitizer
        out["repro"] = command_line(played.command)
        return out
    out["game"] = {"id": r["game"]["id"], "title": r["game"]["title"]}
    out["frames_run"], out["seconds_run"] = r["frames_run"], round(r["seconds_run"], 3)
    out["over"], out["ending"] = r["over"], r["ending"]
    out["score"], out["progress"] = r["score"], r["progress"]
    out["hud"] = hud_shown(r["end"]["hud"])
    if r["end"].get("inspect_text"):
        out["inspect"] = r["end"]["inspect_text"]
        if r["end"].get("inspect_cut"):
            out["inspect_cut"] = True
    menu = r["end"].get("menu")
    if menu and menu.get("open"):
        out["menu"] = menu
    out["events"] = {k: v["count"] for k, v in r["events"].items()}
    if r["taps"]:
        out["taps"] = r["taps"]
    results = expect.evaluate(plan.expect, r)
    out["expect"] = results
    out["expect_ok"] = all(x["ok"] for x in results) if results else None
    out["warnings"] = r["warnings"]
    shots = []
    for c in r["captures"]:
        files = c.get("files", {})
        name = files.get("panel") or files.get("frame")
        shots.append({"frame": c["frame"], "seconds": round(c["seconds"], 3), "file": rel(played.dir / name, root)})
    out["captures"] = shots
    out["sheet"] = rel(played.dir / r["sheet"], root)
    out["report"] = rel(played.dir / "report.json", root)
    out["timing"] = {
        "step_us_p95": round(r["timing"]["step_us"].get("p95", 0), 1),
        "render_us_p95": round(r["timing"]["render_us"].get("p95", 0), 1),
        "note": "desktop microseconds: compare runs with each other, not with a board",
    }
    draw = r.get("draw", {})
    if draw.get("counted") and draw.get("board_ms"):
        b, ms = draw["board"], draw["board_ms"]
        out["board"] = {
            "ms_p50": ms["p50"],
            "ms_p95": ms["p95"],
            "ms_max": ms["max"],
            "budget_ms": b["budget_ms"],
            "over": b["over"],
            "dominant": b.get("dominant", {}).get("kind"),
            "note": "an estimate from what each frame drew, fitted to five of Ridgeback's scenes: a rough guide, about "
            "9 ms off on others, not a measurement (examples/esp32/bench measures a chip)",
        }
    alloc = r["allocations"]
    out["allocations"] = {p: {k: alloc[p][k]["count"] for k in ("first_second", "rest")} for p in ("step", "render")}
    if r.get("stack", {}).get("measured"):
        out["stack"] = {k: r["stack"][k] for k in ("step", "render", "size")}
    if played.sanitizer:
        out["sanitizer"] = played.sanitizer
    out["repro"] = command_line(played.command)
    out["ok"] = out["expect_ok"] is not False and not played.sanitizer
    return out


def resolve(project: Project, spec: Optional[str], input_text: Optional[str]) -> tuple:
    """The scenario a run plays: (data, where, name, base folder)."""
    if spec:
        path = scenario.find(spec, project.root)
        data = scenario.load_file(path)
        name = path.stem + ("-input" if input_text else "")
        return data, rel(path, project.root), name, path.parent
    if input_text:
        return {}, "--input", "input", project.root
    smoke = project.scenarios_dir / "smoke.json"
    if smoke.is_file():
        return scenario.load_file(smoke), rel(smoke, project.root), "smoke", smoke.parent
    return {}, "(defaults)", "default", project.root


def run(
    project: Project,
    spec: Optional[str] = None,
    input_text: Optional[str] = None,
    seconds: Optional[float] = None,
    seed: Optional[int] = None,
    view: Optional[str] = None,
    out: Optional[str] = None,
    sanitize: bool = False,
    capture: Optional[str] = None,
    words: str = "--",
) -> Dict[str, Any]:
    """lampwork run: builds when the sources are newer, plays the scenario, checks its expectations. words: how the
    options are named in messages ("--" on the command line, "" for the MCP tool's arguments)."""
    if seconds is not None and not (0 < seconds <= scenario.MAX_FRAMES / scenario.FPS):
        raise UsageError(f"{words}seconds: more than 0, at most 1800 (30 minutes)")
    data, where, name, base = resolve(project, spec, input_text)
    extra = scenario.parse_input(input_text, words + "input") if input_text else None
    asked_capture = scenario.parse_capture(capture, words + "capture") if capture else None
    kind = "sanitize" if sanitize else "desktop"
    built = build.ensure(project, kind)
    if built is not None and not built["ok"]:
        return {"ok": False, "run_id": name, "error": "the build failed", "build": built}
    exe = build.executable(project, kind)
    game = info(exe)
    size = (int(game.get("frame_w", scenario.FRAME_W)), int(game.get("frame_h", scenario.FRAME_H)))
    plan = scenario.plan(
        data,
        where,
        name,
        base=base,
        seconds=seconds,
        seed=seed,
        view=view,
        extra_inputs=extra,
        size=size,
        capture=asked_capture,
        extra_where=words + "input",
    )
    if out:
        target = Path(out)
        if not target.is_absolute():
            target = Path.cwd() / target
    else:
        if not RUN_NAME.fullmatch(name):
            raise UsageError(
                f"the run's name \"{name}\" (from the scenario's file name) must be letters, digits, ., _, + or -"
            )
        target = project.runs_dir / name
    played = play(project, plan, target, kind)
    result = summary(project, played, plan)
    result["built"] = built is not None
    if built is not None and built.get("warnings"):
        result["build_warnings"] = built["diagnostics"]
    return result


def format_result(r: Dict[str, Any]) -> str:
    """A run's result for people."""
    if "build" in r:
        return "run: " + r["error"] + "\n" + build.format_result(r["build"])
    if "crash" in r:
        lines = [f"{r['run_id']}: {r['error']}"]
        lines += [f"  dropped (the run is cut short): {d}" for d in r.get("dropped", [])]
        lines += ["  " + s for s in r.get("sanitizer", [])[:6] or r["crash"]["stderr"][-6:]]
        lines.append(f"  again: {r['repro']}")
        return "\n".join(lines)
    over = r["over"]
    ended = f"over at {over['seconds']:g} s ({r['ending']})" if over["over"] else "not over"
    lines = [f"{r['run_id']}: {r['frames_run']} frames ({r['seconds_run']:g} s), score {r['score']}, {ended}"]
    lines += [f"  dropped (the run is cut short): {d}" for d in r.get("dropped", [])]
    hud = {k: v for k, v in r["hud"].items() if k not in ("score", "buttons")}
    if hud:
        lines.append("  hud: " + ", ".join(f"{k} {json.dumps(v, ensure_ascii=False)}" for k, v in hud.items()))
    if r.get("inspect"):
        lines.append(f"  inspect: {r['inspect']}")
    if r["events"]:
        lines.append("  events: " + ", ".join(f"{k} x{v}" for k, v in r["events"].items()))
    if r["expect"]:
        held = sum(1 for x in r["expect"] if x["ok"])
        lines.append(f"  expect: {held} of {len(r['expect'])} held")
        for x in r["expect"]:
            lines.append(f"    {'ok  ' if x['ok'] else 'FAIL'} {x['detail']}")
    for w in r["warnings"]:
        lines.append(f"  warning: {w['kind']} at frame {w['frame']}: {w['detail']}")
    b = r.get("board")
    if b:
        over = f", {b['over']} frames over" if b["over"] else ""
        lines.append(
            f"  board estimate: p95 {b['ms_p95']:.1f} ms of {b['budget_ms']:g} (p50 {b['ms_p50']:.1f}, max "
            f"{b['ms_max']:.1f}{over}), most from {b['dominant']}: a rough guide, not a measurement"
        )
    for s in r.get("sanitizer", [])[:4]:
        lines.append(f"  sanitizer: {s}")
    lines.append(f"  sheet: {r['sheet']}")
    lines.append(f"  report: {r['report']}")
    return "\n".join(lines)
