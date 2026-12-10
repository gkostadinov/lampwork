# SPDX-License-Identifier: Apache-2.0
"""lampwork check: the generic checks every game must pass before it is done.

Each result is {name, ok, detail, evidence (paths), repro (a command)}; a failed check's detail says what to fix. The
quick set takes a few seconds; --full adds the slower ones (a sanitizer build, odd frame times, the stack, another
frame size). The runs they make go to runs/check/<run>/.

board_budget only warns: it passes, with "warning": true, when a run's frames look too slow for a board. Its estimate
comes from what each frame drew (the engine's draw counters, report.json's "draw"): about 18.3 us a polygon, line,
glow or puff and 0.041 us a pixel, fitted to five of Ridgeback's scenes against rough times from an ESP32-S31 board
(the ESP-Mosaico), 22.5 to 38 ms. It is a rough guide, not a measurement: on a scene left out of the fit it is about
9 ms off, and it puts Ridgeback's 38 ms summit views at 25 to 30 ms, under the budget, so a pass doesn't promise a
board keeps up. examples/esp32/bench measures a chip.
"""

from __future__ import annotations

import copy
import json
import os
import re
import time
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional, Tuple

from . import build, docs, expect, procs, run, scenario
from .project import Project
from .util import UsageError, cli_words, command_line, rel

STACK_LIMIT = 24 * 1024  # the reference board's game task
LONG_SECONDS = 60
AFTER_DEMO_SECONDS = 10


@dataclass(frozen=True)
class Check:
    name: str
    full: bool  # only with --full
    requires: str


CHECKS = (
    Check("build_strict", False, "the game's sources build with -Wall -Wextra -Werror"),
    Check("deterministic", False, "the smoke scenario played twice gives the same frames"),
    Check("not_blank", False, "every capture from 1 s on has at least 4 colours and none over 99% of the frame"),
    Check("input_matters", False, "the smoke scenario's frames differ from the idle scenario's"),
    Check("moves", False, "the frames change within the first second"),
    Check("demo_never_ends", False, "60 s of the title demo without over()"),
    Check("reset_after_demo", False, "after 10 s of demo, reset() plays the smoke scenario as a fresh game does"),
    Check("no_play_alloc", False, "no allocations in step() or render() in the second half of a 60 s run"),
    Check("hud_limits", False, "HUD numbers finite, meters in 0..1, names stable, text ended, still() honest"),
    Check("save_roundtrip", False, "save(), then load() into a fresh game and save() again gives the same bytes"),
    Check("expectations", False, "every scenario's expect entries hold"),
    Check(
        "board_budget",
        False,
        "each run's frames fit a board's 33 ms at p95 by the draw counters' estimate (warns, never fails)",
    ),
    Check("sanitize", True, "the smoke scenario runs clean under AddressSanitizer and UndefinedBehaviorSanitizer"),
    Check("dt_robust", True, "a dt of 1/15 s and uneven frame times give no NaN, no out-of-range HUD, no blank frame"),
    Check("stack_24k", True, "step() and render() take at most 24 KB of stack (a board's game task)"),
    Check("frame_320x240", True, "the game builds and runs with a 320 x 240 frame"),
)
NAMES = tuple(c.name for c in CHECKS)
# What people look for among the checks that is another command's.
ELSEWHERE = {
    "board_build": "not a check: lampwork build --board makes the game an ESP-IDF app for a board and builds it with "
    "ESP-IDF (lampwork docs --page board)"
}

# What each runner warning means, and the fix.
WARNING_FIX = {
    "hud_nan": "a Hud number isn't finite: guard divisions (by dt, by a distance) and clamp what feeds it",
    "hud_range": "Hud meters (meter, meter2, cargo and the 0..1 sound levels) must stay in 0..1: clamp them in hud()",
    "hud_name_null": 'Hud::meter_name and meter2_name must be "" when there is none, never nullptr',
    "meter_name_unstable": "point Hud::meter_name at static text (a string literal), not a buffer that moves or is reused",
    "hud_name_dangling": "point Hud::meter_name at a string literal or a member of the game, never a buffer local to hud()",
    "hud_text_unended": "Hud text (line, toast, title) must end within its array: write it with snprintf",
    "menu_range": "Menu::rows must be 0..6",
    "still_differs": "still() said true while render() drew a different frame: say true only when nothing moves",
}
# What makes two runs of a game differ (in its code, comments and strings left out): (pattern, what to name).
NOT_SEEDED = (
    (re.compile(r"(?<![\w.>:])(?:std::)?s?rand\s*\("), "rand()"),
    (re.compile(r"\brandom_device\b"), "std::random_device"),
    (re.compile(r"\bstd::chrono\b|\bchrono::"), "std::chrono"),
    (re.compile(r"(?<![\w.>:])(?:std::)?time\s*\(\s*(?:nullptr|NULL|0|&)"), "time()"),
    (re.compile(r"(?<![\w.>:])(?:std::)?clock\s*\(\s*\)"), "clock()"),
    (re.compile(r"\bgettimeofday\s*\(|\bclock_gettime\s*\("), "the clock"),
    (re.compile(r"\besp_timer_get_time\s*\(|\bxTaskGetTickCount\s*\("), "the board's clock"),
)

# The runs each check needs.
NEEDS = {
    "build_strict": (),
    "deterministic": ("smoke", "smoke_again"),
    "not_blank": ("smoke",),
    "input_matters": ("smoke", "idle"),
    "moves": ("smoke",),
    "demo_never_ends": ("demo",),
    "reset_after_demo": ("smoke", "after_demo"),
    "no_play_alloc": ("long",),
    "hud_limits": ("smoke", "idle", "demo", "long", "roundtrip"),
    "save_roundtrip": ("roundtrip",),
    "expectations": ("smoke", "idle", "*scenarios"),
    "board_budget": ("smoke", "idle", "demo", "*scenarios"),
    "sanitize": ("sanitize",),
    "dt_robust": ("dt15", "jitter"),
    "stack_24k": ("stack",),
    "frame_320x240": ("w320",),
}
KIND_OF = {"sanitize": "sanitize", "w320": "w320"}
# What to draw less of, by what weighs most in a frame's board estimate (report.json's draw.board.dominant.kind).
LIGHTER = {
    "fill_poly": "fewer polygons: coarser or fewer far cells, a nearer far edge, fewer or simpler models",
    "tint_poly": "fewer see-through polygons (shadows, water, glass)",
    "line": "fewer lines",
    "glow": "fewer or smaller glows",
    "dot": "fewer motes and specks (Motes: draw the count step() moves; the effects' drops and grit)",
    "puffs": "fewer or smaller puffs (dust, smoke, spray, clouds)",
    "sky": "less sky: give Sky::set_cover() the elevations the land will surely cover, so the sky skips them",
    "outline": "fewer outlined models",
}


def _result(name: str, ok: bool, detail: str, evidence: Optional[List[str]] = None, repro: str = "") -> Dict[str, Any]:
    return {"name": name, "ok": ok, "detail": detail, "evidence": evidence or [], "repro": repro}


def _hashes(played: run.Played) -> List[str]:
    try:
        return (played.dir / "frames.txt").read_text(encoding="utf-8").split()
    except OSError:
        return []


def _first_difference(a: List[str], b: List[str]) -> Optional[int]:
    for i, (x, y) in enumerate(zip(a, b)):
        if x != y:
            return i
    return None if len(a) == len(b) else min(len(a), len(b))


def _blank(capture: dict) -> Optional[str]:
    """Why a capture looks blank, or None."""
    col = capture.get("colors", {})
    if col.get("distinct", 0) < 4 or col.get("top_share", 1) > 0.99:
        return (
            f"frame {capture['frame']} is {col.get('top_share', 1) * 100:.1f}% {col.get('top')} "
            f"({col.get('distinct')} colours)"
        )
    return None


class Checker:
    """Runs the checks asked for on a project."""

    def __init__(self, project: Project, full: bool, only: Optional[List[str]]):
        self.project = project
        self.root = project.root
        names = [c.name for c in CHECKS if full or not c.full]
        if only:
            for n in only:
                if n in ELSEWHERE:
                    raise UsageError(f"{n}: {ELSEWHERE[n]}")
                if n not in NAMES:
                    raise UsageError(f'no check "{n}" (checks: {", ".join(NAMES)})')
            names = [n for n in NAMES if n in only]
        self.names = names
        self.full = full
        self.played: Dict[str, Any] = {}  # run name: Played, or the error (str) that stopped it
        self.plans: Dict[str, scenario.Plan] = {}
        self.builds: Dict[str, Dict[str, Any]] = {}
        self.smoke: Optional[dict] = None
        self.smoke_error = ""

    # ---- the runs ------------------------------------------------------------------------------------------------

    def _scenario(self, stem: str) -> Tuple[Optional[dict], str]:
        path = self.project.scenarios_dir / f"{stem}.json"
        if not path.is_file():
            return None, f"{rel(path, self.root)} is missing"
        try:
            return scenario.load_file(path), ""
        except UsageError as e:
            return None, str(e)

    def _variant(self, base: dict, **changes: Any) -> dict:
        """The smoke scenario changed for a check: its expectations and captures dropped, the changes made."""
        d = copy.deepcopy(base)
        d.pop("expect", None)
        d["capture"] = changes.pop("capture", ["end"])
        d.update(changes)
        return d

    def _specs(self, wanted: List[str]) -> Dict[str, Tuple[dict, str, Path]]:
        """Each run's scenario: (data, where, base folder)."""
        root, sc = self.root, self.project.scenarios_dir
        specs: Dict[str, Tuple[dict, str, Path]] = {}
        smoke = self.smoke
        smoke_where = rel(sc / "smoke.json", root)
        frames = 0
        if smoke is not None:
            try:
                frames = scenario.plan(smoke, smoke_where, "smoke", base=sc).frames
            except UsageError as e:
                self.smoke_error, smoke = str(e), None
        if smoke is not None:
            specs["smoke"] = (smoke, smoke_where, sc)
            specs["smoke_again"] = (smoke, smoke_where, sc)
            specs["after_demo"] = (
                dict(smoke, after_demo=f"{AFTER_DEMO_SECONDS}s"),
                smoke_where + " after 10 s of demo",
                sc,
            )
            long = self._variant(smoke, seconds=LONG_SECONDS, stop="never", view="frame")
            long.pop("frames", None)
            specs["long"] = (long, smoke_where + " for 60 s", sc)
            trip = self._variant(smoke, stop="never", view="frame")
            trip["inputs"] = list(trip.get("inputs", [])) + [{"at": max(1, frames // 2), "roundtrip": True}]
            specs["roundtrip"] = (trip, smoke_where + " with a save roundtrip", sc)
            specs["dt15"] = (
                self._variant(smoke, dt=1 / 15, view="frame", capture={"every": "1s"}),
                smoke_where + " at dt 1/15",
                sc,
            )
            specs["jitter"] = (
                self._variant(smoke, dt="jitter", view="frame", capture={"every": "1s"}),
                smoke_where + " with uneven dt",
                sc,
            )
            specs["stack"] = (
                self._variant(smoke, measure_stack=True, view="frame"),
                smoke_where + " measuring the stack",
                sc,
            )
            specs["sanitize"] = (self._variant(smoke, view="frame"), smoke_where + " under the sanitizers", sc)
            specs["w320"] = (
                self._variant(smoke, view="frame", capture={"every": "2s"}),
                smoke_where + " at 320 x 240",
                sc,
            )
            seed = smoke.get("seed", 1)
        else:
            seed = 1
        idle, why = self._scenario("idle")
        if idle is None:
            idle = {"seed": seed, "seconds": scenario.DEFAULT_SECONDS}
        specs["idle"] = (idle, rel(sc / "idle.json", root) if not why else "an idle run (no scenarios/idle.json)", sc)
        specs["demo"] = (
            {"seed": seed, "mode": "demo", "seconds": LONG_SECONDS, "capture": ["end"], "view": "frame"},
            "60 s of the title demo",
            sc,
        )
        if "*scenarios" in wanted:
            for p in sorted(sc.glob("*.json")):
                if p.stem not in ("smoke", "idle"):
                    try:
                        specs["scenario-" + p.stem] = (scenario.load_file(p), rel(p, root), sc)
                    except UsageError as e:
                        self.played["scenario-" + p.stem] = str(e)
        return specs

    def _play(self, name: str, spec: Tuple[dict, str, Path], size: Tuple[int, int]) -> None:
        data, where, base = spec
        kind = KIND_OF.get(name, "desktop")
        try:
            plan = scenario.plan(data, where, name, base=base, size=size)
            self.plans[name] = plan
            self.played[name] = run.play(self.project, plan, self.project.runs_dir / "check" / name, kind)
        except Exception as e:  # (any failure is that run's: the other checks go on)
            self.played[name] = str(e) or e.__class__.__name__

    def _sizes(self, kinds: List[str]) -> Dict[str, Tuple[int, int]]:
        sizes = {}
        for kind in kinds:
            exe = build.executable(self.project, kind)
            if exe is not None:
                g = run.info(exe)
                sizes[kind] = (int(g.get("frame_w", 240)), int(g.get("frame_h", 240)))
        return sizes

    def _not_seeded(self) -> Optional[str]:
        """The first place a game's code reads the clock or rand(), which makes its runs differ: "game/a.cpp:12:
        rand()"."""
        files: List[Path] = []
        for src in self.project.sources:
            path = self.root / src
            files.append(path)
            for pattern in ("*.h", "*.hpp"):
                files += sorted(path.parent.glob(pattern))
        seen = set()
        for path in files:
            if path in seen:
                continue
            seen.add(path)
            try:
                code = docs._clean(path.read_text(encoding="utf-8", errors="replace"))[0]
            except OSError:
                continue
            for pattern, what in NOT_SEEDED:
                m = pattern.search(code)
                if m:
                    return f"{rel(path, self.root)}:{code.count(chr(10), 0, m.start()) + 1}: {what}"
        return None

    def play_all(self, wanted: List[str]) -> None:
        specs = self._specs(wanted)
        names = [n for n in specs if n in wanted or (n.startswith("scenario-") and "*scenarios" in wanted)]
        for n in wanted:
            if n not in specs and n != "*scenarios" and n not in self.played:
                self.played[n] = self.smoke_error or f"no scenario for the {n} run"
        kinds = sorted({KIND_OF.get(n, "desktop") for n in names})
        for kind in kinds:
            if kind != "desktop":
                self.builds[kind] = build.build(self.project, kind)
        sizes = self._sizes(kinds)
        jobs = []
        for n in names:
            kind = KIND_OF.get(n, "desktop")
            if kind != "desktop" and not self.builds[kind]["ok"]:
                self.played[n] = f"the {kind} build failed"
                continue
            jobs.append(n)
        with ThreadPoolExecutor(max_workers=max(1, min(8, os.cpu_count() or 2))) as pool:
            try:
                list(
                    pool.map(lambda n: self._play(n, specs[n], sizes.get(KIND_OF.get(n, "desktop"), (240, 240))), jobs)
                )
            except BaseException:  # (an interrupt: the runs still going are stopped, not waited for)
                procs.stop(wait=False)
                raise

    def _get(self, name: str) -> Tuple[Optional[run.Played], str]:
        """A run that worked, or why not."""
        p = self.played.get(name)
        if isinstance(p, run.Played):
            if p.crash:
                return None, (
                    f"the {name} run {run.crashed(p.crash)}: "
                    f"lampwork run --sanitize finds where; again: {command_line(p.command)}"
                )
            return p, ""
        return None, p or f"the {name} run wasn't made"

    def _evidence(self, *names: str) -> List[str]:
        out = []
        for n in names:
            p = self.played.get(n)
            if isinstance(p, run.Played):
                for f in ("report.json", "sheet.png", "frames.txt"):
                    if (p.dir / f).is_file():
                        out.append(rel(p.dir / f, self.root))
        return out

    def _repro(self, name: str) -> str:
        p = self.played.get(name)
        return command_line(p.command) if isinstance(p, run.Played) else ""

    # ---- the checks ----------------------------------------------------------------------------------------------

    def build_strict(self) -> Dict[str, Any]:
        b = self.builds["desktop"]
        repro = command_line(cli_words("build", "--project", str(self.root)))
        evidence = [b["log"]]
        if not b["ok"]:
            first = "; ".join(f"{d.get('file')}:{d.get('line')}: {d['message']}" for d in b["diagnostics"][:3])
            return _result("build_strict", False, f"the build failed: {first or 'see the log'}", evidence, repro)
        compdb = self.project.build_dir("desktop") / "compile_commands.json"
        if compdb.is_file():
            evidence.append(rel(compdb, self.root))
            try:
                entries = json.loads(compdb.read_text(encoding="utf-8"))
            except ValueError:
                entries = []
            for src in self.project.sources:
                full = (self.root / src).resolve()
                cmd = next((e for e in entries if Path(e.get("file", "")).resolve() == full), None)
                if cmd is None:
                    continue
                words = cmd.get("command") or " ".join(cmd.get("arguments", []))
                missing = [f for f in ("-Wall", "-Wextra", "-Werror") if f not in words.split()]
                if missing and "/W4" not in words:
                    return _result(
                        "build_strict",
                        False,
                        f"{src} is compiled without {' '.join(missing)}: don't turn LAMPWORK_WERROR off or change the "
                        "game's warning flags in CMakeLists.txt",
                        evidence,
                        repro,
                    )
        exe = build.executable(self.project)
        game = run.info(exe) if exe else {}
        not_seeded = self._not_seeded()
        if not_seeded:
            return _result(
                "build_strict",
                False,
                f"{not_seeded} makes runs differ (each must be the same for the same seed and input): use lampwork::Rng "
                "(lampwork_common.h) seeded in reset(), and count time in frames or the dt step() gets",
                evidence,
                repro,
            )
        if game.get("id") != self.project.id:
            return _result(
                "build_strict",
                False,
                f'LAMPWORK_GAME names the game "{game.get("id")}" but lampwork.json says "{self.project.id}": use one id',
                evidence,
                repro,
            )
        if b.get("warnings"):
            return _result(
                "build_strict",
                True,
                f"built; {b['warnings']} warnings outside the game's sources (see the log)",
                evidence,
                repro,
            )
        return _result("build_strict", True, "built with -Wall -Wextra -Werror, no warnings", evidence, repro)

    def deterministic(self) -> Dict[str, Any]:
        a, why = self._get("smoke")
        b, why2 = self._get("smoke_again")
        if not a or not b:
            return _result("deterministic", False, why or why2)
        ha, hb = _hashes(a), _hashes(b)
        diff = _first_difference(ha, hb)
        ev = [rel(a.dir / "frames.txt", self.root), rel(b.dir / "frames.txt", self.root)]
        if diff is None:
            return _result("deterministic", True, f"two runs gave the same {len(ha)} frames", ev, self._repro("smoke"))
        return _result(
            "deterministic",
            False,
            f"two runs of the same scenario differ from frame {diff}: something depends on more than the seed and the "
            "input. Look for members reset() doesn't set, static or global state, or pointer values used as numbers; "
            "don't use rand(), time() or a clock (use lampwork::Rng seeded in reset())",
            ev,
            self._repro("smoke"),
        )

    def not_blank(self) -> Dict[str, Any]:
        p, why = self._get("smoke")
        if not p:
            return _result("not_blank", False, why)
        caps = [c for c in p.report["captures"] if c["frame"] >= scenario.FPS] or p.report["captures"]
        bad = [b for b in (_blank(c) for c in caps) if b]
        ev = self._evidence("smoke")
        if bad:
            return _result(
                "not_blank",
                False,
                "; ".join(bad[:3]) + ": render() must draw the whole frame every time (it isn't cleared for you) and "
                "the camera must look at the scene; look at the sheet",
                ev,
                self._repro("smoke"),
            )
        least = min(c["colors"]["distinct"] for c in caps)
        return _result(
            "not_blank", True, f"{len(caps)} captures, at least {least} colours each", ev, self._repro("smoke")
        )

    def input_matters(self) -> Dict[str, Any]:
        a, why = self._get("smoke")
        b, why2 = self._get("idle")
        if not a or not b:
            return _result("input_matters", False, why or why2)
        if self.plans["smoke"].seed != self.plans["idle"].seed:
            return _result(
                "input_matters",
                False,
                f"scenarios/idle.json's seed ({self.plans['idle'].seed}) isn't the smoke scenario's "
                f"({self.plans['smoke'].seed}): give it the same seed, so that only the input differs",
            )
        if self.plans["smoke"].inputs == 0:
            return _result(
                "input_matters",
                False,
                "scenarios/smoke.json has no inputs: give it the game's controls (holds of x and y, the action, taps)",
                self._evidence("smoke"),
            )
        ha, hb = _hashes(a), _hashes(b)
        n = min(len(ha), len(hb))
        if ha[:n] != hb[:n] or len(ha) != len(hb):
            return _result(
                "input_matters", True, "the smoke scenario's input changed the frames", self._evidence("smoke", "idle")
            )
        return _result(
            "input_matters",
            False,
            "the smoke scenario's frames are the idle scenario's: step() must read Input (x, y, action, tap_x/tap_y, "
            "button) and the smoke scenario must use the game's controls",
            self._evidence("smoke", "idle"),
            self._repro("smoke"),
        )

    def moves(self) -> Dict[str, Any]:
        p, why = self._get("smoke")
        if not p:
            return _result("moves", False, why)
        h = _hashes(p)[: scenario.FPS]
        if len(set(h)) > 1:
            return _result(
                "moves", True, f"{len(set(h))} different frames in the first second", self._evidence("smoke")
            )
        return _result(
            "moves",
            False,
            "the first second's frames are all the same: something should move from the start (the player, the camera, "
            "the world's life: water, clouds, a bob); render() may be drawing a fixed picture",
            self._evidence("smoke"),
            self._repro("smoke"),
        )

    def demo_never_ends(self) -> Dict[str, Any]:
        p, why = self._get("demo")
        if not p:
            return _result("demo_never_ends", False, why)
        over = p.report["over"]
        if not over["over"]:
            return _result(
                "demo_never_ends", True, "60 s of demo, never over", self._evidence("demo"), self._repro("demo")
            )
        return _result(
            "demo_never_ends",
            False,
            f"the title demo ended at {over['seconds']:g} s (over() true): a demo (reset(seed, true)) plays itself "
            "forever behind the title: don't end it (no timers running out, no losing), or start it over",
            self._evidence("demo"),
            self._repro("demo"),
        )

    def reset_after_demo(self) -> Dict[str, Any]:
        a, why = self._get("smoke")
        b, why2 = self._get("after_demo")
        if not a or not b:
            return _result("reset_after_demo", False, why or why2)
        diff = _first_difference(_hashes(a), _hashes(b))
        ev = [rel(a.dir / "frames.txt", self.root), rel(b.dir / "frames.txt", self.root)]
        if diff is None:
            return _result("reset_after_demo", True, "after 10 s of demo, the run matches a fresh game's", ev)
        return _result(
            "reset_after_demo",
            False,
            f"after 10 s of demo, reset(seed, false) gave a different run from frame {diff}: reset() must set every "
            "member again, including what the demo changed (the camera, timers, effects, particles, caches), keep "
            "no state in static or global variables, and not use rand(), time() or a clock (use lampwork::Rng seeded "
            "in reset())",
            ev,
            self._repro("after_demo"),
        )

    def no_play_alloc(self) -> Dict[str, Any]:
        p, why = self._get("long")
        if not p:
            return _result("no_play_alloc", False, why)
        r = p.report
        half = r["frames_run"] // 2
        alloc = r["allocations"]
        if not alloc.get("counted"):
            return _result("no_play_alloc", True, "allocations aren't counted on this platform", self._evidence("long"))
        late, early = [], []
        for call in ("step", "render"):
            rest = alloc[call]["rest"]
            if rest["count"] and rest.get("last") is not None and rest["last"] >= half:
                site = run.allocation_site(rest)
                where = (
                    f", the first from {site}"
                    if site
                    else f" (to see where: a debugger's breakpoint on operator new from frame {(rest['frames'] or [0])[0]})"
                )
                late.append(
                    f"{call}() allocated {rest['count']} times ({rest['bytes']} bytes) after the first second, "
                    f"the last at frame {rest['last']}{where}"
                )
            elif rest["count"]:
                early.append(
                    f"{call}() allocated {rest['count']} times between 1 s and {half / 30:g} s (frames "
                    f"{rest['frames']})"
                )
        ev = self._evidence("long")
        if late:
            return _result(
                "no_play_alloc",
                False,
                "; ".join(late) + ": no new, growing std::vector, std::string or std::function in step() or render(); "
                "size fixed arrays or pools in the class (or reserve() them in reset())",
                ev,
                self._repro("long"),
            )
        first = sum(alloc[c]["first_second"]["count"] for c in ("step", "render"))
        if early:
            return {
                **_result(
                    "no_play_alloc",
                    True,
                    "allowed, but better without (a board's game allocates nothing once running): " + "; ".join(early),
                    ev,
                    self._repro("long"),
                ),
                "warning": True,
            }
        return _result(
            "no_play_alloc",
            True,
            f"no allocations after the first second ({first} in it)"
            if first
            else "no allocations in step() or render()",
            ev,
        )

    def hud_limits(self) -> Dict[str, Any]:
        seen: Dict[str, Tuple[str, dict]] = {}
        missing = []
        for name in NEEDS["hud_limits"]:
            p, why = self._get(name)
            if not p:
                missing.append(why)
                continue
            for w in p.report["warnings"]:
                if w["kind"] != "id_mismatch" and w["kind"] not in seen:
                    seen[w["kind"]] = (name, w)
        if seen:
            parts = [
                f"{w['detail']} (the {name} run, frame {w['frame']}): {WARNING_FIX.get(kind, 'see report.json')}"
                for kind, (name, w) in seen.items()
            ]
            first = next(iter(seen.values()))[0]
            return _result("hud_limits", False, "; ".join(parts), self._evidence(first), self._repro(first))
        if missing:
            return _result("hud_limits", False, missing[0])
        return _result("hud_limits", True, "no HUD or menu warnings in the smoke, idle, demo and 60 s runs")

    def save_roundtrip(self) -> Dict[str, Any]:
        p, why = self._get("roundtrip")
        if not p:
            return _result("save_roundtrip", False, why)
        ev, repro = self._evidence("roundtrip"), self._repro("roundtrip")
        trips = p.report["roundtrips"]
        if not trips:
            return _result("save_roundtrip", False, "the run ended before its roundtrip frame", ev, repro)
        t = trips[0]
        if t["size"] == 0:
            return _result("save_roundtrip", True, "the game keeps no save (save() returns 0): nothing to check", ev)
        if not t["taken"]:
            return _result(
                "save_roundtrip",
                False,
                f"a fresh game's resume() refused the {t['size']} bytes save() wrote: load() must take what save() "
                "writes (check its size and version checks)",
                ev,
                repro,
            )
        if not t["resave_same"]:
            return _result(
                "save_roundtrip",
                False,
                f"save() after load() wrote different bytes ({t['resave_size']} for {t['size']}): load() must restore "
                "everything save() writes, and save() must write nothing else (no padding left unset, no pointers)",
                ev,
                repro,
            )
        note = (
            "" if t["next_same"] else " (the next frame differs: fine for a save that keeps progress, not the moment)"
        )
        return _result("save_roundtrip", True, f"{t['size']} bytes saved, loaded and saved again the same{note}", ev)

    def expectations(self) -> Dict[str, Any]:
        failed, held, problems, evidence, again = [], 0, [], [], []
        names = ["smoke", "idle"] + sorted(n for n in self.played if n.startswith("scenario-"))
        for name in names:
            p = self.played.get(name)
            if isinstance(p, str):
                problems.append(p)
                continue
            if name == "idle" and not (self.project.scenarios_dir / "idle.json").is_file():
                continue
            p, why = self._get(name)
            if not p:
                problems.append(why)
                continue
            for r in expect.evaluate(self.plans[name].expect, p.report):
                if r["ok"]:
                    held += 1
                else:
                    failed.append(f"{self.plans[name].source}: {r['detail']}")
                    evidence += self._evidence(name)
                    command = command_line(
                        cli_words("run", Path(self.plans[name].source).stem, "--project", str(self.root))
                    )
                    if command not in again:
                        again.append(command)
        if problems or failed:
            return _result("expectations", False, "; ".join(problems + failed), sorted(set(evidence)), "; ".join(again))
        if held == 0:
            return _result(
                "expectations",
                True,
                "no expectations in scenarios/*.json: add some, so a run can say the game works "
                '({"at": "end", "hud": "score", "op": ">", "value": 0})',
            )
        return _result("expectations", True, f"{held} expectations held")

    def _ranges(self, ranges: List[List[int]], over: int) -> str:
        """Frames over the budget for people: "frames 30-95 and 120 (67 of them)"."""
        parts = [str(a) if a == b else f"{a}-{b}" for a, b in ranges]
        text = parts[0] if len(parts) == 1 else ", ".join(parts[:-1]) + " and " + parts[-1]
        listed = sum(b - a + 1 for a, b in ranges)
        more = f", {over - listed} more after" if over > listed else ""
        return f"frame{'s' if over > 1 else ''} {text} ({over} over{more})"

    def board_budget(self) -> Dict[str, Any]:
        names = ["smoke", "idle", "demo"] + sorted(n for n in self.played if n.startswith("scenario-"))
        labels = {"smoke": "the smoke scenario", "idle": "the idle run", "demo": "the title demo"}
        seen: List[Tuple[str, str, dict]] = []
        missing = []
        for name in names:
            if name == "idle" and not (self.project.scenarios_dir / "idle.json").is_file():
                continue
            p, why = self._get(name)
            if not p:
                missing.append(why)
                continue
            draw = p.report.get("draw", {})
            if not draw.get("counted"):
                return {
                    **_result(
                        "board_budget",
                        True,
                        "not estimated: the engine was built without its draw counters (the CMake option "
                        "LAMPWORK_STATS)",
                    ),
                    "skipped": True,
                }
            if draw.get("board_ms", {}).get("p95") is not None:
                label = self.plans[name].source if name.startswith("scenario-") else labels[name]
                seen.append((name, label, draw))
        guide = (
            "a rough guide fitted to five of Ridgeback's scenes, about 9 ms off on others, not a measurement: "
            "examples/esp32/bench measures a chip"
        )
        if not seen:
            return {**_result("board_budget", True, "not estimated: " + (missing or ["no runs"])[0]), "skipped": True}
        over = [(n, label, d) for n, label, d in seen if d["board_ms"]["p95"] > d["board"]["budget_ms"]]
        if over:
            parts = []
            for _, label, d in over:
                b = d["board"]
                dom = b.get("dominant", {})
                parts.append(
                    f"{label}: p95 {d['board_ms']['p95']:.1f} ms (max {d['board_ms']['max']:.1f} at frame "
                    f"{b['worst_frame']}) against {b['budget_ms']:g} ms, most from {dom.get('kind')} "
                    f"({dom.get('counters')}: {dom.get('ms', 0):.1f} ms a frame, {dom.get('share', 0) * 100:.0f}%), "
                    f"{self._ranges(b['over_ranges'], b['over'])}"
                )
            worst = max(over, key=lambda o: o[2]["board_ms"]["p95"])
            kind = worst[2]["board"].get("dominant", {}).get("kind", "")
            return {
                **_result(
                    "board_budget",
                    True,
                    "frames estimated over a board's budget: "
                    + "; ".join(parts)
                    + f". Draw {LIGHTER.get(kind, 'less')}"
                    f" ({guide})",
                    self._evidence(worst[0]),
                    self._repro(worst[0]),
                ),
                "warning": True,
            }
        shown = ", ".join(f"{label} {d['board_ms']['p95']:.1f} ms" for _, label, d in seen)
        budget = seen[0][2]["board"]["budget_ms"]
        return _result("board_budget", True, f"p95 estimates under a board's {budget:g} ms: {shown} ({guide})")

    def sanitize(self) -> Dict[str, Any]:
        b = self.builds.get("sanitize")
        if b is not None and not b["ok"]:
            return _result("sanitize", False, "the sanitizer build failed: see " + b["log"], [b["log"]])
        p = self.played.get("sanitize")
        if not isinstance(p, run.Played):
            return _result("sanitize", False, p or "the sanitize run wasn't made")
        if p.sanitizer or p.crash:
            lines = p.sanitizer[:4] or (p.crash or {}).get("stderr", [])[-4:]
            return _result(
                "sanitize",
                False,
                "the sanitizers stopped the smoke scenario: " + " | ".join(lines) + " (the stack in runner.log shows "
                "where: an array overrun, a use after free, an uninitialised or overflowing value)",
                [rel(p.dir / "runner.log", self.root)],
                command_line(p.command),
            )
        return _result(
            "sanitize", True, "the smoke scenario ran clean under ASan and UBSan", self._evidence("sanitize")
        )

    def dt_robust(self) -> Dict[str, Any]:
        bad = []
        for name, what in (("dt15", "a dt of 1/15 s"), ("jitter", "uneven frame times")):
            p, why = self._get(name)
            if not p:
                bad.append(f"with {what}: {why}")
                continue
            for w in p.report["warnings"]:
                if w["kind"] in ("hud_nan", "hud_range"):
                    bad.append(f"with {what}: {w['detail']} at frame {w['frame']}")
                    break
            blank = [b for b in (_blank(c) for c in p.report["captures"] if c["frame"] >= scenario.FPS) if b]
            if blank:
                bad.append(f"with {what}: {blank[0]}")
        if bad:
            return _result(
                "dt_robust",
                False,
                "; ".join(bad) + ": clamp dt in step() (say to 0.1 s), skip a step of no time, and guard divisions",
                self._evidence("dt15", "jitter"),
                self._repro("jitter"),
            )
        return _result(
            "dt_robust", True, "dt 1/15 s and uneven dt (0 to 0.25 s) ran clean", self._evidence("dt15", "jitter")
        )

    def stack_24k(self) -> Dict[str, Any]:
        p, why = self._get("stack")
        if not p:
            return _result("stack_24k", False, why)
        st = p.report.get("stack", {})
        if not st.get("measured"):
            return {**_result("stack_24k", True, "not measured on this platform"), "skipped": True}
        worst = max(("step", "render"), key=lambda c: st[c]["peak"])
        peak = st[worst]["peak"]
        detail = (
            f"step() took {st['step']['peak']} bytes of stack, render() {st['render']['peak']} (desktop figures, "
            f"higher than a board's)"
        )
        if peak > STACK_LIMIT:
            return _result(
                "stack_24k",
                False,
                detail + f": {worst}() is over the board's 24 KB at frame {st[worst]['frame']}: move big local arrays "
                "into the class (or static storage) and avoid deep recursion",
                self._evidence("stack"),
                self._repro("stack"),
            )
        return _result("stack_24k", True, detail, self._evidence("stack"))

    def frame_320x240(self) -> Dict[str, Any]:
        b = self.builds.get("w320")
        if b is not None and not b["ok"]:
            first = "; ".join(f"{d.get('file')}:{d.get('line')}: {d['message']}" for d in b["diagnostics"][:2])
            return _result(
                "frame_320x240",
                False,
                f"the build for a 320 x 240 frame failed: {first or 'see ' + b['log']}: use lampwork::W and H, not 240",
                [b["log"]],
            )
        p, why = self._get("w320")
        if not p:
            return _result("frame_320x240", False, why + ": use lampwork::W and H for the frame's size, not 240")
        blank = [b for b in (_blank(c) for c in p.report["captures"] if c["frame"] >= scenario.FPS) if b]
        warns = [w for w in p.report["warnings"] if w["kind"] != "id_mismatch"]
        if blank or warns:
            what = blank[:1] + [w["detail"] for w in warns[:1]]
            return _result(
                "frame_320x240",
                False,
                "at 320 x 240: " + "; ".join(what) + ": use lampwork::W and H for the frame's size, not 240",
                self._evidence("w320"),
                self._repro("w320"),
            )
        return _result("frame_320x240", True, "built and ran with a 320 x 240 frame", self._evidence("w320"))

    # ---- all of them ---------------------------------------------------------------------------------------------

    def run(self) -> Dict[str, Any]:
        started = time.monotonic()
        self.builds["desktop"] = build.build(self.project, "desktop")
        results: List[Dict[str, Any]] = []
        if not self.builds["desktop"]["ok"]:
            for n in self.names:
                if n == "build_strict":
                    results.append(self.build_strict())
                else:
                    results.append(_result(n, False, "not run: the build failed (see build_strict)"))
        else:
            self.smoke, self.smoke_error = self._scenario("smoke")
            if self.smoke is None:
                self.smoke_error += ": every game needs scenarios/smoke.json, a short run that uses its controls"
            wanted = sorted({r for n in self.names for r in NEEDS[n]})
            self.play_all(wanted)
            checks: Dict[str, Callable[[], Dict[str, Any]]] = {n: getattr(self, n) for n in self.names}
            for n in self.names:
                results.append(checks[n]())
        passed = sum(1 for r in results if r["ok"])
        return {
            "ok": passed == len(results),
            "full": self.full,
            "passed": passed,
            "failed": len(results) - passed,
            "warnings": sum(1 for r in results if r.get("warning")),
            "seconds": round(time.monotonic() - started, 2),
            "checks": results,
        }


def check(project: Project, full: bool = False, only: Optional[List[str]] = None) -> Dict[str, Any]:
    """lampwork check."""
    return Checker(project, full, only).run()


def format_result(r: Dict[str, Any]) -> str:
    """The checks' results for people."""
    width = max((len(c["name"]) for c in r["checks"]), default=10)
    lines = []
    for c in r["checks"]:
        mark = "FAIL" if not c["ok"] else "warn" if c.get("warning") else "ok  "
        lines.append(f"{mark} {c['name']:<{width}}  {c['detail']}")
        if (not c["ok"] or c.get("warning")) and c.get("repro"):
            lines.append(f"     {'':<{width}}  again: {c['repro']}")
    verdict = "all passed" if r["ok"] else f"{r['failed']} failed"
    warned = r.get("warnings", 0)
    if warned:
        verdict += f", {warned} warning{'s' if warned > 1 else ''}"
    lines.append(f"check: {r['passed']} of {len(r['checks'])} passed, {verdict} ({r['seconds']:.1f} s)")
    return "\n".join(lines)
