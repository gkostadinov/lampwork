# SPDX-License-Identifier: Apache-2.0
"""Finding a game project (lampwork.json) and the Lampwork checkout it builds against; lampwork new's naming."""

import json
import os
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from lampwork import new, project
from lampwork.util import CHECKOUT, UsageError


def write_project(root: Path, **fields) -> Path:
    data = {"lampwork_project": 1, "id": "marble", "title": "Marble Hill", "sources": ["game/marble.cpp"]}
    data.update(fields)
    (root / "game").mkdir(parents=True, exist_ok=True)
    (root / "game" / "marble.cpp").write_text("// a game\n", encoding="utf-8")
    (root / project.PROJECT_FILE).write_text(json.dumps(data), encoding="utf-8")
    return root


class Discover(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = Path(self.tmp.name).resolve()
        self.env = mock.patch.dict(os.environ)
        self.env.start()
        os.environ.pop("LAMPWORK_DIR", None)

    def tearDown(self):
        self.env.stop()
        self.tmp.cleanup()

    def test_walks_up_to_the_nearest_project(self):
        root = write_project(self.base / "marble")
        deep = root / "game" / "levels"
        deep.mkdir()
        self.assertEqual(project.find_root(deep), root)
        self.assertEqual(project.find_root(root / "game" / "marble.cpp"), root)
        self.assertIsNone(project.find_root(self.base))
        p = project.discover(str(deep))
        self.assertEqual((p.root, p.id, p.title, p.sources), (root, "marble", "Marble Hill", ["game/marble.cpp"]))
        self.assertEqual(p.lampwork_dir, CHECKOUT)
        self.assertEqual(p.build_dir("desktop"), root / "build" / "desktop")
        self.assertEqual(p.runs_dir, root / "runs")

    def test_the_nearest_wins(self):
        outer = write_project(self.base / "outer", id="outer")
        inner = write_project(outer / "inner", id="inner")
        self.assertEqual(project.discover(str(inner / "game")).id, "inner")

    def test_no_project(self):
        with self.assertRaises(UsageError) as e:
            project.discover(str(self.base))
        self.assertIn("lampwork new", str(e.exception))
        with self.assertRaises(UsageError) as e:
            project.discover(str(self.base / "nowhere"))
        self.assertIn("no such folder", str(e.exception))

    def test_the_checkout(self):
        root = write_project(self.base / "marble", lampwork_dir=str(CHECKOUT))
        self.assertEqual(project.load(root).lampwork_dir, CHECKOUT)
        # LAMPWORK_DIR wins over the recorded path
        root = write_project(self.base / "other", lampwork_dir=str(self.base / "gone"))
        with self.assertRaises(UsageError) as e:
            project.load(root)
        self.assertIn("LAMPWORK_DIR", str(e.exception))
        os.environ["LAMPWORK_DIR"] = str(CHECKOUT)
        self.assertEqual(project.load(root).lampwork_dir, CHECKOUT)

    def test_bad_project_files_say_what_to_fix(self):
        cases = [
            ({"lampwork_project": 2}, '"lampwork_project" must be 1'),
            ({"id": "Bad-Id"}, "isn't a game id"),
            ({"id": 3}, '"id" must be a string'),
            ({"title": ""}, "empty"),
            ({"title": 'Say "hi"'}, "quotes"),
            ({"title": "x" * 40}, "at most 32"),
            ({"sources": []}, '"sources" must list'),
            ({"sources": ["../outside.cpp"]}, "inside the project"),
            ({"sources": ["game/missing.cpp"]}, "doesn't exist"),
            ({"lampwork_dir": 5}, '"lampwork_dir" must be a path'),
        ]
        for fields, words in cases:
            with self.subTest(fields=fields):
                root = write_project(self.base / "p", **fields)
                with self.assertRaises(UsageError) as e:
                    project.load(root)
                self.assertIn(words, str(e.exception))
                self.assertIn(project.PROJECT_FILE, str(e.exception))

    def test_bad_json(self):
        root = self.base / "p"
        root.mkdir()
        (root / project.PROJECT_FILE).write_text('{"id": 3', encoding="utf-8")
        with self.assertRaises(UsageError) as e:
            project.discover(str(root))
        self.assertIn("isn't valid JSON: line 1", str(e.exception))


class Ids(unittest.TestCase):
    def test_check_id(self):
        for good in ("ab", "marble_hill", "a1", "x" * 24):
            self.assertIsNone(project.check_id(good), good)
        for bad in ("a", "1abc", "Marble", "marble-hill", "x" * 25, "", "_ab", "ab cd", "marble\n", None):
            self.assertIsNotNone(project.check_id(bad), bad)
        self.assertIn('"marble\\n"', project.check_id("marble\n"))  # (shown as JSON: the newline visible)

    def test_names_made_from_a_folder(self):
        self.assertEqual(new.default_id(Path("Marble-Hill 2")), "marble_hill_2")
        self.assertEqual(new.default_id(Path("3d-thing")), "game_3d_thing")
        self.assertEqual(new.default_title(Path("marble-hill")), "Marble Hill")
        self.assertEqual(new.class_name("marble_hill"), "MarbleHillGame")
        self.assertEqual(new.class_name("space_game"), "SpaceGame")


class New(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = Path(self.tmp.name).resolve()

    def tearDown(self):
        self.tmp.cleanup()

    def test_writes_a_project_that_loads(self):
        r = new.new(str(self.base / "Lantern Lake"), name="Lantern Lake")
        root = Path(r["dir"])
        self.assertEqual((r["id"], r["class"]), ("lantern_lake", "LanternLakeGame"))
        for f in (
            "lampwork.json",
            "CMakeLists.txt",
            "game/lantern_lake.cpp",
            "scenarios/smoke.json",
            "scenarios/idle.json",
            "AGENTS.md",
            "README.md",
            ".gitignore",
            ".mcp.json",
        ):
            self.assertIn(f, r["files"])
            self.assertTrue((root / f).is_file(), f)
        p = project.load(root)
        self.assertEqual((p.id, p.title, p.sources), ("lantern_lake", "Lantern Lake", ["game/lantern_lake.cpp"]))
        game = (root / "game" / "lantern_lake.cpp").read_text(encoding="utf-8")
        self.assertIn('LAMPWORK_GAME(LanternLakeGame, "lantern_lake", "Lantern Lake");', game)
        for leftover in ("template_id", "TemplateGame", "Template Title", "@LAMPWORK_DIR@"):
            for f in r["files"]:
                self.assertNotIn(leftover, (root / f).read_text(encoding="utf-8"), f)
        mcp = json.loads((root / ".mcp.json").read_text(encoding="utf-8"))
        self.assertEqual(mcp["mcpServers"]["lampwork"]["args"][-1], "mcp")
        ignored = (root / ".gitignore").read_text(encoding="utf-8")
        self.assertIn("runs/", ignored)
        self.assertIn(".mcp.json", ignored)  # (the one file that names this machine's folders)
        # nothing else names this machine's folders: the checkout is recorded relative to the project
        recorded = json.loads((root / "lampwork.json").read_text(encoding="utf-8"))["lampwork_dir"]
        self.assertFalse(Path(recorded).is_absolute(), recorded)
        self.assertEqual((root / recorded).resolve(), CHECKOUT.resolve())
        for f in r["files"]:
            if f != ".mcp.json":
                # (the relative path itself may end in the checkout's absolute path when it climbs to the root)
                text = (root / f).read_text(encoding="utf-8").replace(recorded, "")
                self.assertNotIn(str(CHECKOUT.resolve()), text, f)
        self.assertNotIn("boat on a lake at dusk", (root / "README.md").read_text(encoding="utf-8"))
        self.assertIn("(write this)", (root / "README.md").read_text(encoding="utf-8"))

    def test_refusals(self):
        full = self.base / "full"
        full.mkdir()
        (full / "x.txt").write_text("x", encoding="utf-8")
        cases = [
            (dict(folder=str(full)), "isn't empty"),
            (dict(folder=str(full / "x.txt")), "is a file"),
            (dict(folder=str(CHECKOUT / "games" / "inside")), "inside the Lampwork checkout"),
            (dict(folder=str(self.base / "aa"), game_id="A!"), "isn't a game id"),
            (dict(folder=str(self.base / "x")), "pass --id"),
            (dict(folder=str(self.base / "bb"), name='"quoted"'), "--name"),
            (dict(folder=str(self.base / "cc"), template="fancy"), 'no template "fancy"'),
            (dict(folder=str(self.base / "typo" / "game")), "typo doesn't exist"),
        ]
        for kwargs, words in cases:
            with self.subTest(kwargs=kwargs), self.assertRaises(UsageError) as e:
                new.new(**kwargs)
            self.assertIn(words, str(e.exception))
        self.assertFalse((CHECKOUT / "games").exists())
        self.assertFalse((self.base / "typo").exists())
        self.assertEqual(sorted(p.name for p in full.iterdir()), ["x.txt"])

    def test_the_minimal_template_is_listed(self):
        self.assertIn("minimal", new.templates())
        self.assertIn("boat", new.templates()["minimal"])

    def test_a_relative_checkout_is_read_from_the_project(self):
        root = self.base / "games" / "marble"
        root.mkdir(parents=True)
        recorded = new.recorded_checkout(CHECKOUT, root)
        write_project(root, lampwork_dir=recorded)
        with mock.patch.dict(os.environ):
            os.environ.pop("LAMPWORK_DIR", None)
            cwd = os.getcwd()
            try:
                os.chdir(self.base)  # (not the project: the path is the project's, not the working folder's)
                self.assertEqual(project.load(root).lampwork_dir, CHECKOUT.resolve())
            finally:
                os.chdir(cwd)


if __name__ == "__main__":
    unittest.main()
