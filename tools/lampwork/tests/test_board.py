# SPDX-License-Identifier: Apache-2.0
"""lampwork build --board: the ESP-IDF app it makes, the options it takes, and what it asks of ESP-IDF (here a
stand-in idf.py that records its calls: no ESP-IDF is needed, and nothing is compiled)."""

import contextlib
import io
import json
import os
import re
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from lampwork import board, cli, mcp_tools, new, project, schema_check
from lampwork.util import CHECKOUT, UsageError

# idf.py's steps that put a build on a chip or watch it: the board build never asks for any of them
FLASHING = {"flash", "app-flash", "monitor", "erase-flash", "erase_flash", "bootloader-flash", "partition-table-flash"}
VARIANTS = (("esp32s31", False), ("esp32s31", True), ("esp32p4", False), ("esp32s3", False))


def call(*argv):
    """Runs the command line: (exit status, stdout, stderr)."""
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        status = cli.main(list(argv))
    return status, out.getvalue(), err.getvalue()


def make_project(root: Path, game_id: str = "marble", extra: bool = False) -> project.Project:
    """A project that builds against this checkout (recorded relative, as lampwork new does)."""
    sources = ["game/marble.cpp"] + (["game/parts/level.cpp"] if extra else [])
    for s in sources:
        (root / s).parent.mkdir(parents=True, exist_ok=True)
        (root / s).write_text("// a game\n", encoding="utf-8")
    data = {
        "lampwork_project": 1,
        "id": game_id,
        "title": "Marble Hill",
        "sources": sources,
        "lampwork_dir": new.recorded_checkout(CHECKOUT, root),
    }
    (root / project.PROJECT_FILE).write_text(json.dumps(data), encoding="utf-8")
    return project.load(root)


class Case(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = Path(self.tmp.name).resolve()
        self.env = mock.patch.dict(os.environ)
        self.env.start()
        os.environ.pop("LAMPWORK_DIR", None)
        self.root = self.base / "marble"
        self.root.mkdir()
        self.project = make_project(self.root)
        self.no_idf = mock.patch.object(board, "find_idf", return_value=(None, "ESP-IDF isn't set up (a test)"))

    def tearDown(self):
        self.env.stop()
        self.tmp.cleanup()


class Targets(Case):
    def test_choose(self):
        self.assertEqual(board.choose(None, False).chip, "esp32s31")
        self.assertEqual(board.choose("ESP32P4", False).chip, "esp32p4")
        self.assertEqual(board.choose("esp32s31", True).chip, "esp32s31")
        for chip in ("esp32", "esp32c3", "esp32s2", "stm32"):
            with self.subTest(chip=chip), self.assertRaises(UsageError) as e:
                board.choose(chip, False)
            self.assertIn("esp32s31 (the ESP-Mosaico", str(e.exception))
            self.assertIn("no floating-point unit", str(e.exception))
        for chip in ("esp32p4", "esp32s3"):
            with self.subTest(chip=chip), self.assertRaises(UsageError) as e:
                board.choose(chip, True)
            self.assertIn("--target esp32s31 only", str(e.exception))

    def test_every_target_says_what_it_is(self):
        self.assertEqual(board.TARGETS["esp32s31"].board, "ESP-Mosaico")
        self.assertIn("never been compiled", board.TARGETS["esp32s3"].note)
        self.assertIn("Headless", board.TARGETS["esp32p4"].note)
        for t in board.TARGETS.values():
            if t.glue:
                self.assertTrue((CHECKOUT / "boards" / t.glue / "sdkconfig.defaults").is_file(), t.glue)
                self.assertIn(f"namespace lampwork::esp32::{t.space}", self.header(t.glue))

    def header(self, glue):
        return (CHECKOUT / "boards" / glue / "include" / f"{glue}.h").read_text(encoding="utf-8")

    def test_nvs_namespace(self):
        self.assertEqual(board.nvs_namespace("marble"), "lw_marble")
        self.assertEqual(board.nvs_namespace("a" * 12), "lw_" + "a" * 12)  # (15 characters: as it is)
        a, b = board.nvs_namespace("lighthouse_keeper"), board.nvs_namespace("lighthouse_keeper_2")
        self.assertNotEqual(a, b)  # (long ids that start alike keep their saves apart)
        for long in (a, b, board.nvs_namespace("a" * 24)):
            self.assertEqual((len(long), long[:3], long[10]), (15, "lw_", "_"))
        self.assertTrue(a.startswith("lw_lightho_"))
        self.assertEqual(board.nvs_namespace("lighthouse_keeper"), a)  # (the same each build)

    def test_idf_steps(self):
        t = board.TARGETS["esp32s31"]
        self.assertEqual(board.idf_words(t, "set-target"), ["--preview", "set-target", "esp32s31"])
        self.assertEqual(board.idf_words(board.TARGETS["esp32p4"], "build"), ["build"])
        for step in FLASHING:
            with self.assertRaises(ValueError):
                board.idf_words(t, step)


class App(Case):
    def files(self, chip, installer):
        t = board.choose(chip, installer)
        app = board.app_dir(self.project, t, installer)
        made = board.files(self.project, t, installer)
        board._write(app, made)
        return app, made

    def test_its_paths_lead_to_the_checkout_and_the_game(self):
        self.project = make_project(self.root, extra=True)
        for chip, installer in VARIANTS:
            with self.subTest(chip=chip, installer=installer):
                app, made = self.files(chip, installer)
                self.assertEqual(
                    app.relative_to(self.root).as_posix(), f"build/board/{chip}" + "-installer" * installer
                )
                self.assertLessEqual(set(board.CONFIGURES), set(made))
                for f in re.findall(r'"\$\{CMAKE_CURRENT_LIST_DIR\}/([^"]+)"', made["CMakeLists.txt"]):
                    self.assertTrue((app / f).is_file(), f)
                overrides = re.findall(r'override_path: "([^"]+)"', made["main/idf_component.yml"])
                names = [o.split("/")[-1] for o in overrides]
                expected = ["lampwork", "lampwork_esp32"] + [g for g in (board.TARGETS[chip].glue,) if g]
                self.assertEqual(names, expected + (["lampwork_mosaico_iris"] if installer else []))
                for o in overrides:
                    self.assertTrue((app / "main" / o / "idf_component.yml").is_file(), o)
                srcs = re.findall(r'"([^"]+\.cpp)"', made["main/CMakeLists.txt"])
                self.assertEqual(srcs[0], "main.cpp")
                self.assertEqual(
                    [(app / "main" / s).resolve() for s in srcs[1:]],
                    [self.root / "game" / "marble.cpp", self.root / "game" / "parts" / "level.cpp"],
                )
                runner = re.search(r'PRIV_INCLUDE_DIRS "([^"]+)"', made["main/CMakeLists.txt"]).group(1)
                self.assertTrue((app / "main" / runner / "lampwork_game.h").is_file())
                self.assertIn("-Wall -Wextra -Werror", made["main/CMakeLists.txt"])
                table = re.search(r'PARTITION_TABLE_CUSTOM_FILENAME="([^"]+)"', made["sdkconfig.defaults"])
                if chip == "esp32s31":
                    self.assertTrue((app / table.group(1)).is_file())
                else:
                    self.assertIsNone(table)
                self.assertIn(f'if(NOT IDF_TARGET STREQUAL "{chip}")', made["CMakeLists.txt"])
                # every path in it is relative (none starts at a root or a drive), so the app can move with the game
                for name, text in made.items():
                    for quoted in re.findall(r'"([^"\n]*/[^"\n]*)"', text):
                        if quoted.startswith("${") or "://" in quoted:
                            continue
                        self.assertFalse(quoted.startswith("/") or re.match(r"^[A-Za-z]:", quoted), (name, quoted))
                    self.assertNotIn(str(self.base), text, name)
                    lines = [line for line in text.splitlines() if "../" not in line]  # (a path is as long as it is)
                    self.assertTrue(all(len(line) <= board.WIDTH for line in lines), name)

    def test_main_brings_up_the_targets_board(self):
        for chip, installer in VARIANTS:
            with self.subTest(chip=chip, installer=installer):
                _, made = self.files(chip, installer)
                main, t = made["main/main.cpp"], board.TARGETS[chip]
                self.assertEqual(f'#include "{t.glue}.h"' in main, bool(t.glue))
                self.assertEqual(f"lampwork::esp32::{t.space}::init(&board);" in main, bool(t.glue))
                for line in ("iris::start();", "iris::join_wifi();", "iris::confirm()", "lampwork_mosaico_iris.h"):
                    self.assertEqual(line in main, installer, line)
                self.assertIn(f"constexpr bool DEMO = {'false' if t.board else 'true'};", main)
                self.assertIn("lampwork::Game *game = lampwork_new_game();", main)
                self.assertIn('const char *NVS_NAMESPACE = "lw_marble";', main)
                self.assertIn("lampwork::esp32::start(*game, board, config)", main)
                self.assertLess(main.index("lampwork::esp32::start_audio"), main.index("lampwork::esp32::start(*game"))
                self.assertEqual("ESP-Iris Mosaico marble" in made["sdkconfig.defaults"], installer)
                if t.note:
                    self.assertIn(t.note.split(".")[0], " ".join(made["README.md"].split()))

    def test_written_only_when_changed(self):
        with self.no_idf:
            first = board.build(self.project, "esp32s31")
            again = board.build(self.project, "esp32s31")
            (self.root / "game" / "two.cpp").write_text("// more\n", encoding="utf-8")
            data = json.loads((self.root / "lampwork.json").read_text(encoding="utf-8"))
            data["sources"].append("game/two.cpp")
            (self.root / "lampwork.json").write_text(json.dumps(data), encoding="utf-8")
            more = board.build(project.load(self.root), "esp32s31")
            clean = board.build(project.load(self.root), "esp32s31", clean=True)
        self.assertEqual(first["written"], first["files"])
        self.assertEqual(again["written"], [])
        self.assertEqual(more["written"], ["main/CMakeLists.txt"])
        self.assertEqual(clean["written"], clean["files"])


class WithoutIdf(Case):
    def test_made_and_the_commands_given(self):
        with self.no_idf:
            r = board.build(self.project, None, installer=True)
        self.assertEqual((r["ok"], r["built"], r["kind"], r["target"]), (True, False, "board", "esp32s31"))
        self.assertEqual(r["not_built"], "ESP-IDF isn't set up (a test)")
        self.assertEqual(r["app_dir"], "build/board/esp32s31-installer")
        self.assertTrue(r["commands"][0].startswith("cd ") and r["commands"][0].endswith("esp32s31-installer"))
        self.assertEqual(r["commands"][1:], ["idf.py --preview set-target esp32s31", "idf.py --preview build"])
        update = r["install"]["commands"][0]
        self.assertTrue(update.startswith("python3 mosaico.py iris app-update --project "))
        self.assertTrue(update.endswith(" --skip-build --timeout 300"))
        self.assertIn("idf.py flash", r["install"]["warning"])
        text = board.format_result(r)
        self.assertIn("not built: ESP-IDF isn't set up (a test)", text)
        self.assertIn("idf.py --preview set-target esp32s31", text)
        self.assertIn("Never run idf.py flash", text)
        self.assertEqual(schema_check.check(r, mcp_tools.BUILD_OUT), [])

    def test_other_targets(self):
        with self.no_idf:
            p4 = board.build(self.project, "esp32p4")
            s3 = board.build(self.project, "esp32s3")
            plain = board.build(self.project, "esp32s31")
        self.assertEqual(p4["commands"][1:], ["idf.py set-target esp32p4", "idf.py build"])
        self.assertEqual((p4["board"], p4["install"]["warning"]), (None, ""))
        self.assertIn("never been compiled", s3["notes"][0])
        self.assertIn("never been compiled", board.format_result(s3))
        self.assertIn("app-flash", plain["install"]["commands"][0])
        self.assertIn("--installer", plain["install"]["how"])
        self.assertIn("idf.py flash", plain["install"]["warning"])

    def test_command_line(self):
        with self.no_idf:
            status, out, _ = call("build", "--board", "--installer", "--project", str(self.root), "--json")
            self.assertEqual(status, 0)
            r = json.loads(out)
            self.assertEqual((r["target"], r["installer"], r["built"]), ("esp32s31", True, False))
            status, out, _ = call("build", "--target", "esp32p4", "--project", str(self.root))  # (--target: --board)
            self.assertEqual(status, 0)
            self.assertIn("board app for the ESP32-P4, headless", out)
            self.assertIn("idf.py set-target esp32p4", out)
        status, _, err = call("build", "--board", "--sanitize", "--project", str(self.root))
        self.assertEqual(status, 2)
        self.assertIn("not with --board", err)
        self.assertFalse((self.root / "build" / "board" / "esp32s31").exists())  # (refused before anything was made)
        status, _, err = call("check", "--only", "board_build", "--project", str(self.root))
        self.assertEqual(status, 2)
        self.assertIn("lampwork build --board", err)


FAKE_IDF = """
import json, os, sys
from pathlib import Path
args = sys.argv[1:]
with open(os.environ["FAKE_IDF_CALLS"], "a") as f:
    f.write(json.dumps(args) + "\\n")
build = Path("build")
if "set-target" in args:
    build.mkdir(exist_ok=True)
    Path("sdkconfig").write_text("CONFIG_IDF_TARGET=" + args[-1] + "\\n")
    sys.exit(0)
if os.environ.get("FAKE_IDF_FAIL"):
    print(str(Path.cwd().parents[2] / "game" / "marble.cpp") + ":3:5: error: 'Hud' does not name a type")
    sys.exit(1)
print(os.environ["FAKE_LW_SOURCE"] + ":10:2: warning: unused variable 'x' [-Wunused-variable]")
print("/esp/esp-idf/components/log/log.c:5:1: warning: something of ESP-IDF's")
print("\\x1b[0;33mmarble.bin binary size 0x1000 bytes. Smallest app partition is 0x100000 bytes.\\x1b[0m")
(build / "marble.bin").write_bytes(b"\\0" * 4096)
(build / "project_description.json").write_text(json.dumps({"app_bin": "marble.bin"}))
lib = "/b/esp-idf/gkostadinov__lampwork/libgkostadinov__lampwork.a"
(build / "marble.map").write_text("\\n".join([
    "Linker script and memory map", "",
    ".iram0.text     0x40800000     0x1000",
    " .text.a        0x40800000      0x200 " + lib + "(lampwork_3d.cpp.obj)",
    " .text.b        0x40800200      0x100 " + lib + "(lampwork_common.cpp.obj)",
    ".flash.text     0x42000000     0x2000",
    " .text.c        0x42000000      0x300 " + lib + "(lampwork_model.cpp.obj)", ""]))
"""


@unittest.skipIf(os.name == "nt", "the stand-in idf.py is a POSIX script")
class WithIdf(Case):
    """A stand-in idf.py on PATH: what the board build runs, and what it makes of the results."""

    def setUp(self):
        super().setUp()
        bin_dir = self.base / "bin"
        bin_dir.mkdir()
        idf = bin_dir / "idf.py"
        idf.write_text(f"#!{sys.executable}\n" + FAKE_IDF, encoding="utf-8")
        idf.chmod(0o755)
        self.calls = self.base / "calls.txt"
        os.environ["PATH"] = str(bin_dir) + os.pathsep + os.environ.get("PATH", "")
        os.environ["IDF_PATH"] = str(self.base / "esp-idf")
        os.environ["FAKE_IDF_CALLS"] = str(self.calls)
        os.environ["FAKE_LW_SOURCE"] = str(CHECKOUT / "components" / "lampwork" / "lampwork_3d.cpp")
        os.environ.pop("FAKE_IDF_FAIL", None)

    def build(self, *args, **kwargs):
        with contextlib.redirect_stderr(io.StringIO()):
            return board.build(project.load(self.root), *args, **kwargs)

    def asked(self):
        return [json.loads(line) for line in self.calls.read_text(encoding="utf-8").splitlines()]

    def test_set_target_once_then_build(self):
        r = self.build("esp32s31")
        self.assertEqual(self.asked(), [["--preview", "set-target", "esp32s31"], ["--preview", "build"]])
        self.assertEqual((r["ok"], r["built"], r["configured"]), (True, True, True))
        self.assertEqual((r["errors"], r["warnings"], r["other_warnings"]), (0, 1, 1))
        self.assertEqual(r["diagnostics"][0]["message"], "unused variable 'x' [-Wunused-variable]")
        self.assertEqual(r["image"]["path"], "build/board/esp32s31/build/marble.bin")
        self.assertEqual((r["image"]["bytes"], r["image"]["partition"]), (4096, "main_app"))
        self.assertEqual(r["image"]["partition_bytes"], 0xDF0000)  # (the board's, not ESP-IDF's smallest)
        self.assertEqual(
            r["iram"], {"ok": True, "bytes": 0x300, "in_flash": [], "not_linked": board.hot_objects(CHECKOUT)[2:]}
        )
        self.assertTrue((self.root / r["log"]).is_file())
        self.assertNotIn("\x1b", (self.root / r["log"]).read_text(encoding="utf-8"))
        self.assertEqual(schema_check.check(r, mcp_tools.BUILD_OUT), [])
        text = board.format_result(r)
        self.assertIn("board build for the ESP-Mosaico (esp32s31): ok", text)
        self.assertIn("4,096 bytes, 0.0% of main_app (0xdf0000)", text)
        unused = ", ".join(board.hot_objects(CHECKOUT)[2:])
        self.assertIn(f"  not linked (the game uses none of their code): {unused}\n", text)
        self.assertIn(f"Not linked (the game uses none of their code): {unused}.", mcp_tools.summary_board(r))
        # the next build only builds; new settings (another ESP-IDF) set the target again
        again = self.build("esp32s31")
        self.assertEqual((again["configured"], self.asked()[-1]), (False, ["--preview", "build"]))
        os.environ["IDF_PATH"] = str(self.base / "esp-idf-6.3")
        self.build("esp32s31")
        self.assertEqual(self.asked()[-2:], [["--preview", "set-target", "esp32s31"], ["--preview", "build"]])
        for asked in self.asked():
            self.assertFalse(FLASHING & set(asked), asked)

    def test_headless_and_a_failure(self):
        r = self.build("esp32p4")
        self.assertEqual(self.asked(), [["set-target", "esp32p4"], ["build"]])
        self.assertEqual(r["image"]["partition_bytes"], 0x100000)  # (ESP-IDF's single app's, as the build says)
        os.environ["FAKE_IDF_FAIL"] = "1"
        with contextlib.redirect_stderr(io.StringIO()):
            status, out, _ = call("build", "--board", "--target", "esp32p4", "--project", str(self.root), "--json")
        self.assertEqual(status, 1)
        r = json.loads(out)
        self.assertEqual((r["ok"], r["built"], r["errors"]), (False, False, 1))
        self.assertEqual(r["diagnostics"][0]["file"], "game/marble.cpp")
        self.assertNotIn("image", r)


class Map(unittest.TestCase):
    LIB = "/b/esp-idf/gkostadinov__lampwork/libgkostadinov__lampwork.a"

    def map_text(self, *flash_objects):
        lines = [
            "Linker script and memory map",
            ".iram0.text     0x40800000     0x1000",
            f" .text.a        0x40800000      0x200 {self.LIB}(lampwork_3d.cpp.obj)",
            " .text.a_long_section_name_on_its_own_line",
            f"                0x40800200      0x100 {self.LIB}(lampwork_common.cpp.obj)",
            ".flash.text     0x42000000     0x2000 load address 0x42000000",
            f" .text.c        0x42000000      0x300 {self.LIB}(lampwork_model.cpp.obj)",
        ]
        lines += [f" .text.d        0x42000300       0x40 {self.LIB}({o}.cpp.obj)" for o in flash_objects]
        return "\n".join(lines) + "\n"

    def test_hot_code_in_iram(self):
        hot = ["lampwork_common", "lampwork_3d", "lampwork_terrain"]
        r = board.iram(self.map_text(), hot)
        self.assertEqual(r, {"ok": True, "bytes": 0x300, "in_flash": [], "not_linked": ["lampwork_terrain"]})
        r = board.iram(self.map_text("lampwork_3d"), hot)
        self.assertEqual((r["ok"], r["in_flash"]), (False, ["lampwork_3d"]))
        self.assertIsNone(board.iram("not a map\n", hot))

    def test_the_hot_objects_are_the_fragments(self):
        hot = board.hot_objects(CHECKOUT)
        self.assertIn("lampwork_3d", hot)
        self.assertNotIn("lampwork_sky_tables", hot)


class Mcp(Case):
    def test_the_tool_takes_the_options(self):
        tool = mcp_tools.BY_NAME["lampwork_build"]
        props = tool.input_schema["properties"]
        self.assertEqual(props["target"]["enum"], list(board.TARGETS))
        self.assertTrue(props["board"] and props["installer"])
        self.assertIn("never flashes", tool.description)
        place = mcp_tools.Place(self.root)
        with self.no_idf:
            done = mcp_tools.call(tool, {"board": True, "installer": True}, place)
        self.assertFalse(done.is_error)
        self.assertEqual(done.structured["app_dir"], "build/board/esp32s31-installer")
        self.assertIn("not built: ESP-IDF isn't set up (a test)", done.text)
        self.assertIn("mosaico.py iris app-update", done.text)
        self.assertEqual(schema_check.check(done.structured, tool.output_schema), [])
        wrong = mcp_tools.call(tool, {"target": "esp32p4", "installer": True}, place)
        self.assertTrue(wrong.is_error and wrong.structured["usage"])
        self.assertIn("installer: ", wrong.structured["error"])
        self.assertNotIn("--", wrong.structured["error"])


if __name__ == "__main__":
    unittest.main()
