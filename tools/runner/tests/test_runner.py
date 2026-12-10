# SPDX-License-Identifier: Apache-2.0
"""The headless runner's tests, on the fixture game (fixture_game.cpp).

Run by CTest as: python3 test_runner.py <path to fixture_run> <work directory>

Each test plays a script and checks what the runner wrote: report.json's fields, the PNGs (read back here with zlib,
their CRCs and Adler-32 checked), frames.txt, determinism, saves and the script's error messages. Standard library
only.
"""

import json
import os
import shutil
import struct
import subprocess
import sys
import unittest
import zlib
from pathlib import Path
from typing import Dict, List, Tuple

HERE = Path(__file__).resolve().parent
RUN = ""  # fixture_run, from the command line
WORK = Path(".")  # where the runs go, from the command line
W = H = 240  # the frame's size (checked against the report)


def play(name: str, script: str, *args: str) -> Tuple[subprocess.CompletedProcess, Path]:
    """Plays a script into a fresh directory under WORK; returns the process and the directory."""
    out = WORK / name
    shutil.rmtree(out, ignore_errors=True)
    proc = subprocess.run(
        [RUN, "-", "--out", str(out), *args], input=script, capture_output=True, text=True, timeout=120
    )
    return proc, out


def played(test: unittest.TestCase, name: str, script: str) -> Tuple[dict, Path]:
    """Plays a script that must work; returns its report and directory."""
    proc, out = play(name, script)
    test.assertEqual(proc.returncode, 0, proc.stderr)
    return json.loads((out / "report.json").read_text(encoding="utf-8")), out


def read_png(path: Path) -> Tuple[int, int, bytes]:
    """Reads a PNG as the runner writes it (8-bit RGB): its width, height and RGB bytes, every check verified."""
    data = path.read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", f"{path}: not a PNG"
    pos, chunks = 8, []
    while pos < len(data):
        (n,) = struct.unpack(">I", data[pos : pos + 4])
        kind, body = data[pos + 4 : pos + 8], data[pos + 8 : pos + 8 + n]
        (crc,) = struct.unpack(">I", data[pos + 8 + n : pos + 12 + n])
        assert zlib.crc32(kind + body) == crc, f"{path}: {kind!r} CRC"
        chunks.append((kind, body))
        pos += 12 + n
    assert [k for k, _ in chunks][0] == b"IHDR" and chunks[-1][0] == b"IEND", f"{path}: chunk order"
    w, h, depth, color, method, filtering, interlace = struct.unpack(">IIBBBBB", chunks[0][1])
    assert (depth, color, method, filtering, interlace) == (8, 2, 0, 0, 0), f"{path}: not 8-bit RGB"
    raw = zlib.decompress(b"".join(body for kind, body in chunks if kind == b"IDAT"))  # (checks the Adler-32)
    row = 1 + 3 * w
    assert len(raw) == h * row, f"{path}: {len(raw)} bytes of image data for {w} x {h}"
    assert all(raw[y * row] == 0 for y in range(h)), f"{path}: a row filter other than none"
    return w, h, b"".join(raw[y * row + 1 : (y + 1) * row] for y in range(h))


def pixel(rgb: bytes, w: int, x: int, y: int) -> Tuple[int, int, int]:
    """The RGB of pixel x, y."""
    i = 3 * (y * w + x)
    return rgb[i], rgb[i + 1], rgb[i + 2]


def hashes(out: Path) -> List[str]:
    """frames.txt's hashes."""
    return (out / "frames.txt").read_text(encoding="utf-8").split()


SMOKE = (HERE / "smoke.script").read_text(encoding="utf-8")


class Smoke(unittest.TestCase):
    """smoke.script: drive over a gem, hop, open the menu with a tap, resume."""

    report: Dict = {}
    out = Path(".")

    @classmethod
    def setUpClass(cls) -> None:
        proc, cls.out = play("smoke", SMOKE)
        assert proc.returncode == 0, proc.stderr
        assert "fixture: 180 frames" in proc.stdout, proc.stdout
        cls.report = json.loads((cls.out / "report.json").read_text(encoding="utf-8"))

    def test_game_and_settings(self) -> None:
        r = self.report
        self.assertEqual(r["report"], "lampwork-run")
        self.assertEqual(r["game"]["id"], "fixture")
        self.assertEqual(r["game"]["title"], "Fixture Field")
        self.assertEqual((r["game"]["frame_w"], r["game"]["frame_h"], r["game"]["fps"]), (W, H, 30))
        self.assertEqual(r["script"]["seed"], 7)
        self.assertEqual(r["script"]["mode"], "play")
        self.assertEqual(r["script"]["view"], "both")
        self.assertEqual(r["frames_run"], 180)
        self.assertFalse(r["over"]["over"])
        self.assertIsNone(r["over"]["frame"])

    def test_score_rises_with_a_pickup(self) -> None:
        r = self.report
        self.assertGreaterEqual(r["events"]["EV_PICKUP"]["count"], 1)
        first = r["events"]["EV_PICKUP"]["first"][0]
        self.assertGreaterEqual(r["score"], 10)
        before = [c for c in r["captures"] if c["frame"] < first]
        after = [c for c in r["captures"] if c["frame"] > first]
        self.assertEqual(before[-1]["hud"]["score"], 0)
        self.assertGreaterEqual(after[0]["hud"]["score"], 10)
        self.assertIn("EV_POWER", r["events"])  # (the hop)

    def test_hud_samples(self) -> None:
        end = self.report["end"]
        self.assertEqual(end["frame"], 179)
        hud = end["hud"]
        self.assertEqual(hud["meter_name"], "Fuel")
        self.assertTrue(0 < hud["meter"] < 1)
        self.assertEqual(hud["buttons"], [{"index": 0, "label": "Menu", "on": False, "icon": 0}])
        self.assertIn("gem", hud["line"])
        self.assertEqual(hud["toast"], "Gem 1 picked up")
        self.assertEqual(end["menu"]["rows"][1]["row"], "Reset score")
        for key in ("engine", "cargo", "cinematic", "night", "speed", "map_marks", "stage"):
            self.assertIn(key, hud)

    def test_tap_on_the_button_opens_the_menu(self) -> None:
        r = self.report
        self.assertEqual(r["taps"], [{"frame": 120, "x": 120, "y": 226, "as": "button", "index": 0}])
        by_frame = {c["frame"]: c for c in r["captures"]}
        self.assertFalse(by_frame[90]["menu"]["open"])
        self.assertTrue(by_frame[120]["menu"]["open"])
        self.assertTrue(by_frame[126]["menu"]["open"])
        self.assertFalse(r["end"]["menu"]["open"])  # (resumed at 4.5 s)
        # the card is still: the frames behind it repeat (and no warning says otherwise)
        h = hashes(self.out)
        self.assertEqual(len(set(h[120:135])), 1)
        self.assertEqual(h[119], h[120])

    def test_captures_and_colours(self) -> None:
        caps = self.report["captures"]
        self.assertEqual([c["frame"] for c in caps], [0, 30, 60, 90, 120, 126, 179])
        self.assertTrue(caps[-1]["end"])
        for c in caps:
            self.assertGreaterEqual(c["colors"]["distinct"], 4)
            self.assertLess(c["colors"]["top_share"], 0.99)
            self.assertTrue(c["colors"]["top"].startswith("#"))
            self.assertEqual(set(c["files"]), {"frame", "panel"})

    def test_pngs(self) -> None:
        for c in self.report["captures"]:
            w, h, frame = read_png(self.out / c["files"]["frame"])
            self.assertEqual((w, h), (W, H))
            w, h, panel = read_png(self.out / c["files"]["panel"])
            self.assertEqual((w, h), (2 * W, 2 * H))
            # doubled by nearest neighbour: away from the HUD each frame pixel is a 2 x 2 block
            for x, y in ((120, 120), (60, 150), (200, 100)):
                p = pixel(frame, W, x, y)
                if not c["menu"]["open"]:
                    self.assertEqual(pixel(panel, 2 * W, 2 * x, 2 * y), p)
                    self.assertEqual(pixel(panel, 2 * W, 2 * x + 1, 2 * y + 1), p)
        w, h, _ = read_png(self.out / self.report["sheet"])
        # (a two-line header, then each row of tiles with its time and the game's inspect() on one to three lines)
        self.assertEqual(w, 4 + 3 * (W + 4))
        self.assertIn(h, [4 + 24 + 3 * (H + 13 + 13 + 10 * k + 4) for k in range(3)])

    def test_inspect(self) -> None:
        r = self.report
        end = r["end"]
        self.assertRegex(end["inspect_text"], r"^x=-?\d+\.\d z=\d+\.\d speed=\d+\.\d gems=1 state=(ground|hop)$")
        self.assertEqual(end["inspect"]["gems"], 1)
        self.assertIsInstance(end["inspect"]["z"], (int, float))
        self.assertGreater(end["inspect"]["z"], 10)
        self.assertIn(end["inspect"]["state"], ("ground", "hop"))  # (a word stays words)
        by_frame = {c["frame"]: c for c in r["captures"]}
        self.assertEqual(by_frame[0]["inspect"]["speed"], 6)  # (full ahead)
        self.assertEqual(by_frame[90]["inspect"]["speed"], 0)  # (let go at 3 s, and the hop)
        self.assertEqual(by_frame[90]["inspect"]["state"], "hop")
        self.assertEqual(list(by_frame[30]["inspect"]), ["x", "z", "speed", "gems", "state"])  # (in its order)
        # printed under the first tile, in its own colour
        w, h, rgb = read_png(self.out / r["sheet"])
        under = [pixel(rgb, w, x, y) for y in range(4 + 24 + H + 13, 4 + 24 + H + 26) for x in range(4, 4 + W)]
        self.assertIn((148, 223, 255), under)  # (0x96FF)

    def test_panel_differs_from_frame_by_the_hud(self) -> None:
        c = self.report["captures"][0]
        _, _, frame = read_png(self.out / c["files"]["frame"])
        _, _, panel = read_png(self.out / c["files"]["panel"])
        # the Menu button's middle, at frame pixel (120, 226)
        self.assertNotEqual(pixel(panel, 2 * W, 240, 452), pixel(frame, W, 120, 226))

    def test_frames_file(self) -> None:
        h = hashes(self.out)
        self.assertEqual(len(h), 180)
        self.assertTrue(all(len(x) == 16 and int(x, 16) >= 0 for x in h))
        self.assertGreater(len(set(h[:30])), 1)  # (it moves in its first second)

    def test_timing_allocations_warnings(self) -> None:
        r = self.report
        for key in ("step_us", "render_us", "hud_us"):
            t = r["timing"][key]
            self.assertLessEqual(t["p50"], t["p95"])
            self.assertLessEqual(t["p95"], t["max"])
        self.assertIn("desktop", r["timing"]["note"])
        a = r["allocations"]
        self.assertTrue(a["counted"])
        for phase in ("step", "render"):
            for part in ("first_second", "rest"):
                self.assertEqual(a[phase][part]["count"], 0, (phase, part))
        self.assertEqual(r["warnings"], [])

    def test_draw_counters_and_board_estimate(self) -> None:
        d = self.report["draw"]
        if not d["counted"]:  # (built with -DLAMPWORK_STATS=OFF: no counters, so no estimate)
            self.assertIn("LAMPWORK_STATS", d["note"])
            self.assertEqual(set(d), {"counted", "note"})
            return
        names = [
            "polys",
            "poly_px",
            "tints",
            "tint_px",
            "rows",
            "glows",
            "glow_px",
            "lines",
            "line_px",
            "dots",
            "dot_px",
            "puffs",
            "puff_px",
            "sky_px",
            "outline_px",
            "meshes",
            "verts",
            "views",
            "items",
        ]
        self.assertEqual(list(d["counters"]), names)
        c = {k: v for k, v in d["counters"].items()}
        for k, v in c.items():
            self.assertLessEqual(v["p50"], v["p95"], k)
            self.assertLessEqual(v["p95"], v["max"], k)
        self.assertEqual(c["sky_px"]["max"], W * H)  # (the sky fills the frame, then the ground goes over it)
        self.assertGreater(c["polys"]["p50"], 300)  # (the ground's triangles, two a cell)
        self.assertEqual(c["tints"]["max"], 1)  # (the box's shadow)
        self.assertGreater(c["glows"]["max"], 0)  # (the gems')
        self.assertGreater(c["puffs"]["max"], 0)  # (the sky's clouds)
        self.assertGreaterEqual(c["rows"]["p50"], H // 2)
        self.assertEqual((c["lines"]["max"], c["dots"]["max"], c["outline_px"]["max"], c["items"]["max"]), (0, 0, 0, 0))
        self.assertGreater(c["views"]["p50"], 0)
        ms, b = d["board_ms"], d["board"]
        self.assertLessEqual(ms["p50"], ms["p95"])
        self.assertLessEqual(ms["p95"], ms["max"])
        self.assertEqual((b["budget_ms"], b["us_per_draw"], b["us_per_pixel"]), (33, 18.3, 0.041))
        # (a frame's estimate is its counters weighed: the typical frame's near the typical counters')
        draws = sum(c[k]["p50"] for k in ("polys", "tints", "lines", "glows", "puffs"))
        pixels = sum(c[k]["p50"] for k in ("poly_px", "tint_px", "line_px", "glow_px", "dot_px", "puff_px", "sky_px"))
        self.assertAlmostEqual(ms["p50"], (draws * 18.3 + pixels * 0.041) / 1000, delta=1.0)
        self.assertEqual((b["over"], b["over_ranges"]), (0, []))
        self.assertTrue(0 <= b["worst_frame"] < 180)
        self.assertEqual((b["dominant"]["kind"], b["dominant"]["counters"]), ("fill_poly", "polys, poly_px"))
        self.assertGreater(b["dominant"]["share"], 0.5)
        self.assertIn("examples/esp32/bench", b["note"])

    def test_save_and_roundtrip(self) -> None:
        r = self.report
        self.assertEqual(r["saves"], [{"frame": 90, "size": 8, "file": "save-00090.bin"}])
        self.assertEqual((self.out / "save-00090.bin").read_bytes()[:4], b"FXS1")
        (rt,) = r["roundtrips"]
        self.assertEqual(rt["frame"], 60)
        self.assertTrue(rt["taken"])
        self.assertTrue(rt["resave_same"])
        self.assertTrue(rt["next_checked"])
        self.assertFalse(rt["next_same"])  # (the save holds the score only: the box starts over)


class Runs(unittest.TestCase):
    """Other scripts: determinism, demo, over, saves, errors."""

    def test_deterministic(self) -> None:
        _, a = played(self, "same_a", SMOKE)
        _, b = played(self, "same_b", SMOKE)
        self.assertEqual(hashes(a), hashes(b))
        self.assertEqual((a / "sheet.png").read_bytes(), (b / "sheet.png").read_bytes())
        self.assertEqual((a / "panel-00060.png").read_bytes(), (b / "panel-00060.png").read_bytes())

    def test_input_matters(self) -> None:
        _, smoke = played(self, "matters_smoke", SMOKE)
        _, idle = played(self, "matters_idle", "seed 7\nframes 6s\n")
        self.assertNotEqual(hashes(smoke)[60], hashes(idle)[60])

    def test_weave_steers_from_side_to_side(self) -> None:
        # x = sin(1.2 t) at 6 m/s: the box goes 5 (1 - cos 1.2 t) m right, 10 m at 2.6 s (half a sway), and back
        r, _ = played(self, "weave", "frames 6s\nhold 0 end y=1 weave=1.2\ncapture 2.6s 5.2s\n")
        right, back = (c["inspect"]["x"] for c in r["captures"])
        self.assertGreater(right, 9.5)
        self.assertLess(abs(back), 0.5)

    def test_seed_matters(self) -> None:
        _, a = played(self, "seed_1", "seed 1\nframes 2s\nhold 0 end y=1\n")
        _, b = played(self, "seed_2", "seed 2\nframes 2s\nhold 0 end y=1\n")
        self.assertNotEqual(hashes(a), hashes(b))

    def test_after_demo_replays_like_a_fresh_game(self) -> None:
        _, fresh = played(self, "fresh", SMOKE)
        r, after = played(self, "after_demo", SMOKE + "after_demo 5s\n")
        self.assertEqual(r["script"]["after_demo"], 150)
        self.assertEqual(hashes(fresh), hashes(after))

    def test_demo_plays_itself_and_never_ends(self) -> None:
        r, _ = played(self, "demo", "mode demo\nframes 40s\ncapture every 10s\n")
        self.assertEqual(r["frames_run"], 1200)
        self.assertFalse(r["over"]["over"])
        pickup = r["events"]["EV_PICKUP"]
        self.assertGreaterEqual(pickup["count"], 3)
        self.assertEqual(len(pickup["first"]), pickup["count"])  # (every frame it happened in, up to 1000)
        self.assertEqual(pickup["first"], sorted(set(pickup["first"])))
        self.assertEqual(len(r["captures"]), 4)

    def test_over_stops_the_run(self) -> None:
        r, out = played(self, "over", "frames 5s\nhold 0 end y=1\ndebug 10 2 0\n")
        self.assertEqual(r["calls"], [{"frame": 10, "debug": True, "op": 2, "arg": 0, "done": True}])
        self.assertTrue(r["over"]["over"])
        self.assertEqual(r["over"]["frame"], 10)
        self.assertAlmostEqual(r["over"]["seconds"], 10 / 30)
        self.assertEqual(r["frames_run"], 11)
        self.assertEqual(r["ending"], "The tank ran dry")
        self.assertIn("EV_OVER", r["events"])
        self.assertEqual(len(hashes(out)), 11)
        self.assertEqual(r["captures"][-1]["frame"], 10)
        self.assertTrue(r["captures"][-1]["end"])
        self.assertTrue(r["captures"][-1]["over"])

    def test_frames_over_the_board_budget(self) -> None:
        proc, out = play("heavy", "frames 3s\ndebug 30 4 2\ndebug 60 4 0\ndebug 80 4 3\n")
        self.assertEqual(proc.returncode, 0, proc.stderr)
        d = json.loads((out / "report.json").read_text(encoding="utf-8"))["draw"]
        if not d["counted"]:  # (built without the counters: no estimate, and the summary says none)
            self.assertNotIn("board estimate", proc.stdout)
            self.assertNotIn("board", d)
            return
        self.assertRegex(proc.stdout, r"board estimate p95 \d+\.\d ms of 33")
        b = d["board"]
        self.assertEqual(b["over"], 40)  # (the ground drawn three times from frame 30, four times from 80)
        self.assertEqual(b["over_ranges"], [[30, 59], [80, 89]])
        self.assertTrue(80 <= b["worst_frame"] <= 89)
        self.assertEqual(b["dominant"]["kind"], "fill_poly")
        self.assertGreater(b["dominant"]["ms"], 33)

    def test_stop_never_plays_on(self) -> None:
        r, _ = played(self, "never", "frames 2s\nstop never\ndebug 10 2 0\n")
        self.assertEqual(r["frames_run"], 60)
        self.assertEqual(r["over"]["frame"], 10)

    def test_menu_rows(self) -> None:
        script = "frames 3s\ndebug 0 1 50\nbutton 1s 0\nchoice 1.5s 1\ncapture 1.2s 2s\nview frame\n"
        r, out = played(self, "menu", script)
        self.assertEqual(r["captures"][0]["hud"]["score"], 50)
        self.assertTrue(r["captures"][0]["menu"]["open"])
        self.assertEqual(r["captures"][1]["hud"]["score"], 0)
        self.assertEqual(r["captures"][1]["hud"]["toast"], "Score reset")
        self.assertFalse((out / "panel-00036.png").exists())
        read_png(out / "frame-00036.png")

    def test_save_then_load(self) -> None:
        _, saved = played(self, "saved", "frames 3s\ndebug 0 1 70\nsave 1s\n")
        blob = saved / "save-00030.bin"
        r, _ = played(self, "loaded", f"frames 1s\nload {blob}\ncapture 0\n")
        self.assertEqual(r["script"]["load"], {"file": str(blob), "size": 8, "taken": True})
        self.assertEqual(r["captures"][0]["hud"]["score"], 70)

    def test_dimmed_rows(self) -> None:
        _, out = played(self, "dim", "frames 1\ndim 16\ncapture 0\n")
        w, _, panel = read_png(out / "panel-00000.png")
        even, odd = pixel(panel, w, 240, 240), pixel(panel, w, 240, 241)
        self.assertTrue(all(o < e for e, o in zip(even, odd) if e > 16), (even, odd))

    def test_warnings_and_allocations(self) -> None:
        r, _ = played(self, "faults", "frames 2s\nhold 0 end y=1\ndebug 0 3 31\n")
        kinds = {w["kind"]: w for w in r["warnings"]}
        for kind in ("hud_range", "hud_nan", "meter_name_unstable", "still_differs"):
            self.assertIn(kind, kinds)
        self.assertIn("Hud::meter is 1.5", kinds["hud_range"]["detail"])
        self.assertEqual(kinds["hud_range"]["count"], 60)
        self.assertEqual(kinds["meter_name_unstable"]["frame"], 1)
        self.assertIsNone(r["end"]["hud"]["night"])  # (not a number: null, and the report still parses)
        step = r["allocations"]["step"]
        self.assertGreater(step["first_second"]["count"], 0)
        self.assertGreater(step["rest"]["count"], 0)
        self.assertEqual(step["first_second"]["frames"][:3], [0, 1, 2])
        self.assertEqual(step["first_second"]["last"], 29)
        self.assertEqual(step["rest"]["last"], 59)
        self.assertEqual(r["allocations"]["render"]["rest"]["count"], 0)
        self.assertIsNone(r["allocations"]["render"]["rest"]["last"])

    def test_a_meter_name_on_hud_s_own_stack(self) -> None:
        r, out = played(self, "local_name", "frames 1s\nhold 0 end y=1\ndebug 0 3 64\ncapture 0.5s\n")
        (w,) = [w for w in r["warnings"] if w["kind"] == "hud_name_dangling"]
        self.assertEqual(w["frame"], 0)
        self.assertIn("Hud::meter_name", w["detail"])
        self.assertEqual(r["captures"][0]["hud"]["meter_name"], "?")  # (put right before anything read it)
        self.assertEqual(r["end"]["hud"]["meter_name"], "?")

    def test_a_long_inspect_is_said_to_be_cut(self) -> None:
        r, _ = played(self, "long_inspect", "frames 1s\ndebug 0 3 128\n")
        end = r["end"]
        self.assertTrue(end["inspect_cut"])
        self.assertEqual(len(end["inspect_text"]), 255)
        self.assertTrue(end["inspect_text"].endswith(" k28=1234 k29="))
        self.assertEqual(end["inspect"]["k28"], 1234)
        self.assertNotIn("k29", end["inspect"])  # (the word the cut ran into, which may be short, is left out)
        short, _ = played(self, "short_inspect", "frames 2\n")
        self.assertFalse(short["end"]["inspect_cut"])

    def test_where_the_first_late_allocation_came_from(self) -> None:
        r, _ = played(self, "alloc_where", "frames 2s\ndebug 0 3 8\n")
        where = r["allocations"]["step"]["rest"].get("where", [])
        if os.name != "posix":
            return  # (call stacks come from execinfo.h, where there is one)
        self.assertGreater(len(where), 2)
        for frame in where:
            self.assertTrue(frame["address"].startswith("0x"), frame)
            self.assertIn("module", frame)
        self.assertNotIn("where", r["allocations"]["render"]["rest"])  # (nothing allocated there)

    def test_a_crash_says_where(self) -> None:
        proc, _ = play("crash", "frames 3s\nhold 0 end y=1\ndebug 40 3 32\n")
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("crash: SIGSEGV in step() at frame 40", proc.stderr)

    def test_tallies_count_events_up_to_a_frame(self) -> None:
        r, _ = played(self, "tally", SMOKE + "tally 1s 3s 179\n")
        by = r["events"]["EV_PICKUP"]["by"]
        self.assertEqual(sorted(by, key=int), ["30", "90", "179"])
        self.assertLessEqual(by["30"], by["90"])
        self.assertEqual(by["179"], r["events"]["EV_PICKUP"]["count"])
        r, _ = played(self, "no_tally", "frames 1s\nhold 0 end y=1\n")
        self.assertTrue(all("by" not in e for e in r["events"].values()))

    def test_the_whole_seed_range(self) -> None:
        r, _ = played(self, "seed_max", "seed 4294967295\nframes 2\n")
        self.assertEqual(r["script"]["seed"], 4294967295)
        proc, _ = play("seed_over", "seed 4294967296\nframes 2\n")
        self.assertEqual(proc.returncode, 2)
        proc, _ = play("seed_huge", "seed 99999999999999999999999\nframes 2\n")
        self.assertEqual(proc.returncode, 2)

    def test_a_hash_inside_a_path_isn_t_a_comment(self) -> None:
        _, saved = played(self, "saved_hash", "frames 2s\ndebug 0 1 70\nsave 1s\n")
        folder = WORK / "with#hash"
        folder.mkdir(exist_ok=True)
        blob = folder / "save.bin"
        shutil.copy(saved / "save-00030.bin", blob)
        r, _ = played(self, "loaded_hash", f"frames 1s\nload {blob}  # the save\ncapture 0\n")
        self.assertEqual(r["script"]["load"]["file"], str(blob))
        self.assertEqual(r["captures"][0]["hud"]["score"], 70)

    def test_dt(self) -> None:
        script = "seed 7\nframes 2s\nhold 0 end y=1\ncapture end\n"
        r30, a = played(self, "dt_30", script)
        r15, b = played(self, "dt_15", script + "dt 0.0666667\n")
        self.assertAlmostEqual(r30["script"]["dt"], 1 / 30, places=6)
        self.assertAlmostEqual(r15["script"]["dt"], 1 / 15, places=6)
        self.assertEqual(r15["frames_run"], 60)  # (frames stay counted at 30 a second)
        self.assertNotEqual(hashes(a)[30:], hashes(b)[30:])  # (twice the time a step: further down the field)
        rj, c = played(self, "dt_jitter", script + "dt jitter\n")
        self.assertEqual(rj["script"]["dt"], "jitter")
        self.assertNotEqual(hashes(a), hashes(c))
        _, d = played(self, "dt_jitter_again", script + "dt jitter\n")
        self.assertEqual(hashes(c), hashes(d))  # (the same uneven times each run)
        self.assertEqual(rj["warnings"], [])

    def test_stack_measured(self) -> None:
        r, out = played(self, "stack", SMOKE + "stack measure\n")
        st = r["stack"]
        if os.name != "posix":
            self.assertFalse(st["measured"])
            return
        self.assertTrue(st["measured"])
        for call in ("step", "render"):
            self.assertGreater(st[call]["peak"], 0)
            self.assertLess(st[call]["peak"], 24 * 1024)  # (the fixture is no deep game)
            self.assertLess(st[call]["peak"], st["size"])
        _, plain = played(self, "stack_plain", SMOKE)
        self.assertEqual(hashes(out), hashes(plain))  # (the same game, on another thread)
        r, _ = played(self, "stack_off", "frames 2\n")
        self.assertFalse(r["stack"]["measured"])

    def test_default_captures(self) -> None:
        r, out = played(self, "defaults", "frames 100\n")
        self.assertEqual([c["frame"] for c in r["captures"]], [0, 25, 50, 75, 99])
        self.assertTrue((out / "panel-00099.png").exists())

    def test_bad_scripts(self) -> None:
        cases = (
            ("seed 1\nfly 3\n", "line 2: unknown instruction"),
            ("hold 0 10 x=2\n", "line 1: hold"),
            ("hold 0 10 weave=11\n", "line 1: hold"),
            ("hold 0 10 x=0.5 weave=1.2\n", "line 1: hold: x and weave both set x"),
            ("frames 10\ntap 20 5 5\n", "line 2: frame 20 is after the run"),
            ("tap 0 300 5\n", "line 1: expected tap"),
            ("frames 10\ncapture 12\n", "capture at frame 12"),
            ("mode fast\n", "line 1: mode is play, demo or bot"),
            ("dt 0\n", "line 1: dt takes seconds"),
            ("dt 2\n", "line 1: dt takes seconds"),
            ("stack 24k\n", "line 1: stack takes measure"),
        )
        for script, words in cases:
            proc, _ = play("bad", script)
            self.assertEqual(proc.returncode, 2, script)
            self.assertIn(words, proc.stderr, script)

    def test_missing_save_and_usage(self) -> None:
        proc, _ = play("missing", "load /nonexistent/save.bin\n")
        self.assertEqual(proc.returncode, 1)
        self.assertIn("can't read the save", proc.stderr)
        proc = subprocess.run([RUN], capture_output=True, text=True)
        self.assertEqual(proc.returncode, 2)
        self.assertIn("usage", proc.stderr)

    def test_info(self) -> None:
        proc = subprocess.run([RUN, "--info"], capture_output=True, text=True, check=True)
        info = json.loads(proc.stdout)
        self.assertEqual((info["id"], info["title"], info["target"]), ("fixture", "Fixture Field", "fixture"))
        self.assertEqual((info["frame_w"], info["frame_h"], info["fps"]), (W, H, 30))


def main() -> None:
    """Takes fixture_run's path and a work directory, then runs the tests."""
    global RUN, WORK
    if len(sys.argv) < 3:
        sys.exit("usage: test_runner.py <fixture_run> <work directory> [unittest arguments]")
    RUN, WORK = os.path.abspath(sys.argv[1]), Path(sys.argv[2]).resolve()
    WORK.mkdir(parents=True, exist_ok=True)
    unittest.main(argv=[sys.argv[0], *sys.argv[3:]], verbosity=1)


if __name__ == "__main__":
    main()
