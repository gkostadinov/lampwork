# SPDX-License-Identifier: Apache-2.0
"""Makes the pictures in docs/media again from Lampwork's own frames.

Each picture comes from a run with a fixed seed and input: the examples played by their runners from a desktop build
of this checkout, and the four templates made by `lampwork new`, then built and played by `lampwork run`. A new run
draws the same scenes; the files' bytes may differ with another compiler, ImageMagick or ffmpeg. It needs a desktop
build of the checkout, ImageMagick (`magick`, with WebP) for the PNGs and the montage, and ffmpeg for the GIF.

    cmake -S . -B build -G Ninja && cmake --build build
    python3 tools/media/make_media.py --build build          # writes docs/media/
    python3 tools/media/make_media.py --list                 # what it makes, and from what

The words on the social preview are drawn in the engine's own bitmap font, read from its glyph pictures in
components/lampwork/lampwork_font.cpp, so no font file is needed. The two ridgeback-*.png in docs/media are copies of
pictures in Ridgeback's repository (same authors, same licence), shown in the README: this script doesn't make them,
and leaves them be.

The template projects are made in a temporary folder (--work DIR keeps them). Make the pictures again for a release,
not with every change, and look at them before committing them.
"""

from __future__ import annotations

import argparse
import json
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Dict, List, Tuple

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

# The README's moving picture: a stretch of each template's title demo (the game playing itself, seed 1) in turn,
# every other frame (15 a second), the panel as a board shows it; (template, from, to) in seconds of the demo. An
# animated WebP, lossless: as a GIF the same frames need a 128-colour palette and about 1.8 times the bytes.
MONTAGE = [("drive", 22.4, 24.8), ("minimal", 38.0, 40.4), ("explore", 17.6, 20.0), ("roll", 14.4, 16.8)]
MONTAGE_FILE = "montage.webp"

# The repository's social preview (GitHub's Settings, Social preview: 1280 x 640, under 1 MB), which the owner
# uploads: the four templates' pictures on the right, 280 x 280 each, and the name and a line on the left, in the
# engine's own font. Each line: (text, face, scale, colour, x, y), its top left; it must end before the pictures.
SOCIAL_FILE = "social-preview.png"
SOCIAL_SIZE = (1280, 640)
SOCIAL_BACKGROUND = "#10151c"
SOCIAL_PICTURES = ["template-drive.png", "template-minimal.png", "template-explore.png", "template-roll.png"]
SOCIAL_GRID = (648, 32, 280, 16)  # the pictures' left, top, size and the gap between them
SOCIAL_LINES = [
    ("Lampwork", "large", 5, "#f4ecd8", 64, 92),
    ("3D Engine", "large", 5, "#f2a541", 64, 192),
    ("A 3D game engine for the ESP32", "small", 3, "#dcd6c6", 64, 330),
    ("in C++17, drawn on the CPU.", "small", 3, "#dcd6c6", 64, 366),
    ("Its MCP server lets AI coding agents", "small", 3, "#dcd6c6", 64, 420),
    ("make, build, run and check games.", "small", 3, "#dcd6c6", 64, 456),
    ("Apache-2.0 \u00b7 tested on an ESP32-S31", "small", 2, "#8b919b", 64, 556),
]

# The engine's bitmap font (lampwork_font.cpp): glyphs drawn as pictures, 5 columns by 9 rows, twelve to a band, in
# character order from the space; after printable ASCII, a middle dot, a degree sign, an ellipsis and a box.
FONT_SOURCE = CHECKOUT / "components" / "lampwork" / "lampwork_font.cpp"
FONT_EXTRA = "\u00b7\u00b0\u2026"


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


# ---- the engine's font ----------------------------------------------------------------------------------------------


def engine_font() -> List[Tuple[int, List[str]]]:
    """The engine's glyphs, in its order: (width, its 9 rows of '#' and '.'), read from lampwork_font.cpp's SHEET. A
    glyph is as wide as its rightmost lit column; the space is 3."""
    text = FONT_SOURCE.read_text(encoding="utf-8")
    start = text.index("SHEET[][ROWS] = {")
    rows = re.findall(r'"([.# ]+)"', text[start : text.index("\n};", start)])
    glyphs: List[Tuple[int, List[str]]] = []
    for band in range(0, len(rows), 9):
        lines = [row.split(" ") for row in rows[band : band + 9]]
        for k in range(len(lines[0])):
            pic = [line[k] for line in lines]
            lit = [c + 1 for row in pic for c, ch in enumerate(row) if ch == "#"]
            glyphs.append((3 if not glyphs else max(lit, default=0), pic))
    if len(glyphs) != 95 + len(FONT_EXTRA) + 1:
        sys.exit(f"{FONT_SOURCE}: {len(glyphs)} glyphs where the font has 99: has its table changed shape?")
    return glyphs


def large_glyph(pic: List[str]) -> List[str]:
    """The large face's glyph, as lampwork_font.cpp's pack_large() makes it: the small one doubled, with an unlit
    pixel's quarter filled between two lit neighbours (a step in a diagonal, not a square corner)."""

    def lit(x: int, y: int) -> bool:
        return 0 <= x < 5 and 0 <= y < 9 and pic[y][x] == "#"

    def step(x: int, y: int, dx: int, dy: int) -> bool:
        return lit(x + dx, y) and lit(x, y + dy) and not (lit(x + dx, y + dy) or lit(x - dx, y) or lit(x, y - dy))

    out = [[" "] * 10 for _ in range(18)]
    for y in range(9):
        for x in range(5):
            p = lit(x, y)
            for (qx, qy), (dx, dy) in {(0, 0): (-1, -1), (1, 0): (1, -1), (0, 1): (-1, 1), (1, 1): (1, 1)}.items():
                out[2 * y + qy][2 * x + qx] = "#" if p or step(x, y, dx, dy) else "."
    return ["".join(row) for row in out]


def text_mask(text: str, face: str, scale: int) -> Tuple[int, int, bytes]:
    """Words in the engine's font as a mask (width, height, a byte a pixel: 255 lit, 0 not), each font pixel scale x
    scale: the small face (9 rows a line) or the large (18), with the gap between glyphs the HUD leaves (1 or 2)."""
    glyphs = engine_font()
    large = face == "large"
    cell, gap = (18, 2) if large else (9, 1)
    placed, x = [], 0
    for ch in text:
        g = ord(ch) - 32 if 32 <= ord(ch) < 127 else 95 + FONT_EXTRA.index(ch) if ch in FONT_EXTRA else len(glyphs) - 1
        width, pic = glyphs[g]
        placed.append((x, large_glyph(pic) if large else pic))
        x += (2 * width if large else width) + gap
    w, h = max(x - gap, 1) * scale, cell * scale
    mask = bytearray(w * h)
    for gx, pic in placed:
        for r, row in enumerate(pic):
            for c, ch in enumerate(row):
                if ch == "#" and (gx + c) * scale < w:
                    for y in range(r * scale, (r + 1) * scale):
                        start = y * w + (gx + c) * scale
                        mask[start : start + scale] = b"\xff" * scale
    return w, h, bytes(mask)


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
    for name in sorted(set(seconds) | {SHEET, GIF_TEMPLATE} | {m[0] for m in MONTAGE}):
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


def make_montage(work: Path, out: Path) -> None:
    """The README's moving picture: each MONTAGE stretch played from its template's title demo, then the frames in
    turn as one lossless animated WebP (the template projects are already made and built)."""
    frames: List[Path] = []
    for name, start, end in MONTAGE:
        project = work / name
        at = list(range(round(start * FPS), round(end * FPS), 2))
        scenario = project / "runs" / "montage.json"
        scenario.parent.mkdir(parents=True, exist_ok=True)
        scenario.write_text(
            json.dumps(
                {
                    "description": f"The title demo from {start:g} s to {end:g} s (docs/media/{MONTAGE_FILE})",
                    "seed": 1,
                    "mode": "demo",
                    "seconds": end,
                    "capture": {"at": at},
                    "view": "panel",
                },
                indent=1,
            )
            + "\n",
            encoding="utf-8",
        )
        run_dir = project / "runs" / "montage"
        lampwork("run", str(scenario), "--project", str(project), "--out", str(run_dir))
        frames += [run_dir / f"panel-{f:05d}.png" for f in at]
    lossless = ["-define", "webp:lossless=true", "-define", "webp:method=6"]
    run(["magick", "-delay", "1x15", *frames, "-loop", "0", "-strip", *lossless, out / MONTAGE_FILE])


def make_social(work: Path, out: Path) -> None:
    """The social preview, from the template pictures already in out and the words in the engine's font."""
    width, height = SOCIAL_SIZE
    left, top, size, gap = SOCIAL_GRID
    cmd: List[object] = ["magick", "-size", f"{width}x{height}", f"xc:{SOCIAL_BACKGROUND}"]
    for i, picture in enumerate(SOCIAL_PICTURES):
        x, y = left + (i % 2) * (size + gap), top + (i // 2) * (size + gap)
        look = ["-filter", "box", "-resize", f"{size}x{size}"]
        cmd += ["(", out / picture, *look, ")", "-geometry", f"+{x}+{y}", "-composite"]
    for i, (text, face, scale, colour, x, y) in enumerate(SOCIAL_LINES):
        w, h, mask = text_mask(text, face, scale)
        if x + w > left - gap:
            sys.exit(f'social preview: "{text}", {w} px wide at x {x}, runs into the pictures at x {left}')
        mask_file = work / f"social-line-{i}.pgm"
        mask_file.write_bytes(f"P5 {w} {h} 255\n".encode("ascii") + mask)
        words = ["(", "-size", f"{w}x{h}", f"xc:{colour}", mask_file, "-alpha", "off", "-compose", "CopyOpacity"]
        cmd += [*words, "-composite", ")", "-compose", "over", "-geometry", f"+{x}+{y}", "-composite"]
    made = work / "social.png"
    run([*cmd, "-depth", "8", made])  # (8 bits a channel: ImageMagick's canvas would make it 16)
    png(made, out / SOCIAL_FILE)


def listing() -> List[str]:
    rows = [f"example-{n}.png   examples/{n}: its bench.script, the frame as drawn at {s} s" for n, s in EXAMPLES]
    rows += [f"template-{n}.png   the {n} template's smoke scenario, the panel at {s:g} s" for n, s in TEMPLATES]
    rows += [f"{f}   the {n} template's smoke scenario, the {v} at {s:g} s" for n, s, v, f in EXTRA]
    rows.append(f"contact-sheet.png   the {SHEET} template's smoke run: its contact sheet")
    rows.append(f"drive.gif   the {GIF_TEMPLATE} template: {GIF_SCENARIO['description']}")
    stretches = ", ".join(f"{n} {a:g}-{b:g} s" for n, a, b in MONTAGE)
    rows.append(f"{MONTAGE_FILE}   the templates' title demos in turn: {stretches}")
    rows.append(f"{SOCIAL_FILE}   the social preview: {', '.join(SOCIAL_PICTURES)} and the name, in the engine's font")
    rows.append("ridgeback-*.png   not made here: copies from Ridgeback's repository (its docs/media)")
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
        make_montage(work, out)
        make_social(work, out)
    sizes = {p.name: p.stat().st_size for p in sorted(out.iterdir()) if p.suffix in (".png", ".gif", ".webp")}
    for name, size in sizes.items():
        print(f"{size:>9,} B  {name}")
    total = sum(sizes.values())
    print(f"{total:>9,} B  in all{'' if total <= BUDGET else ': over the 3 MB the docs keep to'}")
    return 0 if total <= BUDGET else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
