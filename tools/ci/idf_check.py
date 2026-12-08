#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Checks an ESP-IDF build of one of this repository's projects. esp_idf_build.sh runs it after each build, in CI and
by hand.

- No compiler warnings in Lampwork's own sources: the log's "FILE:LINE:COL: warning:" lines whose file is in this
  checkout, outside managed_components and the build folder. ESP-IDF's warnings and other components' are not counted.
- The engine's hot code in internal RAM: each object that components/lampwork/iram.lf.in names, if it is linked, has
  its code in .iram0.text and none in flash, in the build's map file. The map is read as `lampwork build --board` reads
  a game's (tools/lampwork/board.py). With --all-hot each of them must be linked too: the bench draws everything,
  while Spin draws no terrain, so lampwork_terrain is not linked there.

    python3 tools/ci/idf_check.py [--all-hot] --log BUILD_DIR.log BUILD_DIR

The exit status is 0 when both hold, 1 when either does not, and 2 when the log or the map file can't be read.
Standard library only.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path
from typing import List, Optional

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

from lampwork import board  # noqa: E402

SHOWN = 20  # warnings listed (all are counted)
_ANSI = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")  # (ESP-IDF asks GCC for coloured messages)
_WARNING = re.compile(r"^(?P<file>[^\s:][^:]*):(?P<line>\d+):(?:\d+:)?\s+warning:\s+(?P<msg>.*)$")


def _inside(path: Path, folder: Path) -> bool:
    try:
        path.relative_to(folder)
        return True
    except ValueError:
        return False


def our_warnings(log: str, root: Path, build_dir: Path) -> List[str]:
    """The compiler's warnings in the checkout's own files, each once, as "path:line: message" (path from the root).
    A relative path in the log is taken from the build folder, as the compiler was run there."""
    root, build_dir = root.resolve(), build_dir.resolve()
    found: List[str] = []
    for raw in log.splitlines():
        m = _WARNING.match(_ANSI.sub("", raw).strip())
        if not m:
            continue
        path = Path(m.group("file"))
        if not path.is_absolute():
            path = build_dir / path
        path = path.resolve()
        if not _inside(path, root) or _inside(path, build_dir):
            continue
        rel = path.relative_to(root)
        if "managed_components" in rel.parts:
            continue
        item = f"{rel.as_posix()}:{m.group('line')}: {m.group('msg').strip()}"
        if item not in found:
            found.append(item)
    return found


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(
        prog="idf_check.py", description="Check an ESP-IDF build: Lampwork's warnings, and its hot code in IRAM."
    )
    ap.add_argument("--log", type=Path, required=True, help="the build's output (esp_idf_build.sh: BUILD_DIR.log)")
    ap.add_argument("--all-hot", action="store_true", help="each of the engine's hot objects must be linked")
    ap.add_argument("build_dir", type=Path, help="the build folder (idf.py -B), with the app's map file")
    args = ap.parse_args(argv)

    try:
        log = args.log.read_text(encoding="utf-8", errors="replace")
    except OSError as e:
        print(f"idf_check: can't read the log: {e}", file=sys.stderr)
        return 2
    maps = sorted(args.build_dir.glob("*.map"))
    if not maps:
        print(f"idf_check: no map file in {args.build_dir}", file=sys.stderr)
        return 2
    placed = board.iram(maps[0].read_text(encoding="utf-8", errors="replace"), board.hot_objects(ROOT))
    if placed is None:
        print(f"idf_check: {maps[0]} has no memory map", file=sys.stderr)
        return 2

    warnings = our_warnings(log, ROOT, args.build_dir)
    print(f"warnings in Lampwork's sources: {len(warnings)}")
    for w in warnings[:SHOWN]:
        print("  " + w)
    if len(warnings) > SHOWN:
        print(f"  ... and {len(warnings) - SHOWN} more")

    print(f"the engine's code in .iram0.text: {placed['bytes']} bytes ({maps[0].name})")
    if placed["in_flash"]:
        print("hot objects with code in flash: " + ", ".join(placed["in_flash"]))
    if placed["not_linked"]:
        print(
            "hot objects not linked: "
            + ", ".join(placed["not_linked"])
            + (" (each must be, with --all-hot)" if args.all_hot else "")
        )
    hot = placed["ok"] and not (args.all_hot and placed["not_linked"])
    print("hot objects all in IRAM" if hot else "HOT OBJECTS NOT ALL IN IRAM")
    return 0 if hot and not warnings else 1


if __name__ == "__main__":
    sys.exit(main())
