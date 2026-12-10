# SPDX-License-Identifier: Apache-2.0
"""Compiler, linker and CMake messages, read out of a build's output: {file, line, col, severity, message}, errors
first, at most 20, with a hint where a common mistake has an easy fix.

Understands GCC's and Clang's "file:line:col: error: ...", MSVC's "file(line,col): error C1234: ...", CMake's
"CMake Error at file:line (command):" blocks and the usual linker failures (undefined and duplicate symbols). Linker
notes about the machine rather than the game (a -L folder in LDFLAGS that doesn't exist) are counted apart, as
"environment", and left out of the diagnostics and the warnings count.
"""

from __future__ import annotations

import difflib
import re
from pathlib import Path
from typing import Any, Dict, List, Optional

LIMIT = 20
NOTES = 3  # notes kept under each error or warning

_GCC = re.compile(
    r"^(?P<file>(?:[A-Za-z]:)?[^:\n]+?):(?P<line>\d+):(?:(?P<col>\d+):)?\s+"
    r"(?P<sev>fatal error|error|warning|note|remark):\s+(?P<msg>.*)$"
)
_MSVC = re.compile(
    r"^\s*(?P<file>[^()\n]+?)\((?P<line>\d+)(?:,(?P<col>\d+))?\)\s*:\s+"
    r"(?P<sev>fatal error|error|warning|note)\s*(?P<code>[A-Z]+\d+)?\s*:\s+(?P<msg>.*)$"
)
_CMAKE = re.compile(
    r"^CMake (?P<sev>Error|Warning)(?: \(dev\))?(?: at (?P<file>.+?):(?P<line>\d+) \((?P<cmd>\w+)\))?:\s*(?P<msg>.*)$"
)
_LD_UNDEFINED_MAC = re.compile(r"^Undefined symbols for architecture \S+:$")
_LD_SYMBOL_MAC = re.compile(r'^\s+"(?P<sym>.+)", referenced from:$')
_LD_GNU = re.compile(r"^(?:.*?[/\\])?(?:ld|ld\.lld|ld\.gold|lld-link|link)(?:\.exe)?:\s*(?P<msg>.*)$")
_GNU_UNDEFINED = re.compile(r"undefined reference to [`'](?P<sym>.+)'")
_DUPLICATE = re.compile(r"(?:duplicate symbol|multiple definition of)\s+[`'\"]?(?P<sym>[^'`\"]+)")
# Linker notes about the machine's set-up (LDFLAGS, the SDK), not the game's code.
_ENVIRONMENT = re.compile(r"search path '[^']*' not found|directory not found for option '-L")

# A quoted name in a compiler's message: Clang quotes 'name'; GCC 'name', or ‘name’ in a UTF-8 locale.
_Q = "['‘’`]"
# An unknown name, in Clang's words, GCC's and MSVC's.
_UNKNOWN = (
    rf"use of undeclared identifier {_Q}(\w+){_Q}|no member named {_Q}(\w+){_Q} in namespace {_Q}lampwork{_Q}"
    rf"|{_Q}(\w+){_Q} was not declared in this scope|{_Q}(\w+){_Q} is not a member of {_Q}lampwork{_Q}"
    rf"|{_Q}(\w+){_Q}: undeclared identifier"
)
_UNKNOWN_NAME = re.compile(
    rf"{_UNKNOWN}|(?:unknown type name|no type named) {_Q}(\w+){_Q}"
    rf"|{_Q}(\w+){_Q} (?:does not name a type|has not been declared)"
)

# Common mistakes and what to do about them (matched against the message).
_HINTS = (
    (re.compile(_UNKNOWN), "look the name up: lampwork docs --query {0}"),
    (
        re.compile(r"no (?:matching|viable) (?:function|constructor)"),
        "check the declaration: lampwork docs --query {sym}",
    ),
    (
        re.compile(r"'(\S+\.h)' file not found|(\S+\.h): No such file"),
        "the engine's headers: lampwork docs (lists them)",
    ),
    (
        re.compile(
            r"conversion from '(?:const )?(?:uint32_t|unsigned int|int)'.{0,48}? to '(?:uint16_t|short unsigned int)'"
        ),
        "a 0xRRGGBB colour where an RGB565 one is wanted: wrap it in hex(...) (poly_world, glow_at, tint_world and "
        "Particles take RGB565; draw_box, Mesh colours and Light take 0xRRGGBB)",
    ),
    (
        re.compile(r"lampwork_new_game|lampwork_game_id|lampwork_game_title"),
        'a source must end with LAMPWORK_GAME(Class, "id", "Title"); (lampwork_game.h)',
    ),
    (re.compile(r"-Wunused"), "remove what is unused, or mark it [[maybe_unused]]"),
    (re.compile(r"-Wsign-compare"), "compare like with like: cast one side (int(n) < count)"),
    (re.compile(r"-Wmissing-field-initializers"), "give every field a value, or none (= {})"),
    (re.compile(r"-Wdouble-promotion|-Wimplicit-float-conversion"), "use float literals (1.5f) and float maths (sinf)"),
    (re.compile(r"duplicate symbol|multiple definition"), "a function defined in a header needs inline, or one .cpp"),
    (
        re.compile(r"Undefined symbols|undefined reference"),
        "a function declared but never defined, or a source missing from lampwork.json's sources",
    ),
)


def _hint(message: str) -> Optional[str]:
    for pattern, hint in _HINTS:
        m = pattern.search(message)
        if m:
            name = next((g for g in m.groups() if g), "") if m.groups() else ""
            sym = re.search(rf"{_Q}(\w+){_Q}", message)
            return hint.format(name, sym=sym.group(1) if sym else "<name>")
    return None


def _severity(word: str) -> str:
    w = word.lower()
    if "error" in w:
        return "error"
    if w in ("warning", "remark"):
        return "warning"
    return "note"


def _path(raw: str, build_dir: Optional[Path], project: Optional[Path]) -> str:
    """A message's file: relative to the project when inside it, else absolute."""
    p = Path(raw.strip())
    if not p.is_absolute() and build_dir is not None:
        p = build_dir / p
    try:
        p = p.resolve()
    except OSError:
        return raw.strip()
    if project is not None:
        try:
            return p.relative_to(project.resolve()).as_posix()
        except ValueError:
            pass
    return str(p)


def parse(output: str, build_dir: Optional[Path] = None, project: Optional[Path] = None) -> List[Dict[str, Any]]:
    """Every diagnostic in a build's output, in order, notes under the message before them, repeats dropped."""
    found: List[Dict[str, Any]] = []
    seen = set()
    last: Optional[Dict[str, Any]] = None
    lines = output.splitlines()
    i = 0
    while i < len(lines):
        line = lines[i].rstrip()
        i += 1
        d: Optional[Dict[str, Any]] = None
        m = _GCC.match(line) or _MSVC.match(line)
        if m and not line.startswith("CMake "):
            d = {
                "file": _path(m.group("file"), build_dir, project),
                "line": int(m.group("line")),
                "col": int(m.group("col")) if m.group("col") else None,
                "severity": _severity(m.group("sev")),
                "message": m.group("msg").strip(),
            }
        elif _CMAKE.match(line):
            m = _CMAKE.match(line)
            text = [m.group("msg")] if m.group("msg") else []
            while i < len(lines) and (lines[i].startswith(" ") or not lines[i].strip()):
                if not lines[i].strip() and text and i + 1 < len(lines) and not lines[i + 1].startswith(" "):
                    break
                if lines[i].strip():
                    text.append(lines[i].strip())
                i += 1
            d = {
                # (CMake names files relative to the source folder: the project's)
                "file": _path(m.group("file"), project, project) if m.group("file") else None,
                "line": int(m.group("line")) if m.group("line") else None,
                "col": None,
                "severity": "error" if m.group("sev") == "Error" else "warning",
                "message": " ".join(text).strip() or "CMake " + m.group("sev").lower(),
            }
        elif _LD_UNDEFINED_MAC.match(line):
            syms = []
            while i < len(lines) and (lines[i].startswith(" ") or lines[i].startswith("\t")):
                s = _LD_SYMBOL_MAC.match(lines[i])
                if s:
                    syms.append(s.group("sym"))
                i += 1
            d = {
                "file": None,
                "line": None,
                "col": None,
                "severity": "error",
                "message": "Undefined symbols: " + ", ".join(syms[:5]) + (" ..." if len(syms) > 5 else ""),
            }
        else:
            u = _GNU_UNDEFINED.search(line)
            dup = _DUPLICATE.search(line)
            ld = _LD_GNU.match(line)
            if u:
                d = {"file": None, "line": None, "col": None, "severity": "error"}
                d["message"] = f"undefined reference to '{u.group('sym')}'"
            elif dup:
                d = {"file": None, "line": None, "col": None, "severity": "error"}
                d["message"] = f"duplicate symbol {dup.group('sym').strip()}"
            elif ld:
                msg = ld.group("msg").strip()
                sev = "warning" if msg.startswith("warning") else "error"
                if sev == "error" and not msg.startswith(("error", "symbol(s) not found", "fatal")):
                    continue
                msg = re.sub(r"^(warning|error|fatal error):\s*", "", msg)
                d = {"file": None, "line": None, "col": None, "severity": sev, "message": "linker: " + msg}
        if d is None:
            continue
        if d["severity"] == "note":
            if last is not None and len(last.setdefault("notes", [])) < NOTES:
                last["notes"].append({k: d[k] for k in ("file", "line", "col", "message")})
            continue
        key = (d["file"], d["line"], d["col"], d["message"])
        if key in seen:
            last = None
            continue
        seen.add(key)
        hint = _hint(d["message"])
        if hint:
            d["hint"] = hint
        if d["file"] is None and d["severity"] == "warning" and _ENVIRONMENT.search(d["message"]):
            d["environment"] = True
        found.append(d)
        last = d
    return found


def suggest(diags: List[Dict[str, Any]], names: List[str]) -> None:
    """Hints for unknown names: the nearest names the engine declares (did you mean draw_box?)."""
    for d in diags:
        m = _UNKNOWN_NAME.search(d["message"])
        if not m:
            continue
        name = next(g for g in m.groups() if g)
        close = [c for c in difflib.get_close_matches(name, names, n=4, cutoff=0.6) if c != name][:3]
        if close:
            d["hint"] = f"did you mean {' or '.join(close)}? lampwork docs --query {close[0]}"


def summarize(diags: List[Dict[str, Any]], limit: int = LIMIT) -> Dict[str, Any]:
    """The diagnostics to show: errors first (then warnings), at most limit, and the counts; the environment's notes
    only counted, with a line saying what they are."""
    machine = [d for d in diags if d.get("environment")]
    diags = [d for d in diags if not d.get("environment")]
    ordered = [d for d in diags if d["severity"] == "error"] + [d for d in diags if d["severity"] != "error"]
    out: Dict[str, Any] = {
        "diagnostics": ordered[:limit],
        "truncated": len(ordered) > limit,
        "errors": sum(1 for d in diags if d["severity"] == "error"),
        "warnings": sum(1 for d in diags if d["severity"] == "warning"),
    }
    if machine:
        out["environment"] = len(machine)
        out["environment_note"] = (
            f"{len(machine)} linker note{'' if len(machine) == 1 else 's'} about this machine's set-up, not the game "
            f"(e.g. {machine[0]['message']}: a -L folder in LDFLAGS that doesn't exist): see the log"
        )
    return out


def format_one(d: Dict[str, Any]) -> str:
    """A diagnostic as a compiler prints it: file:line:col: severity: message, and under it its first two notes (where
    a compiler says what it tried: "no known conversion from ...") and the hint."""
    where = d.get("file") or "(link)"
    if d.get("line"):
        where += f":{d['line']}"
        if d.get("col"):
            where += f":{d['col']}"
    text = f"{where}: {d['severity']}: {d['message']}"
    for n in d.get("notes", [])[:2]:
        at = (n.get("file") or "") + (f":{n['line']}" if n.get("line") else "")
        text += f"\n    note: {at + ': ' if at else ''}{n['message']}"
    if d.get("hint"):
        text += f"\n    hint: {d['hint']}"
    return text
