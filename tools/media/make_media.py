# SPDX-License-Identifier: Apache-2.0
"""Makes the pictures in docs/media again from Lampwork's own frames.

Each picture comes from a run with a fixed seed and input: the examples played by their runners from a desktop build
of this checkout, and the four templates made by `lampwork new`, then built and played by `lampwork run`. A new run
draws the same scenes; the files' bytes may differ with another compiler, ImageMagick or ffmpeg. It needs a desktop
build of the checkout, ImageMagick (`magick`) for the PNGs and ffmpeg for the GIF.

    cmake -S . -B build -G Ninja && cmake --build build
    python3 tools/media/make_media.py --build build          # writes docs/media/
    python3 tools/media/make_media.py --list                 # what it makes, and from what

The template projects are made in a temporary folder (--work DIR keeps them). Make the pictures again for a release,
not with every change, and look at them before committing them.
"""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Dict, List

CHECKOUT = Path(__file__).resolve().parents[2]
FPS = 30
BUDGET = 3 * 1024 * 1024  # all of docs/media together

# The examples: (name, the second captured), each played by its own runner from its bench.script, the frame as drawn.
EXAMPLES = [("hello", 4), ("model", 2), ("drive", 2)]

# The templates: each made by `lampwork new` and played from its smoke scenario; the panel (doubled, with the HUD) at
# that second becomes template-<name>.png.
TEMPLATES = [("minimal", 4.0), ("drive", 6.0), ("roll", 4.0), ("explore", 11.0)]

# Pictures from the same runs, for the docs: (template, second, view, file).
EXTRA = [
    ("drive", 6.0, "frame", "frame-drive.png"),  # the frame as render() drew it, before the HUD
    ("explore", 6.5, "panel", "menu-explore.png"),  # the journal: a Menu
]

# The contact sheet of a template's smoke run, as `lampwork run` makes it for an agent to look at.
SHEET = "roll"

# The GIF: the drive template driving to its first flag (7 s, every other frame, the panel as a board shows it).
GIF_TEMPLATE = "drive"
GIF_SCENARIO = {
    "description": "Full throttle to the first flag (docs/media/drive.gif)",
    "seed": 1,
    "seconds": 7,
    "inputs": [{"from": "0s", "to": "end", "hold": {"y": 1}}],
    "capture": {"every": 2},
    "view": "panel",
}


def run(cmd: List[str], **kwargs) -> None:
    """Runs a command, and stops with its output when it fails."""
    r = subprocess.run([str(c) for c in cmd], capture_output=True, text=True, **kwargs)
    if r.returncode != 0:
        sys.exit(f"failed ({r.returncode}): {' '.join(str(c) for c in cmd)}\n{r.stdout}{r.stderr}")


def png(source: Path, out: Path) -> None:
    """A PNG as small as ImageMagick makes it, with no date or other metadata, so it changes only with its pixels."""
    run(
        [
            "magick",
            source,
            "-strip",
            "-define",
            "png:compression-level=9",
            "-define",
            "png:exclude-chunks=date,time",
            out,
        ]
    )


def lampwork(*args: str) -> None:
    run([sys.executable, CHECKOUT / "tools" / "lampwork", *args])


def frame_file(run_dir: Path, view: str, second: float) -> Path:
    return run_dir / f"{view}-{round(second * FPS):05d}.png"


def make_examples(build: Path, work: Path, out: Path) -> None:
    for name, second in EXAMPLES:
        runner = build / "examples" / (name + ("_run.exe" if sys.platform == "win32" else "_run"))
        if not runner.is_file():
            sys.exit(f"no {runner}: build the checkout first (cmake -S . -B {build} && cmake --build {build})")
        # The bench's scene, with only this capture: the script's capture lines are left out and one is added.
        lines = (CHECKOUT / "examples" / name / "bench.script").read_text(encoding="utf-8").splitlines()
        script = [ln for ln in lines if not ln.split("#")[0].strip().startswith(("capture", "view"))]
        script += [f"capture {round(second * FPS)}", "view frame"]
        run_dir = work / "examples" / name
        run([runner, "-", "--out", run_dir, "--quiet"], input="\n".join(script) + "\n")
        png(frame_file(run_dir, "frame", second), out / f"example-{name}.png")


def make_templates(work: Path, out: Path) -> None:
    seconds: Dict[str, List[float]] = {}
    for name, second in TEMPLATES:
        seconds.setdefault(name, []).append(second)
    for name, second, _view, _file in EXTRA:
        seconds.setdefault(name, []).append(second)
    for name in sorted(set(seconds) | {SHEET, GIF_TEMPLATE}):
        project = work / name
        if not (project / "lampwork.json").is_file():
            lampwork("new", str(project), "--template", name, "--name", f"Lampwork {name}")
        lampwork("build", "--project", str(project))
        if name in seconds:
            capture = ",".join(f"{s:g}s" for s in sorted(set(seconds[name])))
            lampwork(
                "run",
                "smoke",
                "--project",
                str(project),
                "--capture",
                capture,
                "--view",
                "both",
                "--out",
                str(project / "runs" / "media"),
            )
        if name == SHEET:
            lampwork("run", "smoke", "--project", str(project), "--out", str(project / "runs" / "sheet"))
            png(project / "runs" / "sheet" / "sheet.png", out / "contact-sheet.png")
        if name == GIF_TEMPLATE:
            scenario = project / "runs" / "gif.json"
            scenario.parent.mkdir(parents=True, exist_ok=True)
            scenario.write_text(json.dumps(GIF_SCENARIO, indent=1) + "\n", encoding="utf-8")
            gif_dir = project / "runs" / "gif"
            lampwork("run", str(scenario), "--project", str(project), "--out", str(gif_dir))
            # Every other frame: 15 a second. One palette for the whole GIF, no dithering (flat faces stay flat).
            run(
                [
                    "ffmpeg",
                    "-loglevel",
                    "error",
                    "-y",
                    "-framerate",
                    "15",
                    "-pattern_type",
                    "glob",
                    "-i",
                    gif_dir / "panel-*.png",
                    "-vf",
                    "split[a][b];[a]palettegen=max_colors=128:stats_mode=full[p];[b][p]paletteuse=dither=none",
                    "-loop",
                    "0",
                    out / "drive.gif",
                ]
            )  # noqa: E501
    for name, second in TEMPLATES:
        png(frame_file(work / name / "runs" / "media", "panel", second), out / f"template-{name}.png")
    for name, second, view, file in EXTRA:
        png(frame_file(work / name / "runs" / "media", view, second), out / file)


def listing() -> List[str]:
    rows = [f"example-{n}.png   examples/{n}: its bench.script, the frame as drawn at {s} s" for n, s in EXAMPLES]
    rows += [f"template-{n}.png   the {n} template's smoke scenario, the panel at {s:g} s" for n, s in TEMPLATES]
    rows += [f"{f}   the {n} template's smoke scenario, the {v} at {s:g} s" for n, s, v, f in EXTRA]
    rows.append(f"contact-sheet.png   the {SHEET} template's smoke run: its contact sheet")
    rows.append(f"drive.gif   the {GIF_TEMPLATE} template: {GIF_SCENARIO['description']}")
    return rows


def main(argv: List[str]) -> int:
    ap = argparse.ArgumentParser(description="Makes docs/media's pictures again from Lampwork's own frames.")
    ap.add_argument("--build", default="build", help="a desktop build of this checkout (default: build)")
    ap.add_argument("--work", help="where the runs and template projects go (default: a temporary folder)")
    ap.add_argument("--out", default=str(CHECKOUT / "docs" / "media"), help="where the pictures go")
    ap.add_argument("--list", action="store_true", help="say what it makes, and make nothing")
    a = ap.parse_args(argv)
    if a.list:
        print("\n".join(listing()))
        return 0
    for tool in ("magick", "ffmpeg"):
        if shutil.which(tool) is None:
            sys.exit(f"{tool} isn't on PATH: it needs ImageMagick and ffmpeg")
    build, out = Path(a.build).resolve(), Path(a.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(a.work).resolve() if a.work else Path(tmp)
        make_examples(build, work, out)
        make_templates(work, out)
    sizes = {p.name: p.stat().st_size for p in sorted(out.iterdir()) if p.suffix in (".png", ".gif")}
    for name, size in sizes.items():
        print(f"{size:>9,} B  {name}")
    total = sum(sizes.values())
    print(f"{total:>9,} B  in all{'' if total <= BUDGET else ': over the 3 MB the docs keep to'}")
    return 0 if total <= BUDGET else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
