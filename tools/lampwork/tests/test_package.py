# SPDX-License-Identifier: Apache-2.0
"""The lampwork package an install makes (pyproject.toml): that it carries every file a game's build and the docs
read, how an installed lampwork finds those files and what it records in a project, and how it tells a command that
lasts from one in uv's cache. Nothing is built or installed here: CI's install job does that."""

import glob
import importlib.util
import json
import os
import re
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Dict, List
from unittest import mock

from lampwork import VERSION, board, mcp_setup, mcp_tools, new, project, util
from lampwork.util import CHECKOUT

PYPROJECT = CHECKOUT / "pyproject.toml"
# What a game's desktop or board build compiles, and what lampwork docs and the MCP resources read: these must all
# be in the package (each a folder walked, less the folders a build never reads).
NEEDED = ("components/lampwork", "components/lampwork_esp32", "boards", "tools/runner", "cmake")
NOT_NEEDED = {"test_apps", "tests", "build", "managed_components", "__pycache__"}


def package_data() -> Dict[str, List[str]]:
    """pyproject.toml's [tool.setuptools.package-data]: package: globs (read without tomllib, which 3.9 lacks)."""
    text = PYPROJECT.read_text(encoding="utf-8")
    section = re.search(r"^\[tool\.setuptools\.package-data\]\n(.*?)(?=^\[|\Z)", text, re.S | re.M).group(1)
    out: Dict[str, List[str]] = {}
    for key, body in re.findall(r'^"?([\w.]+)"?\s*=\s*\[(.*?)\]', section, re.S | re.M):
        out[key] = re.findall(r'"([^"]+)"', body)
    return out


def shipped(folder: Path, patterns: List[str]) -> set:
    """The files the globs pick in folder, as setuptools picks them (glob's rules: * skips dot files)."""
    found = set()
    for pattern in patterns:
        for f in glob.glob(os.path.join(str(folder), pattern)):
            if os.path.isfile(f):
                found.add(Path(f).relative_to(folder).as_posix())
    return found


class Contents(unittest.TestCase):
    def setUp(self):
        if not PYPROJECT.is_file():
            self.skipTest("an installed lampwork: no pyproject.toml")
        self.data = package_data()

    def test_the_engines_sources_and_docs_are_carried(self):
        have = shipped(CHECKOUT, self.data["lampwork._tree"])
        want = {"CMakeLists.txt", "LICENSE", "NOTICE", "README.md", "AGENTS.md"}
        want |= {p.relative_to(CHECKOUT).as_posix() for p in (CHECKOUT / "docs").glob("*.md")}
        for top in NEEDED:
            for root, dirs, files in os.walk(CHECKOUT / top):
                dirs[:] = [d for d in dirs if d not in NOT_NEEDED and not d.startswith(("build", "."))]
                if Path(root) == CHECKOUT / "boards":
                    continue  # (boards/README.md is about the folder; each board's glue is below it)
                want |= {(Path(root) / f).relative_to(CHECKOUT).as_posix() for f in files if not f.startswith(".")}
        self.assertEqual(sorted(want - have), [], "files a build or the docs need that the package would leave out")
        self.assertFalse([f for f in have if "/test_apps/" in f or "/tests/" in f], "no test apps or tests")
        self.assertTrue(util.is_checkout(CHECKOUT) and {"components/lampwork/lampwork.h"} <= have)

    def test_the_templates_are_carried_dot_files_too(self):
        templates = CHECKOUT / "tools" / "lampwork"
        have = shipped(templates, self.data["lampwork"])
        want = {p.relative_to(templates).as_posix() for p in (templates / "templates").rglob("*") if p.is_file()}
        want = {f for f in want if "__pycache__" not in f}
        self.assertEqual(sorted(want - have), [])
        self.assertIn("templates/minimal/.gitignore", have)

    def test_the_version_and_the_command(self):
        text = PYPROJECT.read_text(encoding="utf-8")
        self.assertIn('version = { attr = "lampwork.VERSION" }', text)  # (one version, in lampwork/__init__.py)
        cmake = (CHECKOUT / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn(f"project(lampwork VERSION {VERSION} ", cmake)
        self.assertIn('lampwork = "lampwork.__main__:main"', text)
        from lampwork import __main__ as entry

        self.assertTrue(callable(entry.main))
        self.assertIn('license = "Apache-2.0"', text)
        # a build in a checkout leaves its egg-info folder in tools/, which git must not pick up
        self.assertIn("*.egg-info/", (CHECKOUT / ".gitignore").read_text(encoding="utf-8").split("\n"))


class EditorConfigs(unittest.TestCase):
    """.cursor/mcp.json and .vscode/mcp.json start this checkout's server for an agent working in it, through the
    variable each editor documents for the folder it has open (there is no such variable for a root .mcp.json)."""

    def test_they_start_bin_lampwork(self):
        for name, key in ((".cursor/mcp.json", "mcpServers"), (".vscode/mcp.json", "servers")):
            path = CHECKOUT / name
            if not path.is_file():
                self.skipTest("an installed lampwork: no editor configs")
            server = json.loads(path.read_text(encoding="utf-8"))[key]["lampwork"]
            self.assertEqual((server["command"], server["args"]), ("${workspaceFolder}/bin/lampwork", ["mcp"]), name)
        ignored = (CHECKOUT / ".gitignore").read_text(encoding="utf-8").split("\n")
        self.assertIn("!.vscode/mcp.json", ignored)  # (git keeps it, though it ignores the rest of .vscode/)
        self.assertNotIn(".vscode/", ignored)


class Sources(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = Path(self.tmp.name).resolve()

    def tearDown(self):
        self.tmp.cleanup()

    def make_sources(self, folder: Path) -> None:
        (folder / "components" / "lampwork").mkdir(parents=True)
        (folder / "components" / "lampwork" / "lampwork.h").write_text("", encoding="utf-8")
        (folder / "cmake").mkdir()
        (folder / "cmake" / "LampworkGame.cmake").write_text("", encoding="utf-8")

    def test_a_checkout_or_the_packages_own_copy(self):
        repo = self.base / "lampwork"
        self.make_sources(repo)
        self.assertEqual(util.sources_of(repo / "tools" / "lampwork"), repo)
        package = self.base / "lib" / "python3.12" / "site-packages" / "lampwork"
        self.make_sources(package / "_tree")
        self.assertEqual(util.sources_of(package), package / "_tree")
        self.assertEqual((util.INSTALLED, util.CHECKOUT), (False, util.CLI.parents[1]))  # (these tests: a checkout)

    def test_a_command_in_uvs_cache_or_one_that_lasts(self):
        cache = self.base / "cache" / "uv"
        (cache / "archive-v0" / "abc" / "bin").mkdir(parents=True)
        (cache / "CACHEDIR.TAG").write_text("Signature: 8a477f597d28d172789f06886806bc55\n", encoding="utf-8")
        self.assertTrue(util.in_cache(cache / "archive-v0" / "abc" / "bin" / "lampwork"))
        tool = self.base / "share" / "uv" / "tools" / "lampwork"  # (a uv tool install: uv marks the environment)
        (tool / "bin").mkdir(parents=True)
        (tool / "CACHEDIR.TAG").write_text("Signature: 8a477f597d28d172789f06886806bc55\n", encoding="utf-8")
        self.assertFalse(util.in_cache(tool / "bin" / "lampwork"))
        self.assertFalse(util.in_cache(self.base / "usr" / "local" / "bin" / "lampwork"))
        with mock.patch("shutil.which", return_value=str(cache / "archive-v0" / "abc" / "bin" / "lampwork")):
            self.assertIsNone(util.installed_command())
        with mock.patch("shutil.which", return_value=str(tool / "bin" / "lampwork")):
            self.assertEqual(util.installed_command(), str(tool / "bin" / "lampwork"))

    def test_an_installed_lampworks_commands(self):
        with mock.patch.object(util, "INSTALLED", True):
            with mock.patch.object(util, "from_cache", return_value=False):
                self.assertEqual(util.cli_words("build"), [sys.executable, "-m", "lampwork", "build"])
            with mock.patch.object(util, "from_cache", return_value=True):  # (uvx: its Python can be emptied away)
                self.assertEqual(util.cli_words("build"), [*util.UVX, "build"])
        self.assertEqual(util.cli_words("build")[1:], [str(util.CLI), "build"])

    def test_run_from_uvs_cache(self):
        cache = self.base / "cache" / "uv"
        env = cache / "archive-v0" / "abc"
        (env / ("Scripts" if os.name == "nt" else "bin")).mkdir(parents=True)
        (cache / "CACHEDIR.TAG").write_text("Signature: 8a477f597d28d172789f06886806bc55\n", encoding="utf-8")
        python = mock.patch.multiple(sys, prefix=str(env), base_prefix=str(self.base / "python"))
        with python, mock.patch.object(util, "INSTALLED", True):
            self.assertTrue(util.from_cache())
        tool = self.base / "share" / "uv" / "tools" / "lampwork"
        with mock.patch.multiple(sys, prefix=str(tool), base_prefix=str(self.base / "python")):
            with mock.patch.object(util, "INSTALLED", True):
                self.assertFalse(util.from_cache())
        self.assertFalse(util.from_cache())  # (a checkout)


class ChildPath(unittest.TestCase):
    """uvx puts its environment's bin/ first on PATH: the programs lampwork starts (idf.py, whose #!/usr/bin/env
    python would find uvx's Python) and the PATH it prints for an app started from the desktop leave that folder
    out."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = Path(self.tmp.name).resolve()
        self.env = self.base / "cache" / "uv" / "archive-v0" / "abc"
        own = self.env / ("Scripts" if os.name == "nt" else "bin")
        own.mkdir(parents=True)
        self.others = [str(self.base / "espressif" / "python_env" / "bin"), "", str(self.base / "usr" / "bin")]
        self.path = os.pathsep.join([str(own), *self.others])

    def tearDown(self):
        self.tmp.cleanup()

    def test_uvxs_folder_is_left_out(self):
        python = mock.patch.multiple(sys, prefix=str(self.env), base_prefix=str(self.base / "python"))
        with python, mock.patch.object(util, "INSTALLED", True), mock.patch.dict(os.environ, {"PATH": self.path}):
            self.assertEqual(util.child_path(), os.pathsep.join(self.others))
            self.assertEqual(board.idf_env()["PATH"], os.pathsep.join(self.others))
            by = {c.id: c for c in mcp_setup.clients(mcp_setup.Server("uvx", ["mcp"], "uvx"))}
            desktop = json.loads(by["claude-desktop"].config)["mcpServers"]["lampwork"]
            self.assertEqual(desktop["env"]["PATH"], os.pathsep.join(self.others))

    def test_a_checkout_or_a_pythons_own_folders_keep_path(self):
        with mock.patch.multiple(sys, prefix=str(self.env), base_prefix=str(self.base / "python")):
            self.assertEqual(util.child_path(self.path), self.path)  # (a checkout: INSTALLED is false)
        with mock.patch.multiple(sys, prefix=str(self.env), base_prefix=str(self.env)):
            with mock.patch.object(util, "INSTALLED", True):  # (pip install into a Python: no environment of its own)
                self.assertEqual(util.child_path(self.path), self.path)


class InstalledNew(unittest.TestCase):
    """lampwork new from an installed lampwork: no checkout recorded, and a .mcp.json only for a command that lasts."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = Path(self.tmp.name).resolve()

    def tearDown(self):
        self.tmp.cleanup()

    def test_run_by_uvx(self):
        uvx = mock.patch.object(util, "from_cache", return_value=True)
        with uvx, mock.patch.object(util, "INSTALLED", True), mock.patch("shutil.which", return_value=None):
            r = new.new(str(self.base / "hill"), installed=True)
            typed = new.typed_next(r, installed=True)
        root = Path(r["dir"])
        recorded = json.loads((root / "lampwork.json").read_text(encoding="utf-8"))
        self.assertNotIn("lampwork_dir", recorded)
        self.assertNotIn(".mcp.json", r["files"])
        self.assertFalse((root / ".mcp.json").exists())
        self.assertIn("uv's cache", r["note"])
        self.assertIn("lampwork mcp --setup", r["note"])
        self.assertIn(r["note"], new.format_result(r))
        self.assertIsNone(typed)
        # the next steps start it again through uvx, not from the folder in uv's cache that can be emptied
        self.assertEqual(r["next"][0], util.command_line([*util.UVX, "build", "--project", r["dir"]]))
        self.assertIn("No .mcp.json: this lampwork runs from uv's cache", mcp_tools.summary_new(r, None))
        # it builds against the sources of whichever lampwork runs it (here this checkout), with no warning
        with mock.patch.dict(os.environ, {}, clear=False):
            os.environ.pop("LAMPWORK_DIR", None)
            self.assertEqual(project.load(root).lampwork_dir, CHECKOUT)

    def test_with_a_lasting_command(self):
        command = str(self.base / "bin" / "lampwork")
        with mock.patch.object(util, "INSTALLED", True), mock.patch("shutil.which", return_value=command):
            r = new.new(str(self.base / "hill"), installed=True)
            typed = new.typed_next(r, installed=True)
        mcp = json.loads((Path(r["dir"]) / ".mcp.json").read_text(encoding="utf-8"))
        self.assertEqual(mcp["mcpServers"]["lampwork"], {"command": command, "args": ["mcp"]})
        self.assertNotIn("note", r)
        self.assertEqual(typed[1:], ["lampwork build", "lampwork run smoke", "lampwork check"])


class PypiReadme(unittest.TestCase):
    """tools/ci/pypi_readme.py, which the publish workflow runs on README.md before it builds the package: on PyPI,
    away from the repository, each link and picture must be absolute, and nothing GitHub alone draws may be left."""

    def setUp(self):
        script = CHECKOUT / "tools" / "ci" / "pypi_readme.py"
        if not script.is_file():
            self.skipTest("an installed lampwork: no tools/ci")
        spec = importlib.util.spec_from_file_location("pypi_readme", script)
        self.mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.mod)

    def test_the_readme_keeps_no_relative_link(self):
        text = self.mod.rewrite((CHECKOUT / "README.md").read_text(encoding="utf-8"), "v9.9.9")
        self.assertNotIn("```mermaid", text)
        self.assertNotIn("> [!", text)
        prose = re.sub(r"`[^`\n]+`", "", re.sub(r"^```.*?^```", "", text, flags=re.S | re.M))
        targets = re.findall(r"\]\(([^)\s]+)\)|(?:src|href)=\"([^\"]+)\"", prose)
        self.assertGreater(len(targets), 50)
        for target in (a or b for a, b in targets):
            self.assertRegex(target, r"^https://", target)
        self.assertIn("https://github.com/gkostadinov/lampwork/blob/v9.9.9/docs/mcp.md", text)
        self.assertIn("https://raw.githubusercontent.com/gkostadinov/lampwork/v9.9.9/docs/media/", text)

    def test_code_stays_as_it_is(self):
        before = (
            "See [`x.h`](x.h), `[](int i)` and ![a](m/a.png).\n> [!TIP]\n```cpp\nf([](int) {}); // [a](b.md)\n```\n"
        )
        after = (
            "See [`x.h`](https://github.com/gkostadinov/lampwork/blob/v1/x.h), `[](int i)` and "
            "![a](https://raw.githubusercontent.com/gkostadinov/lampwork/v1/m/a.png).\n> **Tip:**\n"
            "```cpp\nf([](int) {}); // [a](b.md)\n```\n"
        )
        self.assertEqual(self.mod.rewrite(before, "v1"), after)


if __name__ == "__main__":
    unittest.main()
