# SPDX-License-Identifier: Apache-2.0
"""The lampwork command line end to end: new into a temporary folder, then build, run, check, and a build error read
back as a diagnostic; then a project from each of the other templates, built once, its smoke scenario run and checked
(which plays every scenario's expectations). Needs CMake and a C++17 compiler; takes about a minute.

    python3 tools/lampwork/tests/end_to_end.py [--work DIR] [--keep] [--template NAME ...] [--command CMD [--installed]]

--work is where the temporary projects go (default: the system's temporary folder); they are deleted when everything
passed, and kept to look at when something failed (or with --keep). --template tries only those templates (minimal
always: the command line's own steps use it). --command tests another lampwork command than this checkout's, such as
an installed one (--command lampwork); with --installed it also checks that its projects name no checkout and build
against the engine's sources the package carries, not this checkout's.
"""

from __future__ import annotations

import argparse
import json
import os
import shlex
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Any, Dict, List, Tuple

CHECKOUT = Path(__file__).resolve().parents[3]
CLI = CHECKOUT / "tools" / "lampwork"
TEMPLATES = CHECKOUT / "tools" / "lampwork" / "templates"
GAME = "lantern_test"
COMMAND = [sys.executable, str(CLI)]  # (--command replaces it)
INSTALLED = False  # (--installed)


class Failed(Exception):
    """A step didn't do what it should."""


def lampwork(*args: str, want: int = 0) -> Tuple[Dict[str, Any], float]:
    """Runs a command with --json; its result and how long it took. Fails unless it exits with want."""
    cmd = [*COMMAND, *args, "--json"]
    start = time.monotonic()
    proc = subprocess.run(cmd, capture_output=True, text=True, timeout=300)
    took = time.monotonic() - start
    if proc.returncode != want:
        raise Failed(f"{' '.join(args)}: exit status {proc.returncode}, not {want}\n{proc.stdout}\n{proc.stderr}")
    try:
        return json.loads(proc.stdout), took
    except ValueError:
        raise Failed(f"{' '.join(args)}: stdout isn't one JSON document:\n{proc.stdout}") from None


def expect(condition: bool, what: str, result: Any = None) -> None:
    if not condition:
        shown = "" if result is None else "\n" + json.dumps(result, indent=2)[:4000]
        raise Failed(what + shown)


def steps(root: Path) -> List[str]:
    """The test itself; the lines it reports."""
    done: List[str] = []
    project = str(root / "lantern-test")

    r, took = lampwork("new", project, "--name", "Lantern Test", "--id", GAME)
    expect(r["ok"] and r["id"] == GAME and f"game/{GAME}.cpp" in r["files"], "new made the project", r)
    lampwork("new", project, want=2)  # (not into a folder that isn't empty)
    done.append(f"new: {len(r['files'])} files ({took:.1f} s)")
    if INSTALLED:
        recorded = json.loads((Path(project) / "lampwork.json").read_text(encoding="utf-8"))
        expect("lampwork_dir" not in recorded, "an installed lampwork's project names no checkout", recorded)

    r, took = lampwork("build", "--project", project)
    expect(r["ok"] and r["errors"] == 0 and r["targets"]["run"], "the template builds", r)
    expect(not [d for d in r["diagnostics"] if (d["file"] or "").startswith("game/")], "no warnings in the game", r)
    done.append(f"build: {r['targets']['run']} ({took:.1f} s)")
    if INSTALLED:
        cache = (Path(project) / "build" / "desktop" / "CMakeCache.txt").read_text(encoding="utf-8")
        engine = Path(next(line.split("=", 1)[1] for line in cache.splitlines() if line.startswith("LAMPWORK_DIR:")))
        inside = engine.resolve() == CHECKOUT.resolve() or CHECKOUT.resolve() in engine.resolve().parents
        expect(not inside and (engine / "components" / "lampwork" / "lampwork.h").is_file(), f"built from {engine}")
        done.append(f"installed: the project names no checkout, and built against {engine}")

    r, took = lampwork("run", "smoke", "--project", project)
    expect(r["ok"] and r["expect_ok"] and r["frames_run"] > 0, "the smoke scenario's expectations hold", r)
    expect((Path(project) / r["sheet"]).is_file(), "the run made a contact sheet", r)
    expect("speed=" in r.get("inspect", ""), "the run's summary has the game's inspect() readout", r)
    done.append(f"run smoke: {len(r['expect'])} expectations held, score {r['score']} ({took:.1f} s)")

    r, took = lampwork("run", "--input", "y=1@0s-2s; x=0.5@1s-2s; action@2s", "--seconds", "3", "--project", project)
    expect(r["ok"] and r["frames_run"] == 90 and r["run_id"] == "input", "a run of --input alone", r)
    done.append(f"run --input: {r['frames_run']} frames ({took:.1f} s)")

    r, took = lampwork("check", "--project", project)
    failed = [c for c in r.get("checks", []) if not c["ok"]]
    expect(r["ok"] and not failed and len(r["checks"]) >= 10, "the template passes every check", failed or r)
    done.append(f"check: {len(r['checks'])} passed ({took:.1f} s)")

    # a mistake, read back as file:line: message
    source = Path(project) / "game" / f"{GAME}.cpp"
    text = source.read_text(encoding="utf-8").splitlines(keepends=True)
    step = next(i for i, line in enumerate(text) if "void step(" in line)
    at = next(i for i in range(step, len(text)) if text[i].rstrip().endswith("{")) + 1  # (inside its body)
    text.insert(at, "        draw_cube();\n")
    source.write_text("".join(text), encoding="utf-8")
    r, took = lampwork("build", "--project", project, want=1)
    first = r["diagnostics"][0] if r.get("diagnostics") else {}
    expect(
        not r["ok"] and first.get("file") == f"game/{GAME}.cpp" and first.get("line") == at + 1,
        f"the error is reported at game/{GAME}.cpp:{at + 1}",
        r,
    )
    expect("draw_cube" in first["message"] and "hint" in first, "the error names draw_cube, with a hint", r)
    r2, _ = lampwork("run", "smoke", "--project", project, want=1)
    expect(r2["error"] == "the build failed" and r2["build"]["errors"] >= 1, "run reports the failed build", r2)
    done.append(f"build error: {first['file']}:{first['line']}: {first['message']} ({took:.1f} s)")

    if os.name != "nt" and COMMAND[1:] == [str(CLI)]:
        shim = subprocess.run(
            [str(CHECKOUT / "bin" / "lampwork"), "docs", "--query", "Hud", "--limit", "1", "--json"],
            capture_output=True,
            text=True,
            timeout=60,
            env=dict(os.environ, PYTHON=sys.executable),
        )
        expect(shim.returncode == 0 and json.loads(shim.stdout)["ok"], "bin/lampwork runs the command line")
        done.append("bin/lampwork: ok")
    return done


def templates() -> List[str]:
    """The templates on disk (each a folder with a template.json)."""
    return sorted(d.name for d in TEMPLATES.iterdir() if (d / "template.json").is_file())


def template_steps(root: Path, template: str) -> List[str]:
    """A project from another template: made, built once, its smoke scenario run, and checked; the lines it reports."""
    game = f"{template}_test"
    project = str(root / f"{template}-test")
    r, took = lampwork("new", project, "--template", template, "--id", game)
    expect(r["ok"] and r["template"] == template and f"game/{game}.cpp" in r["files"], f"new made a {template}", r)
    scenarios = sorted(Path(f).stem for f in r["files"] if f.startswith("scenarios/") and f.endswith(".json"))
    expect({"smoke", "idle"} < set(scenarios), f"{template}: a smoke, an idle and a scenario of its own", scenarios)
    made = took

    r, took = lampwork("build", "--project", project)
    expect(r["ok"] and r["errors"] == 0 and r["targets"]["run"], f"{template}: it builds", r)
    expect(not r["diagnostics"], f"{template}: no warnings", r["diagnostics"])
    built = took

    r, took = lampwork("run", "smoke", "--project", project)
    expect(r["ok"] and r["expect_ok"] and r["frames_run"] > 0, f"{template}: the smoke scenario's expectations", r)
    expect((Path(project) / r["sheet"]).is_file() and "=" in r.get("inspect", ""), f"{template}: a sheet, inspect()", r)
    ran = took

    r, took = lampwork("check", "--project", project)
    failed = [c for c in r.get("checks", []) if not c["ok"]]
    expect(r["ok"] and not failed and len(r["checks"]) >= 10, f"{template}: every check passes", failed or r)
    expect(r["warnings"] == 0, f"{template}: no check warns (the board's budget among them)", r)
    budget = next(c["detail"] for c in r["checks"] if c["name"] == "board_budget")
    unplayed = [s for s in scenarios if s not in ("smoke", "idle") and f"scenarios/{s}.json" not in budget]
    expect(not unplayed, f"{template}: check played every scenario", unplayed)
    return [
        f"{template}: new {made:.1f} s, build {built:.1f} s, run smoke {ran:.1f} s, check {took:.1f} s "
        f"({len(r['checks'])} passed; scenarios {', '.join(scenarios)})"
    ]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--work", help="where the temporary project goes")
    ap.add_argument("--keep", action="store_true", help="keep the projects afterwards")
    ap.add_argument("--template", action="append", help="only this template besides minimal (again for more)")
    ap.add_argument("--command", help="the lampwork command to test (default: this checkout's, with this Python)")
    ap.add_argument("--installed", action="store_true", help="--command is an installed package's (more checks)")
    args = ap.parse_args()
    global INSTALLED
    if args.command:
        COMMAND[:] = shlex.split(args.command)
    INSTALLED = args.installed
    others = [t for t in templates() if t != "minimal" and (not args.template or t in args.template)]
    if args.work:
        Path(args.work).mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix="lampwork-e2e-", dir=args.work))
    start = time.monotonic()
    try:
        for line in steps(root):
            print(line, flush=True)
        for template in others:
            for line in template_steps(root, template):
                print(line, flush=True)
    except (Failed, subprocess.TimeoutExpired) as e:
        print(f"FAILED: {e}\n(the project is kept in {root})", file=sys.stderr)
        return 1
    print(f"end to end: passed in {time.monotonic() - start:.1f} s")
    if args.keep:
        print(f"(kept in {root})")
    else:
        shutil.rmtree(root, ignore_errors=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
