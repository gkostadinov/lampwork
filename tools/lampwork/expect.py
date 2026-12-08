# SPDX-License-Identifier: Apache-2.0
"""Expectations: what a scenario's run must show, checked against the run's report.json.

    {"at": "end", "hud": "score", "op": ">", "value": 0}   a HUD field at a time ("end", the default, or a time)
    {"at": "3s", "menu": "open", "value": true}             the game's menu card (open, title, rows.0.row, ...)
    {"at": "2s", "inspect": "speed", "op": ">", "value": 3}  a value of the game's inspect() readout at a time
    {"event": "EV_PICKUP", "op": ">=", "count": 1}          how often an event happened ("pickup" works too)
    {"event": "pickup", "count": 10, "by": "55s"}           ... from the start up to a time
    {"over": false}                                         whether the game ended ({"over": true, "by": "30s"})
    {"report": "progress", "op": ">=", "value": 500}        any report.json field, by its dotted path

Fields are dotted paths ("buttons.0.label"); report.json names them all. ops: ==, !=, <, <=, >, >= and contains (text
in text, or an item in a list). The op is == by default, and >= for an event's count (so {"event": "pickup", "count":
3} means at least 3). A list compared with a number is compared by its length. "note" is shown with the result: say
why it matters. {"report": "draw.board_ms.p95", "op": "<", "value": 30} holds a game to its frames' board estimate
(lampwork check's board_budget explains it).

inspect is the game's own readout of what the HUD doesn't show (lampwork.h's Game::inspect): key=value pairs such as
"x=12.5 speed=4.1 mode=climb", each value a number when written as one, else its words. report.json keeps it with each
capture and at the end ("inspect", and the line as written in "inspect_text"), and the contact sheet prints it under
each picture. A key may have dots in it ("pos.x"): the whole key is looked for first. The runner gives inspect() 256
bytes: a longer readout is cut there ("inspect_cut": true), and the pairs after the cut are lost.
"""

from __future__ import annotations

import difflib
import json
import math
from typing import Any, Dict, List, Optional

from .scenario import END, FPS, parse_time
from .util import UsageError

OPS = ("==", "!=", "<", "<=", ">", ">=", "contains")
KINDS = ("hud", "menu", "inspect", "event", "over", "report")
EVENTS = (
    "EV_PICKUP",
    "EV_HIT",
    "EV_LEVEL",
    "EV_OVER",
    "EV_POWER",
    "EV_WARN",
    "EV_SAVE",
    "EV_SPLASH",
    "EV_CLUNK",
    "EV_THUD",
    "EV_DISCOVER",
    "EV_FANFARE",
    "EV_SHIMMER",
    "EV_THUNDER",
    "EV_RUMBLE",
    "EV_STAR",
    "EV_RADIO",
    "EV_WRECK",
    "EV_CRANK",
    "EV_AHEAD",
    "EV_BEHIND",
    "EV_CALL",
)


def when(frame: Optional[int]) -> str:
    """A frame for people: "end", or seconds and the frame."""
    if frame is None or frame == END:
        return "end"
    return f"{frame / FPS:g}s (frame {frame})"


def event_name(name: Any, where: str) -> str:
    """An event's EV_ name, from "EV_PICKUP" or "pickup"."""
    if not isinstance(name, str):
        raise UsageError(f"{where}: an event's name, e.g. EV_PICKUP")
    full = name.upper() if name.upper().startswith("EV_") else "EV_" + name.upper()
    if full not in EVENTS:
        raise UsageError(f'{where}: no event "{name}" (events: {", ".join(EVENTS)})')
    return full


def parse(
    entries: Any, where: str, frames: int, dropped: Optional[List[str]] = None, cut: str = ""
) -> List[Dict[str, Any]]:
    """A scenario's expect list, checked; each entry gets kind, path, frame, op, value, by, note and label. dropped:
    expectations about a time after the run's end are listed there (a run cut short) instead of refused. cut: the run
    is shorter than the scenario, and how long that runs ("the scenario runs 40 s"): the expectations about the whole
    run (at its end, counted over all of it, whether it ends, a report's field) are listed in dropped too, not
    judged."""
    if not isinstance(entries, list):
        raise UsageError(f"{where}: a list of expectations")
    out = []
    for i, e in enumerate(entries):
        w = f"{where}[{i}]"
        if not isinstance(e, dict):
            raise UsageError(f'{w}: an expectation is an object, e.g. {{"hud": "score", "op": ">", "value": 0}}')
        kinds = [k for k in KINDS if k in e]
        if len(kinds) != 1:
            raise UsageError(f"{w}: give one of {', '.join(KINDS)}")
        kind = kinds[0]
        known = {kind, "at", "op", "value", "count", "by", "note"}
        unknown = [k for k in e if k not in known]
        if unknown and unknown[0] in OPS:
            raise UsageError(f'{w}: an operator goes in "op": {{"op": "{unknown[0]}", "value": ...}}')
        if unknown:
            raise UsageError(f'{w}: unknown key "{unknown[0]}" (known here: {", ".join(sorted(known))})')
        op = e.get("op", ">=" if kind == "event" else "==")
        if op not in OPS:
            raise UsageError(f'{w}: op "{op}" isn\'t one of {" ".join(OPS)}')
        note = e.get("note", "")
        if not isinstance(note, str):
            raise UsageError(f"{w}.note: text")
        x: Dict[str, Any] = {"kind": kind, "op": op, "note": note, "frame": None, "by": None}
        if kind in ("hud", "menu", "inspect", "report"):
            if not isinstance(e[kind], str) or not e[kind]:
                raise UsageError(f'{w}.{kind}: a field\'s name, e.g. "{"speed" if kind == "inspect" else "score"}"')
            if "value" not in e:
                raise UsageError(f"{w}: give the value to compare with")
            x["path"], x["value"] = e[kind], e["value"]
            if op == "contains" and (isinstance(e["value"], bool) or not isinstance(e["value"], (str, int, float))):
                raise UsageError(f"{w}.value: contains looks for text in text, or an item (a number or text) in a list")
            if kind != "report":
                x["frame"] = parse_time(e.get("at", "end"), w + ".at", allow_end=True)
                if x["frame"] != END and x["frame"] >= frames:
                    if dropped is not None:
                        dropped.append(f"{w}: {e[kind]} at {when(x['frame'])}")
                        continue
                    raise UsageError(f"{w}.at: frame {x['frame']} is after the run's {frames} frames")
            elif "at" in e:
                raise UsageError(f'{w}: a report field has no "at" (it is the whole run\'s)')
        elif kind == "event":
            x["path"] = event_name(e["event"], w + ".event")
            x["value"] = e.get("count", 1)
            if isinstance(x["value"], bool) or not isinstance(x["value"], int) or x["value"] < 0:
                raise UsageError(f"{w}.count: a whole number")
            if op == "contains":
                raise UsageError(f"{w}: an event's count takes ==, !=, <, <=, > or >=")
        else:
            if not isinstance(e["over"], bool):
                raise UsageError(f"{w}.over: true or false")
            x["path"], x["value"] = "over", e["over"]
        if "by" in e:
            if kind not in ("event", "over"):
                raise UsageError(f'{w}: "by" is for events and over; use "at" for {kind} fields')
            x["by"] = parse_time(e["by"], w + ".by")
            if dropped is not None and x["by"] >= frames:
                dropped.append(f"{w}: {x['path']} by {when(x['by'])}")
                continue
        x["label"] = label(x)
        whole = x["kind"] == "report" or x["frame"] == END or (x["kind"] in ("event", "over") and x["by"] is None)
        if cut and whole and dropped is not None:
            dropped.append(f"{w}: {x['label']} (about the whole run, not judged: {cut})")
            continue
        out.append(x)
    return out


def label(x: Dict[str, Any]) -> str:
    """An expectation as a short line: hud.score at end > 0."""
    v = json.dumps(x["value"])
    if x["kind"] == "event":
        s = f"{x['path']} count {x['op']} {v}"
    elif x["kind"] == "over":
        s = f"over is {v}"
    elif x["kind"] == "report":
        s = f"report.{x['path']} {x['op']} {v}"
    else:
        s = f"{x['kind']}.{x['path']} at {when(x['frame'])} {x['op']} {v}"
    if x.get("by") is not None:
        s += f" by {when(x['by'])}"
    return s


class Missing(KeyError):
    """A dotted path that isn't there: the part that's missing, and what there is in its place."""

    def __init__(self, part: str, where: str, there: str) -> None:
        super().__init__(part)
        self.part, self.where, self.there = part, where, there

    def __str__(self) -> str:
        return f"no {self.part!r} in {self.where or 'it'} ({self.there})"


def _there(part: str, obj: Any) -> str:
    """What a path could have said instead: the nearest name, or the names there are."""
    if not isinstance(obj, dict) or not obj:
        return f"it is {json.dumps(obj)[:40]}"
    close = difflib.get_close_matches(part, list(obj), n=1)
    if close:
        return f"did you mean {close[0]!r}?"
    names = list(obj)
    return "there: " + ", ".join(names[:16]) + (", ..." if len(names) > 16 else "")


def dig(obj: Any, path: str) -> Any:
    """A dotted path into JSON ("buttons.0.label"); Missing (a KeyError) when it isn't there."""
    done: List[str] = []
    for part in path.split("."):
        if isinstance(obj, list) and part.isdigit():
            if int(part) >= len(obj):
                raise Missing(part, ".".join(done), f"it has {len(obj)} items")
            obj = obj[int(part)]
        elif isinstance(obj, dict) and part in obj:
            obj = obj[part]
        else:
            raise Missing(part, ".".join(done), _there(part, obj))
        done.append(part)
    return obj


def _is_number(v: Any) -> bool:
    return isinstance(v, (int, float)) and not isinstance(v, bool)


def mismatch(actual: Any, op: str, expected: Any) -> Optional[str]:
    """Why actual can't be compared with expected this way (None: it can)."""
    if op == "contains":
        if isinstance(actual, str) and not isinstance(expected, str):
            return f"contains on text takes text: give {json.dumps(str(expected))}"
        if not isinstance(actual, (str, list)):
            return f"it is {json.dumps(actual)[:40]}: contains is for text and lists (use == or a comparison)"
    return None


def compare(actual: Any, op: str, expected: Any) -> bool:
    """actual op expected, as an expectation means it (False when they can't be compared that way)."""
    if op == "contains":
        if isinstance(actual, str):
            return isinstance(expected, str) and expected in actual
        if isinstance(actual, list):
            try:
                return expected in actual
            except TypeError:
                return False
        return False
    if isinstance(actual, (list, dict)) and _is_number(expected):
        actual = len(actual)
    if op in ("==", "!="):
        same = actual == expected
        if _is_number(actual) and _is_number(expected):
            same = math.isclose(float(actual), float(expected), rel_tol=1e-6, abs_tol=1e-6)
        return same if op == "==" else not same
    if not (_is_number(actual) and _is_number(expected)):
        return False
    return {"<": actual < expected, "<=": actual <= expected, ">": actual > expected, ">=": actual >= expected}[op]


def _event_count(report: dict, name: str, by: Optional[int]) -> int:
    """How often an event happened in the run, or (by) from its start up to and including frame by: the runner's
    tally of that frame (a run that ended sooner tallies all it had)."""
    ev = report.get("events", {}).get(name)
    if ev is None:
        return 0
    if by is None:
        return int(ev.get("count", 0))
    tallied = ev.get("by", {}).get(str(by))
    if tallied is not None:
        return int(tallied)
    first = ev.get("first", [])
    if ev.get("count", 0) <= len(first) or any(f > by for f in first):  # (the frames listed hold the answer)
        return len([f for f in first if f <= by])
    raise LookupError(f"the run has no tally of frame {by}: build the game again (lampwork build), then run it")


def _sample(report: dict, frame: int) -> Optional[dict]:
    if frame == END:
        return report.get("end")
    for c in report.get("captures", []):
        if c.get("frame") == frame:
            return c
    return None


def evaluate(expects: List[Dict[str, Any]], report: dict) -> List[Dict[str, Any]]:
    """Each expectation against a run's report: {expect, ok, actual, detail} (and frame, where it was read)."""
    results = []
    for x in expects:
        r: Dict[str, Any] = {"expect": x["label"], "ok": False, "actual": None}
        if x["note"]:
            r["note"] = x["note"]
        kind = x["kind"]
        sample: Optional[dict] = None
        try:
            if kind in ("hud", "menu", "inspect"):
                sample = _sample(report, x["frame"])
                if sample is None:
                    ran = report.get("frames_run", 0)
                    over = report.get("over", {})
                    why = f" (over at {when(over.get('frame'))})" if over.get("over") else ""
                    raise LookupError(f"the run ended after {ran} frames{why}, before {when(x['frame'])}")
                r["frame"] = sample.get("frame")
                if kind == "menu" and "menu" not in sample:
                    raise LookupError("the game has no menu (Game::menu() returns nullptr)")
                if kind == "inspect" and "inspect" not in sample:
                    raise LookupError("the run's report has no inspect() readout: build the game again, then run it")
                if kind == "inspect" and not sample.get("inspect_text"):
                    raise LookupError("the game's inspect() wrote nothing then (lampwork.h: Game::inspect)")
                fields = sample.get(kind, {})
                if kind == "inspect" and x["path"] in fields:  # (a key with dots in it: "pos.x")
                    r["actual"] = fields[x["path"]]
                else:
                    r["actual"] = dig(fields, x["path"])
            elif kind == "report":
                r["actual"] = dig(report, x["path"])
            elif kind == "event":
                r["actual"] = _event_count(report, x["path"], x["by"])
            else:
                over = report.get("over", {})
                ended = bool(over.get("over"))
                if ended and x["by"] is not None and over.get("frame") is not None:
                    ended = over["frame"] <= x["by"]
                r["actual"] = ended
                r["frame"] = over.get("frame")
            op = "==" if kind == "over" else x["op"]
            r["ok"] = compare(r["actual"], op, x["value"])
            shown = json.dumps(r["actual"])
            why = mismatch(r["actual"], op, x["value"])
            if r["ok"]:
                r["detail"] = f"{x['label']}: it was {shown}"
            elif why:
                r["detail"] = f"{x['label']} can't be checked: {why}"
            else:
                r["detail"] = f"{x['label']} failed: it was {shown}"
        except Missing as e:
            e.where = f"{kind}.{e.where}" if e.where else kind
            r["detail"] = f"{x['label']}: {e}"
            if kind == "inspect" and sample and sample.get("inspect_cut"):
                r["detail"] += (
                    "; the readout filled inspect()'s 256 bytes and was cut there (inspect_cut): put the keys that "
                    "matter first, or shorten it"
                )
        except KeyError as e:
            r["detail"] = f"{x['label']}: no field {e.args[0]!r} in {kind} (see report.json for the names)"
        except LookupError as e:
            r["detail"] = f"{x['label']}: {e}"
        if x["note"] and not r["ok"]:
            r["detail"] += f" ({x['note']})"
        results.append(r)
    return results
