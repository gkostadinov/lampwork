# SPDX-License-Identifier: Apache-2.0
"""A run's folder, its crash report, where an allocation came from, and the source scan for what makes runs differ
(no build: the runner's own output is made up)."""

import tempfile
import unittest
from pathlib import Path

from lampwork import checks, run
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


if __name__ == "__main__":
    unittest.main()
