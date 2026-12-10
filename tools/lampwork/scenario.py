# SPDX-License-Identifier: Apache-2.0
"""Scenarios: what a run plays, as JSON (scenarios/*.json) or a compact --input string, turned into the runner's script.

A scenario::

    {"description": "Drive ahead and pick up the first lantern",
     "seed": 1, "mode": "play", "level": 1, "seconds": 20, "after_demo": 0,
     "inputs": [{"from": "0s", "to": "4s", "hold": {"y": 1}},
                {"at": "5s", "tap": [120, 200]},
                {"at": "6s", "action": true},
                {"from": "8s", "to": "9s", "hold": {"x": -0.6, "absolute": true}},
                {"at": "10s", "button": 0}, {"at": "11s", "choice": 1}],
     "capture": {"every": "2s"},
     "expect": [{"at": "end", "hud": "score", "op": ">", "value": 0},
                {"event": "EV_PICKUP", "op": ">=", "count": 1}]}

Times are a frame number (75; 30 frames a second, counted from 0) or seconds as a string ("2.5s"); "end" where it
says so. A string time without the "s" is a frame number too, so a hold's "from" and "to" given as strings can't mix
the two: "0s" to "4" is refused (write "4s"), and "0s" to the number 4 ends at frame 4. Settings (all optional):

- seed (default 1), mode: play | demo (the title demo: reset(seed, true)) | bot (set_bot(true), then a played run),
  level: Input::level, 0 easy, 1 normal, 2 hard (default 1), seconds or frames (default 10 s, at most 30 minutes;
  lampwork run --seconds cuts a run short, dropping the inputs, captures and expectations after its end and listing them
  in the result), after_demo (that long of the title demo first, on the same object, as a board plays it), stop: over
  (default: the run ends when over() turns true) | never, view: panel (default: doubled, with the HUD, as a board shows
  it) | frame | both, dim 0..32 (the panel's odd rows dimmed as on a board), device: {pad, camera, show_speed, module:
  true/false, day: days since 1970}, load: a save file to resume() from (relative to the scenario), dt: seconds a step
  or "jitter", measure_stack: true.
- capture: {"every": "2s"}, a list of times, or {"at": [...], "every": ...}; default: 0, a quarter, a half, three
  quarters and the end. Each expect's time is captured too. At most 120 captures a run ("end" counts as one).
  lampwork run --capture says the same for one run: "every=0.5s", "0,1.8s,4.3s,end" or "every=1s,end".
- inputs: held input {"from", "to" (default "end"), "hold": {x, y (-1..1), turn (radians a step), absolute, left,
  right, module_left, module_right (true/false), look: [lx, ly], weave (in place of x: steering from side to side,
  x = sin(weave * t), t the frame's time in seconds; -10..10, and the bench's scenes weave at 1.2)}} stays held up to,
  not including, "to"; one-frame input {"at", and any of "tap": [x, y] (frame pixels, through the HUD as a board takes
  a tap), "action": true, "shake": true, "button": 0..3, "choice": 0..5 or "close", "debug": [op, arg], "scanned":
  "#RRGGBB" or null, "save": true, "roundtrip": true}.
- expect: what the run must show; see Expectations below.

The compact --input string: items split by ";", each "<what>@<when>". Held: "y=1@0s-4s", "x=-0.6 absolute=1@8s-9s",
"y=1@2s" (from 2 s to the end), "y=1" (the whole run), "y=1 weave=1.2" (ahead, steering from side to side). One
frame: "tap=120,200@5s", "action@6s", "shake@1s", "button=0@3s", "choice=1@4s", "choice=close@4s", "debug=1,50@0",
"scanned=#FF8000@2s", "save@3s", "roundtrip@3s". A range's two ends are both seconds or both frames: "0s-4s" or
"0-120", never "0s-4".
"""

from __future__ import annotations

import json
import math
import re
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

from .util import UsageError

FPS = 30
MAX_FRAMES = 54000  # 30 minutes
MAX_CAPTURES = 120
END = -1  # "end": the last frame run
DEFAULT_SECONDS = 10
FRAME_W = FRAME_H = 240

SETTINGS = (
    "description",
    "name",
    "seed",
    "mode",
    "level",
    "seconds",
    "frames",
    "after_demo",
    "stop",
    "view",
    "dim",
    "device",
    "capture",
    "inputs",
    "expect",
    "load",
    "dt",
    "measure_stack",
)
HOLD_AXES = {"x": (-1.0, 1.0), "y": (-1.0, 1.0), "turn": (-10.0, 10.0), "weave": (-10.0, 10.0)}
HOLD_FLAGS = ("absolute", "left", "right", "module_left", "module_right")
CUES = ("tap", "action", "shake", "button", "choice", "debug", "scanned", "save", "roundtrip")
DEVICE = ("pad", "camera", "show_speed", "module", "day")
TIME_HELP = 'a time is a frame number (75) or seconds as a string ("2.5s")'


@dataclass
class Plan:
    """A scenario ready to run: the runner's script and what to check afterwards."""

    name: str
    frames: int
    seed: int
    mode: str
    script: List[str]
    expect: List[dict] = field(default_factory=list)
    captures: List[int] = field(default_factory=list)  # as asked (END: the end)
    description: str = ""
    source: Optional[str] = None
    inputs: int = 0
    dropped: List[str] = field(default_factory=list)  # what a shortened run left out (after its end)

    def text(self) -> str:
        return "\n".join(self.script) + "\n"


def frames_of(seconds: float) -> int:
    """Seconds as a frame number, rounded to the nearest (halves up), as the runner rounds."""
    return int(math.floor(seconds * FPS + 0.5))


def parse_time(value: Any, where: str, allow_end: bool = False) -> int:
    """A time as a frame number (END for "end", where allowed)."""
    if isinstance(value, bool):
        raise UsageError(f"{where}: {TIME_HELP}, not {json.dumps(value)}")
    if isinstance(value, int):
        frame = value
    elif isinstance(value, str):
        v = value.strip()
        if v == "end":
            if not allow_end:
                raise UsageError(f'{where}: "end" isn\'t allowed here; {TIME_HELP}')
            return END
        try:
            if v.endswith("s"):
                sec = float(v[:-1])
                if not math.isfinite(sec) or sec < 0:
                    raise ValueError
                frame = frames_of(sec)
            else:
                frame = int(v)
        except ValueError:
            raise UsageError(f"{where}: {json.dumps(value)} isn't a time; {TIME_HELP}") from None
    else:
        raise UsageError(f"{where}: {TIME_HELP}, not {json.dumps(value)}")
    if frame < 0 or frame > MAX_FRAMES:
        raise UsageError(f"{where}: {json.dumps(value)} is outside the 30 minutes a run may last")
    return frame


def _number(value: Any, lo: float, hi: float, where: str) -> float:
    if isinstance(value, bool) or not isinstance(value, (int, float)) or not math.isfinite(value):
        raise UsageError(f"{where}: expected a number from {lo:g} to {hi:g}, not {json.dumps(value)}")
    if value < lo or value > hi:
        raise UsageError(f"{where}: {value:g} is outside {lo:g}..{hi:g}")
    return float(value)


def _integer(value: Any, lo: int, hi: int, where: str) -> int:
    if isinstance(value, bool) or not isinstance(value, int):
        raise UsageError(f"{where}: expected a whole number from {lo} to {hi}, not {json.dumps(value)}")
    if value < lo or value > hi:
        raise UsageError(f"{where}: {value} is outside {lo}..{hi}")
    return value


def _flag(value: Any, where: str) -> bool:
    if value in (0, 1) and not isinstance(value, float):
        return bool(value)
    raise UsageError(f"{where}: expected true or false, not {json.dumps(value)}")


def _choice(value: Any, options: Tuple[str, ...], where: str) -> str:
    if value not in options:
        raise UsageError(f"{where}: expected one of {', '.join(options)}, not {json.dumps(value)}")
    return value


def _num(v: float) -> str:
    """A number for the script: short, exact enough."""
    return f"{v:.6g}"


def _colour(value: Any, where: str) -> int:
    """A colour for scanned(): "#RRGGBB" or 0xRRGGBB as a number; null or -1 for none."""
    if value is None or value == -1:
        return -1
    if isinstance(value, str) and re.fullmatch(r"#[0-9A-Fa-f]{6}", value):
        return int(value[1:], 16)
    if isinstance(value, int) and not isinstance(value, bool) and 0 <= value <= 0xFFFFFF:
        return value
    raise UsageError(f'{where}: a colour is "#RRGGBB", or null for none; not {json.dumps(value)}')


def _seconds_string(value: Any) -> Optional[bool]:
    """For a time written as a string: whether it is in seconds ("4s") or a frame number ("4"); None for others."""
    if isinstance(value, str) and value.strip() and value.strip() != "end":
        return value.strip().endswith("s")
    return None


def _same_units(start: Any, stop: Any, where: str) -> None:
    """A hold's from and to, both written as strings, in the same units: "0s" to "4" is frame 4, not 4 s."""
    a, b = _seconds_string(start), _seconds_string(stop)
    if a is not None and b is not None and a != b:
        frames = stop if a else start
        raise UsageError(
            f"{where}: {json.dumps(start)} to {json.dumps(stop)} mixes seconds and frames ({json.dumps(frames)} is a "
            f"frame number): write {json.dumps(str(frames).strip() + 's')} for seconds, or give both as frames"
        )


def _hold_line(hold: Any, start: int, stop: int, where: str) -> str:
    if not isinstance(hold, dict) or not hold:
        raise UsageError(f'{where}: hold takes an object of held fields, e.g. {{"y": 1}}')
    words = []
    for name, value in hold.items():
        w = f"{where}.{name}"
        if name in HOLD_AXES:
            lo, hi = HOLD_AXES[name]
            words.append(f"{name}={_num(_number(value, lo, hi, w))}")
        elif name in HOLD_FLAGS:
            words.append(f"{name}={int(_flag(value, w))}")
        elif name == "look":
            if not isinstance(value, list) or len(value) != 2:
                raise UsageError(f"{w}: look takes [lx, ly], each -1..1")
            lx, ly = (_number(v, -1, 1, w) for v in value)
            words.append(f"look={_num(lx)},{_num(ly)}")
        else:
            raise UsageError(
                f'{where}: "{name}" isn\'t a held field (x, y, turn, weave, {", ".join(HOLD_FLAGS)}, look); one-frame '
                f'input ({", ".join(CUES)}) goes in an entry of its own with "at"'
            )
    if "x" in hold and "weave" in hold:
        raise UsageError(f"{where}: x and weave both set x: give one")
    to = "end" if stop == END else str(stop)
    return f"hold {start} {to} " + " ".join(words)


def _cue_lines(entry: dict, frame: int, where: str, size: Tuple[int, int]) -> List[str]:
    lines = []
    for name in CUES:
        if name not in entry:
            continue
        value, w = entry[name], f"{where}.{name}"
        if name in ("action", "shake", "save", "roundtrip"):
            if _flag(value, w):
                lines.append(f"{name} {frame}")
        elif name == "tap":
            if not isinstance(value, list) or len(value) != 2:
                raise UsageError(f"{w}: tap takes [x, y] in the frame's pixels")
            x = _integer(value[0], 0, size[0] - 1, w + "[0]")
            y = _integer(value[1], 0, size[1] - 1, w + "[1]")
            lines.append(f"tap {frame} {x} {y}")
        elif name == "button":
            lines.append(f"button {frame} {_integer(value, 0, 3, w)}")
        elif name == "choice":
            c = -2 if value == "close" else _integer(value, -2, 5, w)
            if c == -1:
                raise UsageError(f'{w}: a choice is a row 0..5, or "close"')
            lines.append(f"choice {frame} {c}")
        elif name == "debug":
            if not isinstance(value, list) or len(value) != 2:
                raise UsageError(f"{w}: debug takes [op, arg]")
            op = _integer(value[0], -(2**31) + 1, 2**31 - 1, w + "[0]")
            arg = _integer(value[1], -(2**31) + 1, 2**31 - 1, w + "[1]")
            lines.append(f"debug {frame} {op} {arg}")
        elif name == "scanned":
            lines.append(f"scanned {frame} {_colour(value, w)}")
    return lines


def _input_lines(
    entries: Any, frames: int, where: str, size: Tuple[int, int], dropped: Optional[List[str]] = None
) -> List[str]:
    """The script's lines for input entries. dropped: entries starting after the run's end are listed there (a run
    cut short) instead of refused."""
    if not isinstance(entries, list):
        raise UsageError(f"{where}: inputs must be a list of entries")
    lines: List[str] = []
    for i, entry in enumerate(entries):
        w = f"{where}[{i}]"
        if not isinstance(entry, dict):
            raise UsageError(f'{w}: an input entry is an object, e.g. {{"at": "5s", "action": true}}')
        unknown = [k for k in entry if k not in ("from", "to", "at", "hold", "note", *CUES)]
        if unknown:
            raise UsageError(f'{w}: unknown key "{unknown[0]}" (known: from, to, at, hold, note, {", ".join(CUES)})')
        cues = [k for k in CUES if k in entry]
        if "hold" in entry:
            if cues:
                raise UsageError(f"{w}: hold and {cues[0]} in one entry: one-frame input goes in an entry of its own")
            if "at" in entry and "from" in entry:
                raise UsageError(f'{w}: a hold takes "from" (and "to"), not "at" too')
            _same_units(entry.get("from", entry.get("at", 0)), entry.get("to", "end"), w)
            start = parse_time(entry.get("from", entry.get("at", 0)), w + ".from")
            stop = parse_time(entry.get("to", "end"), w + ".to", allow_end=True)
            if stop != END and stop <= start:
                raise UsageError(f'{w}: "to" (frame {stop}) must come after "from" (frame {start})')
            if start >= frames and dropped is not None:
                dropped.append(f"{w}: the hold from {_at(start)}")
                continue
            if start >= frames:
                raise UsageError(f"{w}: the hold starts at frame {start}, after the run's {frames} frames")
            lines.append(_hold_line(entry["hold"], start, min(stop, frames) if stop != END else END, w + ".hold"))
        elif cues:
            if "at" not in entry:
                raise UsageError(f'{w}: {cues[0]} happens on one frame: give it "at"')
            if "from" in entry or "to" in entry:
                raise UsageError(f'{w}: {cues[0]} happens on one frame: "at", not "from" and "to"')
            frame = parse_time(entry["at"], w + ".at")
            if frame >= frames and dropped is not None:
                dropped.append(f"{w}: {', '.join(cues)} at {_at(frame)}")
                continue
            if frame >= frames:
                raise UsageError(f"{w}: frame {frame} is after the run's {frames} frames (the last is {frames - 1})")
            lines.extend(_cue_lines(entry, frame, w, size))
        else:
            raise UsageError(f'{w}: nothing to do: give "hold" (with "from"/"to") or one of {", ".join(CUES)}')
    return lines


def default_captures(frames: int) -> List[int]:
    """The runner's captures when none are asked for: 0, a quarter, a half, three quarters and the end."""
    return [0, frames // 4, frames // 2, frames * 3 // 4, END]


def _at(frame: int) -> str:
    """A frame for people: "20s (frame 600)"."""
    return f"{frame / FPS:g}s (frame {frame})"


def _captures(value: Any, frames: int, where: str, dropped: Optional[List[str]] = None) -> Tuple[List[int], int]:
    """The capture setting: (times, every). dropped: times after the run's end are listed there instead of refused."""
    if value is None:
        return [], 0
    times, every = value, None
    if isinstance(value, dict):
        unknown = [k for k in value if k not in ("at", "every")]
        if unknown:
            raise UsageError(f'{where}: unknown key "{unknown[0]}" (capture takes "at" and "every")')
        times, every = value.get("at", []), value.get("every")
    if not isinstance(times, list):
        raise UsageError(f'{where}: capture is a list of times, {{"every": "2s"}} or {{"at": [...], "every": ...}}')
    out = [parse_time(t, f"{where}[{i}]", allow_end=True) for i, t in enumerate(times)]
    late = [t for t in out if t != END and t >= frames]
    if late and dropped is not None:
        dropped += [f"{where}: the capture at {_at(t)}" for t in late]
        out = [t for t in out if t not in late]
    elif late:
        raise UsageError(f'{where}: frame {late[0]} is after the run\'s {frames} frames ("end" is its last)')
    step = 0
    if every is not None:
        step = parse_time(every, where + ".every")
        if step < 1:
            raise UsageError(f"{where}.every: at least one frame")
    return out, step


def capture_count(times: List[int], every: int, frames: int) -> int:
    """How many captures the runner makes of these (as its capture_frames() counts them): each frame once, whether
    listed or every so often, and "end" once more when asked for."""
    listed = {t for t in times if t != END}
    if every:
        listed |= set(range(0, frames, every))
    return len(listed) + (1 if END in times else 0)


def _safe_path(path: Path, where: str) -> str:
    """A path as a script line can hold it: the rest of the line, so no line breaks, and no '#' starting a word."""
    text = str(path)
    if "\n" in text or "\r" in text or re.search(r"\s#", text) or text != text.strip():
        raise UsageError(
            f"{where}: the path {text!r} can't be given to the runner (a line break, a space before a "
            "'#', or a space at an end): move the file"
        )
    return text


def plan(
    data: Any,
    where: str,
    name: str,
    base: Optional[Path] = None,
    seconds: Optional[float] = None,
    seed: Optional[int] = None,
    view: Optional[str] = None,
    extra_inputs: Optional[list] = None,
    size: Tuple[int, int] = (FRAME_W, FRAME_H),
    capture: Any = None,
    extra_where: str = "--input",
) -> Plan:
    """Checks a scenario (a dict from JSON) and makes its script. where names it in messages; base is the folder its
    relative paths start from; seconds, seed, view and capture override its own (a shorter run drops what comes after
    its end and, when it is shorter than the scenario, the expectations about the whole run: listed in the plan's
    dropped); extra_inputs (named extra_where in messages) are added to its inputs."""
    from . import expect as expectations

    if not isinstance(data, dict):
        raise UsageError(f"{where}: a scenario is a JSON object")
    unknown = [k for k in data if k not in SETTINGS]
    if unknown:
        raise UsageError(f'{where}: unknown key "{unknown[0]}" (known: {", ".join(SETTINGS)})')

    own: Optional[int] = None  # the scenario's own length
    if "frames" in data and "seconds" in data:
        if seconds is None:
            raise UsageError(f'{where}: give "seconds" or "frames", not both')
    elif "frames" in data:
        own = _integer(data["frames"], 1, MAX_FRAMES, where + ".frames")
    elif "seconds" in data:
        own = frames_of(_number(data["seconds"], 1 / FPS, MAX_FRAMES / FPS, where + ".seconds"))
    else:
        own = DEFAULT_SECONDS * FPS
    frames = frames_of(seconds) if seconds is not None else own
    if frames < 1 or frames > MAX_FRAMES:
        raise UsageError(f"{where}: a run lasts 1 frame to 30 minutes, not {frames} frames")

    run_seed = seed if seed is not None else data.get("seed", 1)
    run_seed = _integer(run_seed, 0, 2**32 - 1, where + ".seed")
    mode = _choice(data.get("mode", "play"), ("play", "demo", "bot"), where + ".mode")
    level = _integer(data.get("level", 1), 0, 2, where + ".level")
    after_demo = parse_time(data.get("after_demo", 0), where + ".after_demo")
    stop = _choice(data.get("stop", "over"), ("over", "never"), where + ".stop")
    shown = _choice(view or data.get("view", "panel"), ("panel", "frame", "both"), where + ".view")
    description = data.get("description", "")
    if not isinstance(description, str):
        raise UsageError(f"{where}.description: text")

    dropped: Optional[List[str]] = [] if seconds is not None else None
    header = re.sub(r"[\r\n]+", " ", f"# {name}: written by lampwork run from {where}")
    lines = [
        header,
        f"seed {run_seed}",
        f"mode {mode}",
        f"level {level}",
        f"frames {frames}",
        f"stop {stop}",
        f"view {shown}",
    ]
    if after_demo:
        lines.append(f"after_demo {after_demo}")
    if "dim" in data:
        lines.append(f"dim {_integer(data['dim'], 0, 32, where + '.dim')}")
    if "dt" in data:
        dt = data["dt"]
        lines.append("dt jitter" if dt == "jitter" else f"dt {_num(_number(dt, 0.0001, 1, where + '.dt'))}")
    if "measure_stack" in data and _flag(data["measure_stack"], where + ".measure_stack"):
        lines.append("stack measure")
    device = data.get("device")
    if device is not None:
        if not isinstance(device, dict):
            raise UsageError(f"{where}.device: an object of {', '.join(DEVICE)}")
        words = []
        for k, v in device.items():
            if k == "day":
                words.append(f"day={_integer(v, 0, 1000000, where + '.device.day')}")
            elif k in DEVICE:
                words.append(f"{k}={int(_flag(v, where + '.device.' + k))}")
            else:
                raise UsageError(f'{where}.device: unknown key "{k}" (known: {", ".join(DEVICE)})')
        if words:
            lines.append("input " + " ".join(words))
    if "load" in data:
        load = data["load"]
        if not isinstance(load, str) or not load:
            raise UsageError(f"{where}.load: the path of a save file")
        path = Path(load)
        if not path.is_absolute() and base is not None:
            path = base / path
        if not path.is_file():
            raise UsageError(f"{where}.load: no save file at {path}")
        if mode == "demo":
            raise UsageError(f"{where}.load: a save starts a played run: mode play or bot, not demo")
        lines.append(f"load {_safe_path(path.resolve(), where + '.load')}")

    entries = list(data.get("inputs", []) or [])
    if not isinstance(data.get("inputs", []), list):
        raise UsageError(f"{where}.inputs: a list of entries")
    n_scenario = len(entries)
    inputs = _input_lines(entries, frames, where + ".inputs", size, dropped)
    if extra_inputs:
        inputs += _input_lines(extra_inputs, frames, extra_where, size)
    lines.extend(inputs)

    cut = ""  # (a run shorter than the scenario: what it says of the whole run isn't judged)
    if seconds is not None and own is not None and frames < own:
        cut = f"the scenario runs {_num(own / FPS)} s"
    expect = expectations.parse(data.get("expect", []), where + ".expect", frames, dropped, cut)
    capture_where = where + ".capture"
    if capture is not None:
        capture_where = "--capture" if extra_where == "--input" else "capture"
    asked_capture = capture if capture is not None else data.get("capture")
    times, every = _captures(asked_capture, frames, capture_where, dropped)
    asked = sorted({e["frame"] for e in expect if e.get("frame") not in (None, END)})
    if asked_capture is None and asked:
        times = default_captures(frames)  # (any capture line drops the runner's defaults: keep them)
    times = times + [t for t in asked if t not in times]
    count = capture_count(times, every, frames)
    if count > MAX_CAPTURES:
        frames_part = count - (1 if END in times else 0)
        end_part = ' and "end"' if END in times else ""
        raise UsageError(
            f"{capture_where}: {count} captures ({frames_part} frames{end_part}); at most {MAX_CAPTURES} a run"
        )
    if times:
        lines.append("capture " + " ".join("end" if t == END else str(t) for t in times))
    if every:
        lines.append(f"capture every {every}")
    tallies = sorted({e["by"] for e in expect if e["kind"] == "event" and e.get("by") is not None})
    if tallies:
        lines.append("tally " + " ".join(str(t) for t in tallies))
    return Plan(
        name=name,
        frames=frames,
        seed=run_seed,
        mode=mode,
        script=lines,
        expect=expect,
        captures=times or default_captures(frames),
        description=description,
        source=where,
        inputs=n_scenario + len(extra_inputs or []),
        dropped=dropped or [],
    )


def load_file(path: Path) -> Dict[str, Any]:
    """A scenario file's JSON."""
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except OSError as e:
        raise UsageError(f"can't read {path}: {e.strerror}") from None
    except json.JSONDecodeError as e:
        raise UsageError(f"{path} isn't valid JSON: line {e.lineno}, column {e.colno}: {e.msg}") from None
    if not isinstance(data, dict):
        raise UsageError(f"{path}: a scenario is a JSON object")
    return data


def find(spec: str, root: Path) -> Path:
    """A scenario named on the command line: a path, or a name in the project's scenarios/ ("smoke")."""
    candidates = [Path(spec), root / spec, root / "scenarios" / spec, root / "scenarios" / (spec + ".json")]
    for c in candidates:
        if c.is_file():
            return c.resolve()
    known = sorted(p.stem for p in (root / "scenarios").glob("*.json"))
    raise UsageError(f'no scenario "{spec}" (in {root / "scenarios"}: {", ".join(known) or "none"})')


# ---- the compact --input string -------------------------------------------------------------------------------------

_CUE_TAKES = {"tap": "x,y", "button": "0..3", "choice": "0..5 or close", "debug": "op,arg", "scanned": "#RRGGBB or -1"}


def _value(text: str, where: str) -> Any:
    """A --input value: a number, or the text as it is."""
    try:
        return int(text, 0) if re.fullmatch(r"[+-]?(0x[0-9a-fA-F]+|\d+)", text) else float(text)
    except ValueError:
        raise UsageError(f"{where}: {text!r} isn't a number") from None


def parse_capture(text: str, name: str = "--capture") -> Dict[str, Any]:
    """A run's --capture: "every=0.5s", "0,1.8s,4.3s,end" or both ("every=1s,end"), as a scenario's capture."""
    at: List[str] = []
    every: Optional[str] = None
    for word in (w for w in re.split(r"[,;\s]+", text or "") if w):
        if word.startswith("every="):
            if every is not None:
                raise UsageError(f"{name}: every= given twice")
            every = word[len("every=") :]
            parse_time(every, f"{name} every")
        else:
            parse_time(word, name, allow_end=True)
            at.append(word)
    if not at and every is None:
        raise UsageError(f'{name}: give times ("0,1.8s,end") or every=<time> ("every=0.5s")')
    out: Dict[str, Any] = {"at": at} if at else {}
    if every is not None:
        out["every"] = every
    return out


def parse_input(text: str, name: str = "--input") -> List[dict]:
    """The compact --input string as scenario input entries (name: what to call it in messages)."""
    entries: List[dict] = []
    items = [s.strip() for s in re.split(r"[;\n]", text or "")]
    for n, item in enumerate(items, 1):
        if not item:
            continue
        where = f"{name} item {n} ({item!r})"
        what, at, when = item.rpartition("@") if "@" in item else (item, "", "")
        what, when = what.strip(), when.strip()
        terms = what.split()
        if not terms:
            raise UsageError(f"{where}: nothing before the @")
        holds: Dict[str, Any] = {}
        cues: Dict[str, Any] = {}
        for term in terms:
            key, eq, raw = term.partition("=")
            if key in HOLD_AXES:
                if not eq:
                    raise UsageError(f"{where}: {key} takes a value, e.g. {key}=1")
                holds[key] = _value(raw, where)
            elif key in HOLD_FLAGS:
                holds[key] = bool(_value(raw, where)) if eq else True
            elif key == "look":
                parts = raw.split(",")
                if len(parts) != 2:
                    raise UsageError(f"{where}: look takes lx,ly, e.g. look=0.5,-0.2")
                holds[key] = [_value(p, where) for p in parts]
            elif key in ("action", "shake", "save", "roundtrip"):
                if eq:
                    raise UsageError(f"{where}: {key} takes no value: {key}@6s")
                cues[key] = True
            elif key in _CUE_TAKES:
                if not eq:
                    raise UsageError(f"{where}: {key} takes {_CUE_TAKES[key]}, e.g. {key}=1@2s")
                if key in ("tap", "debug"):
                    parts = raw.split(",")
                    if len(parts) != 2:
                        raise UsageError(f"{where}: {key} takes {_CUE_TAKES[key]}")
                    cues[key] = [_value(p, where) for p in parts]
                elif key == "choice" and raw == "close":
                    cues[key] = "close"
                elif key == "scanned":
                    cues[key] = raw if raw.startswith("#") else _value(raw, where)
                else:
                    try:
                        cues[key] = _value(raw, where)
                    except UsageError:
                        raise UsageError(f"{where}: {key} takes {_CUE_TAKES[key]}, not {raw!r}") from None
            else:
                raise UsageError(
                    f'{where}: "{key}" isn\'t an input: held x, y, turn, weave, {", ".join(HOLD_FLAGS)}, look; '
                    f"one-frame {', '.join(CUES)}"
                )
        if holds and cues:
            raise UsageError(f"{where}: held input and one-frame input in one item: split them with ';'")
        if cues:
            if not when:
                raise UsageError(f"{where}: one-frame input needs a time: e.g. {terms[0].split('=')[0]}@6s")
            if "-" in when:
                raise UsageError(f"{where}: one-frame input happens at one time, not over {when}")
            entries.append({"at": when, **cues})
        else:
            start, dash, stop = when.partition("-")
            entry: Dict[str, Any] = {"from": start.strip() or "0", "hold": holds}
            if dash and stop.strip():
                entry["to"] = stop.strip()
                _same_units(entry["from"], entry["to"], where)
            entries.append(entry)
    return entries
