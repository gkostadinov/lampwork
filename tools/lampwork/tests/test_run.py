# SPDX-License-Identifier: Apache-2.0
"""A run's folder, its crash report, where an allocation came from, and the source scan for what makes runs differ
(no build: the runner's own output is made up)."""

import tempfile
import unittest
from pathlib import Path

from lampwork import checks, mcp_tools, run
from lampwork.util import UsageError


class Folder(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def test_new_empty_and_earlier_runs(self):
        fresh = self.base / "a" / "b"
        run.prepare(fresh, "a/b")
        self.assertTrue(fresh.is_dir())
        (fresh / "script.txt").write_text("# smoke: written by lampwork run from scenarios/smoke.json\n")
        (fresh / "report.json").write_text("{}")
        (fresh / "frame-00030.png").write_text("")
        (fresh / "notes.md").write_text("mine")
        run.prepare(fresh, "a/b")
        self.assertEqual(sorted(p.name for p in fresh.iterdir()), ["notes.md"])  # (only the run's files go)

    def test_other_folders_are_refused(self):
        theirs = self.base / "docs"
        theirs.mkdir()
        (theirs / "report.json").write_text('{"mine": true}')
        with self.assertRaises(UsageError) as e:
            run.prepare(theirs, "docs")
        self.assertIn("didn't write", str(e.exception))
        self.assertEqual((theirs / "report.json").read_text(), '{"mine": true}')
        a_file = self.base / "out.txt"
        a_file.write_text("x")
        with self.assertRaises(UsageError) as e:
            run.prepare(a_file, "out.txt")
        self.assertIn("is a file", str(e.exception))


class Crash(unittest.TestCase):
    def test_the_runner_says_where(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            (out / "frames.txt").write_text("a\n" * 30)
            c = run._crash(-11, "crash: SIGSEGV in step() at frame 61\n", out, [])
            self.assertEqual((c["how"], c["in"], c["frame"], c["demo"]), ("SIGSEGV", "step()", 61, False))
            self.assertEqual(c["frames_done"], 61)
            self.assertEqual(run.crashed(c), "crashed (SIGSEGV) in step() at frame 61")
            c = run._crash(-6, "crash: SIGABRT in render() at frame 12 of the title demo\n", out, [])
            self.assertEqual(run.crashed(c), "crashed (SIGABRT) in render() at frame 12 of the title demo")
            self.assertEqual(c["frames_done"], 30)  # (the demo's frames aren't the run's)
            c = run._crash(-11, "", out, [])
            self.assertEqual(run.crashed(c), "crashed (SIGSEGV) after at least 30 frames")


class AllocationSite(unittest.TestCase):
    def test_the_game_s_frame_is_found(self):
        exe = "/no/such/game_run"
        stack = [
            {"address": "0x10", "base": "0x0", "module": exe, "symbol": "_ZN8lampwork6runner10call_stackEPPvi"},
            {"address": "0x20", "base": "0x0", "module": exe, "symbol": "_Znwm"},
            {"address": "0x28", "base": "0x0", "module": "/usr/lib/libc++.1.dylib", "symbol": "_ZNSt3__16vector"},
            {"address": "0x30", "base": "0x0", "module": exe, "symbol": "_ZN6Marble4stepEf"},
        ]
        site = run.allocation_site({"where": stack})  # (demangled when c++filt is there)
        self.assertIn(site, ("_ZN6Marble4stepEf", "Marble::step(float)"))
        self.assertIsNone(run.allocation_site({"where": []}))

    def test_symbolizers_output(self):
        self.assertEqual(
            run._from_atos("MarbleGame::step(float, lampwork::Input const&) (in marble_run) (marble.cpp:141)"),
            "MarbleGame::step(float, lampwork::Input const&) at marble.cpp:141",
        )
        self.assertEqual(run._from_atos("0x0000000100003f00 (in marble_run)"), "")
        self.assertEqual(
            run._from_addr2line("MarbleGame::step(float)", "/src/game/marble.cpp:141 (discriminator 2)"),
            "MarbleGame::step(float) at marble.cpp:141",
        )
        self.assertEqual(run._from_addr2line("??", "??:0"), "")


class NotSeeded(unittest.TestCase):
    def scan(self, code: str):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "game").mkdir()
            (root / "game" / "g.cpp").write_text(code, encoding="utf-8")

            class P:
                pass

            p = P()
            p.root, p.sources = root, ["game/g.cpp"]
            c = checks.Checker.__new__(checks.Checker)
            c.project, c.root = p, root
            return c._not_seeded()

    def test_what_makes_runs_differ(self):
        self.assertEqual(self.scan("int a;\nvoid f() { x += rand() % 3; }\n"), "game/g.cpp:2: rand()")
        self.assertEqual(self.scan("auto t = std::chrono::steady_clock::now();"), "game/g.cpp:1: std::chrono")
        self.assertEqual(self.scan("long t = time(nullptr);"), "game/g.cpp:1: time()")
        self.assertEqual(self.scan("std::random_device rd;"), "game/g.cpp:1: std::random_device")

    def test_what_doesn_t(self):
        for fine in (
            "// rand() would do, but\nint a = rng_.range(3);",
            'const char *s = "time(0)";',
            "float t = time_;\nfloat d = cfg.time(2);\nfloat e = my_rand(1);",
            "void step(float dt) { time_ += dt; }",
        ):
            self.assertIsNone(self.scan(fine), fine)


def drawn(p50: float, p95: float, worst: float, over: int = 0, ranges=(), kind: str = "fill_poly") -> dict:
    """A report's draw section, as the runner writes it."""
    return {
        "counted": True,
        "counters": {"polys": {"p50": 900, "p95": 1200, "max": 1300}},
        "board_ms": {"p50": p50, "p95": p95, "max": worst, "mean": p50},
        "board": {
            "budget_ms": 33,
            "us_per_draw": 18.3,
            "us_per_pixel": 0.041,
            "over": over,
            "over_ranges": [list(r) for r in ranges],
            "worst_frame": 40,
            "dominant": {"kind": kind, "counters": "polys, poly_px", "ms": 30.5, "share": 0.8},
        },
    }


class BoardBudget(unittest.TestCase):
    """lampwork check's board_budget: a warning, never a failure, naming what weighs most and the frames."""

    def check(self, **draws):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "scenarios").mkdir()

            class P:
                pass

            p = P()
            p.root, p.scenarios_dir = root, root / "scenarios"
            c = checks.Checker.__new__(checks.Checker)
            c.project, c.root, c.plans, c.played = p, root, {}, {}
            for name, draw in draws.items():
                report = {"draw": draw}
                c.played[name] = run.Played(root / name, root / "s.txt", report, 0, "", ["run", name])
                if name.startswith("scenario-"):
                    c.plans[name] = type("Plan", (), {"source": f"scenarios/{name[9:]}.json"})()
            return c.board_budget()

    def test_under_the_budget(self):
        r = self.check(smoke=drawn(20, 24.4, 25), demo=drawn(18, 21, 22))
        self.assertTrue(r["ok"])
        self.assertFalse(r.get("warning"))
        self.assertIn("the smoke scenario 24.4 ms, the title demo 21.0 ms", r["detail"])
        self.assertIn("examples/esp32/bench", r["detail"])

    def test_over_it_warns(self):
        r = self.check(
            smoke=drawn(20, 24, 25),
            demo=drawn(30, 36.5, 41, over=70, ranges=((30, 95), (120, 120)), kind="puffs"),
            **{"scenario-climb": drawn(31, 34, 35, over=12, ranges=((10, 21),))},
        )
        self.assertTrue(r["ok"])
        self.assertTrue(r["warning"])
        self.assertIn("the title demo: p95 36.5 ms (max 41.0 at frame 40) against 33 ms, most from puffs", r["detail"])
        self.assertIn("frames 30-95 and 120 (70 over, 3 more after)", r["detail"])
        self.assertIn("scenarios/climb.json: p95 34.0 ms", r["detail"])
        self.assertIn("frames 10-21 (12 over)", r["detail"])
        self.assertIn("fewer or smaller puffs", r["detail"])  # (the worst run's)
        self.assertEqual(r["repro"], "run demo")
        self.assertNotIn("the smoke scenario", r["detail"])

    def test_not_counted(self):
        r = self.check(smoke={"counted": False})
        self.assertTrue(r["ok"] and r["skipped"])
        self.assertIn("LAMPWORK_STATS", r["detail"])

    def test_shown_with_a_run(self):
        r = {
            "board": {"ms_p50": 20.0, "ms_p95": 34.25, "ms_max": 40.0, "budget_ms": 33, "over": 9, "dominant": "sky"},
            "over": {"over": False},
            "run_id": "smoke",
            "frames_run": 300,
            "seconds_run": 10,
            "score": 0,
            "hud": {},
            "events": {},
            "expect": [],
            "warnings": [],
            "sheet": "s.png",
            "report": "r.json",
        }
        text = run.format_result(r)
        self.assertIn("board estimate: p95 34.2 ms of 33 (p50 20.0, max 40.0, 9 frames over), most from sky", text)
        warned = dict(self.check(demo=drawn(30, 36, 41, 3, ((1, 3),))), name="board_budget")
        result = {"checks": [warned], "ok": True, "passed": 1, "failed": 0, "warnings": 1, "seconds": 1.0}
        lines = checks.format_result(result).splitlines()
        self.assertTrue(lines[0].startswith("warn board_budget  frames estimated over a board's budget"))
        self.assertEqual(lines[1].strip(), "again: run demo")
        self.assertEqual(lines[-1], "check: 1 of 1 passed, all passed, 1 warning (1.0 s)")

    def test_the_mcp_summary_gives_the_numbers(self):
        under = dict(self.check(smoke=drawn(20, 24.4, 25)), name="board_budget")
        result = {"checks": [under], "ok": True, "full": False, "seconds": 1.0}
        text = mcp_tools.summary_check(result, None)
        self.assertIn("board_budget: p95 estimates under a board's 33 ms: the smoke scenario 24.4 ms", text)

    def test_less_sky_means_set_cover(self):
        r = self.check(smoke=drawn(30, 36, 41, 3, ((1, 3),), kind="sky"))
        self.assertIn("Sky::set_cover()", r["detail"])
        self.assertNotIn("draw the land first", r["detail"])


class NoPlayAlloc(unittest.TestCase):
    """lampwork check's no_play_alloc: allocations after the first second fail late in the run, warn early in it."""

    def check(self, rest: dict) -> dict:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            c = checks.Checker.__new__(checks.Checker)
            c.root, c.plans = root, {}
            none = {"first_second": {"count": 0}, "rest": {"count": 0}}
            report = {
                "frames_run": 1800,
                "allocations": {"counted": True, "step": {**none, "rest": rest}, "render": none},
            }
            c.played = {"long": run.Played(root / "long", root / "s.txt", report, 0, "", ["run", "long"])}
            return c.no_play_alloc()

    def test_early_ones_warn(self):
        r = self.check({"count": 20, "bytes": 640, "frames": [30, 60, 90, 120, 150], "last": 870})
        self.assertTrue(r["ok"])
        self.assertTrue(r["warning"])
        self.assertIn("allowed, but better without", r["detail"])
        self.assertIn("step() allocated 20 times between 1 s and 30 s", r["detail"])

    def test_none_is_a_clean_pass(self):
        r = self.check({"count": 0, "frames": [], "last": None})
        self.assertTrue(r["ok"])
        self.assertNotIn("warning", r)


if __name__ == "__main__":
    unittest.main()
