# SPDX-License-Identifier: Apache-2.0
"""Build output read into {file, line, col, severity, message}: Clang, GCC, MSVC, CMake and the linkers."""

import tempfile
import unittest
from pathlib import Path

from lampwork import diagnostics

CLANG = """[1/3] Building CXX object CMakeFiles/marble_run.dir/game/marble.cpp.o
FAILED: CMakeFiles/marble_run.dir/game/marble.cpp.o
{root}/game/marble.cpp:168:13: error: unused variable 'unused' [-Werror,-Wunused-variable]
  168 |         int unused = 3;
      |             ^~~~~~
{root}/game/marble.cpp:354:9: error: use of undeclared identifier 'draw_cube'
  354 |         draw_cube(fb, cam, lo, hi, 0xFF8000);
      |         ^
{root}/game/marble.cpp:40:5: warning: implicit conversion increases floating-point precision [-Wdouble-promotion]
{lampwork}/components/lampwork/lampwork_3d.h:135:6: note: candidate function not viable
2 errors generated.
ninja: build stopped: subcommand failed.
"""

GCC = """../../game/marble.cpp: In member function 'virtual void MarbleGame::step(float, const lampwork::Input&)':
../../game/marble.cpp:120:22: error: 'class MarbleGame' has no member named 'speeed'; did you mean 'speed_'?
  120 |         this->speeed = 2;
../../game/marble.cpp:121:9: note: in expansion of macro 'X'
../../game/marble.cpp:12: warning: "W" redefined
/usr/include/stdio.h:1:1: fatal error: missing.h: No such file or directory
"""

MSVC = r"""C:\games\marble\game\marble.cpp(42,17): error C2065: 'draw_cube': undeclared identifier [C:\games\marble\build\marble_run.vcxproj]
C:\games\marble\game\marble.cpp(50): warning C4244: 'argument': conversion from 'double' to 'float', possible loss of data
"""

CMAKE = """-- The CXX compiler identification is AppleClang 17.0.0
CMake Error at CMakeLists.txt:14 (lampwork_add_game):
  lampwork_add_game: no SOURCES given

  Give the game's C++ files.


CMake Warning (dev) at CMakeLists.txt:3 (project):
  Policy CMP0000 is not set.
This warning is for project developers.

CMake Error: The source directory "/nowhere" does not exist.
-- Configuring incomplete, errors occurred!
"""

LD_MAC = """[3/3] Linking CXX executable marble_run
FAILED: marble_run
Undefined symbols for architecture arm64:
  "lampwork_new_game()", referenced from:
      _main in liblampwork_runner.a[2](runner.cpp.o)
  "lampwork_game_id()", referenced from:
      _main in liblampwork_runner.a[2](runner.cpp.o)
ld: symbol(s) not found for architecture arm64
ld: warning: search path '/opt/nowhere/lib' not found
clang++: error: linker command failed with exit code 1 (use -v to see invocation)
"""

LD_GNU = """/usr/bin/ld: CMakeFiles/marble_run.dir/game/marble.cpp.o: in function `MarbleGame::step(float)':
marble.cpp:(.text+0x1a): undefined reference to `lampwork::draw_cube(unsigned short*)'
/usr/bin/ld: game/b.cpp.o: multiple definition of `helper()'; game/a.cpp.o: first defined here
collect2: error: ld returned 1 exit status
"""


class Parse(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name).resolve() / "marble"
        (self.root / "game").mkdir(parents=True)
        self.build = self.root / "build" / "desktop"
        self.build.mkdir(parents=True)

    def tearDown(self):
        self.tmp.cleanup()

    def test_clang(self):
        out = CLANG.format(root=self.root, lampwork="/opt/lampwork")
        d = diagnostics.parse(out, self.build, self.root)
        self.assertEqual(len(d), 3)
        self.assertEqual(
            {k: d[0][k] for k in ("file", "line", "col", "severity", "message")},
            {
                "file": "game/marble.cpp",
                "line": 168,
                "col": 13,
                "severity": "error",
                "message": "unused variable 'unused' [-Werror,-Wunused-variable]",
            },
        )
        self.assertIn("[[maybe_unused]]", d[0]["hint"])
        self.assertEqual(d[1]["hint"], "look the name up: lampwork docs --query draw_cube")
        self.assertEqual(d[2]["severity"], "warning")
        self.assertIn("float literals", d[2]["hint"])
        # the note is kept under the warning before it, with its file outside the project left absolute
        self.assertEqual(
            d[2]["notes"][0]["file"], str(Path("/opt/lampwork/components/lampwork/lampwork_3d.h").resolve())
        )

    def test_gcc_relative_paths_are_read_from_the_build_folder(self):
        d = diagnostics.parse(GCC, self.build, self.root)
        self.assertEqual(
            [x["file"] for x in d], ["game/marble.cpp", "game/marble.cpp", str(Path("/usr/include/stdio.h"))]
        )
        self.assertEqual([x["severity"] for x in d], ["error", "warning", "error"])
        self.assertEqual(d[0]["line"], 120)
        self.assertEqual(d[0]["notes"][0]["line"], 121)
        self.assertIsNone(d[1]["col"])
        self.assertIn("lampwork docs (lists them)", d[2]["hint"])

    def test_msvc(self):
        d = diagnostics.parse(MSVC)
        self.assertEqual(len(d), 2)
        self.assertEqual((d[0]["line"], d[0]["col"], d[0]["severity"]), (42, 17, "error"))
        self.assertTrue(d[0]["message"].startswith("'draw_cube': undeclared identifier"))
        self.assertTrue(d[0]["file"].endswith("marble.cpp"))
        self.assertEqual((d[1]["line"], d[1]["col"], d[1]["severity"]), (50, None, "warning"))

    def test_cmake(self):
        d = diagnostics.parse(CMAKE, None, self.root)
        self.assertEqual([x["severity"] for x in d], ["error", "warning", "error"])
        self.assertEqual((d[0]["file"], d[0]["line"]), ("CMakeLists.txt", 14))
        self.assertEqual(d[0]["message"], "lampwork_add_game: no SOURCES given Give the game's C++ files.")
        self.assertEqual(d[1]["message"], "Policy CMP0000 is not set.")
        self.assertIsNone(d[2]["file"])
        self.assertIn("does not exist", d[2]["message"])

    def test_macos_linker(self):
        d = diagnostics.parse(LD_MAC)
        errors = [x for x in d if x["severity"] == "error"]
        self.assertEqual(errors[0]["message"], "Undefined symbols: lampwork_new_game(), lampwork_game_id()")
        self.assertIn("LAMPWORK_GAME", errors[0]["hint"])
        self.assertIn("linker: symbol(s) not found for architecture arm64", [x["message"] for x in errors])
        warnings = [x for x in d if x["severity"] == "warning"]
        self.assertEqual(warnings[0]["message"], "linker: search path '/opt/nowhere/lib' not found")
        self.assertTrue(all(x["file"] is None for x in d))

    def test_gnu_linker(self):
        d = diagnostics.parse(LD_GNU)
        messages = [x["message"] for x in d]
        self.assertIn("undefined reference to 'lampwork::draw_cube(unsigned short*)'", messages)
        self.assertIn("duplicate symbol helper()", messages)
        dup = d[messages.index("duplicate symbol helper()")]
        self.assertIn("inline", dup["hint"])

    def test_repeats_are_dropped(self):
        out = CLANG.format(root=self.root, lampwork="/opt/lampwork")
        self.assertEqual(len(diagnostics.parse(out + out, self.build, self.root)), 3)

    def test_nothing_in_plain_output(self):
        self.assertEqual(diagnostics.parse("[1/2] Building CXX object x.o\n-- Build files written\n"), [])


class Hints(unittest.TestCase):
    def test_a_0xrrggbb_colour_for_rgb565(self):
        for message in (
            "implicit conversion from 'const uint32_t' (aka 'const unsigned int') to 'uint16_t' (aka 'unsigned short') "
            "changes value from 16765770 to 54090 [-Werror,-Wconstant-conversion]",
            "conversion from 'uint32_t' {aka 'unsigned int'} to 'uint16_t' {aka 'short unsigned int'} changes value "
            "from '16765770' to '54090' [-Werror=overflow]",
        ):
            d = diagnostics.parse(f"/p/game/a.cpp:3:4: error: {message}\n")[0]
            self.assertIn("hex(", d["hint"])

    def test_the_machine_s_linker_notes_are_apart(self):
        out = (
            "ld: warning: search path '/usr/local/opt/zlib/lib' not found\n"
            "ld: warning: directory not found for option '-L/opt/nothing'\n"
            "/p/game/a.cpp:3:4: warning: unused variable 'x' [-Wunused-variable]\n"
        )
        s = diagnostics.summarize(diagnostics.parse(out))
        self.assertEqual(s["warnings"], 1)
        self.assertEqual([d["message"] for d in s["diagnostics"]], ["unused variable 'x' [-Wunused-variable]"])
        self.assertEqual(s["environment"], 2)
        self.assertIn("LDFLAGS", s["environment_note"])
        self.assertNotIn("environment", diagnostics.summarize(diagnostics.parse(out.split("\n", 2)[2])))


class Summarize(unittest.TestCase):
    def test_errors_first_and_at_most_the_limit(self):
        diags = [{"severity": "warning", "message": f"w{i}"} for i in range(15)]
        diags += [{"severity": "error", "message": f"e{i}"} for i in range(10)]
        s = diagnostics.summarize(diags)
        self.assertEqual(len(s["diagnostics"]), diagnostics.LIMIT)
        self.assertEqual([d["message"] for d in s["diagnostics"][:10]], [f"e{i}" for i in range(10)])
        self.assertTrue(s["truncated"])
        self.assertEqual((s["errors"], s["warnings"]), (10, 15))
        self.assertFalse(diagnostics.summarize(diags[:3])["truncated"])


class Suggest(unittest.TestCase):
    def test_close_engine_names(self):
        d = [{"severity": "error", "message": "use of undeclared identifier 'draw_cube'"}]
        diagnostics.suggest(d, ["draw_box", "draw_cell", "Hud", "glow_at"])
        self.assertTrue(d[0]["hint"].startswith("did you mean draw_cell or draw_box?"), d[0]["hint"])

    def test_nothing_close(self):
        d = [{"severity": "error", "message": "use of undeclared identifier 'zzz'"}]
        diagnostics.suggest(d, ["draw_box"])
        self.assertNotIn("hint", d[0])

    def test_gcc_and_msvc_words_for_an_unknown_name(self):
        # GCC quotes with ‘ ’ in a UTF-8 locale and with ' in the C locale; MSVC as Clang does
        for message in (
            "‘draw_cube’ was not declared in this scope",
            "'draw_cube' was not declared in this scope; did you mean 'draw_box'?",
            "‘draw_cube’ is not a member of ‘lampwork’",
            "'draw_cube': undeclared identifier",
        ):
            with self.subTest(message=message):
                self.assertEqual(diagnostics._hint(message), "look the name up: lampwork docs --query draw_cube")
                d = [{"severity": "error", "message": message}]
                diagnostics.suggest(d, ["draw_box", "draw_cell", "Hud", "glow_at"])
                self.assertTrue(d[0]["hint"].startswith("did you mean draw_cell or draw_box?"), d[0]["hint"])

    def test_gcc_words_for_an_unknown_type(self):
        for message in ("‘Hudd’ does not name a type", "'Hudd' has not been declared"):
            with self.subTest(message=message):
                d = [{"severity": "error", "message": message}]
                diagnostics.suggest(d, ["draw_box", "Hud"])
                self.assertTrue(d[0]["hint"].startswith("did you mean Hud?"), d[0]["hint"])


class FormatOne(unittest.TestCase):
    def test_as_a_compiler_prints_it(self):
        d = {"file": "game/a.cpp", "line": 3, "col": 7, "severity": "error", "message": "oops", "hint": "fix it"}
        self.assertEqual(diagnostics.format_one(d), "game/a.cpp:3:7: error: oops\n    hint: fix it")
        self.assertEqual(
            diagnostics.format_one({"file": None, "line": None, "severity": "error", "message": "linker: x"}),
            "(link): error: linker: x",
        )

    def test_its_first_two_notes(self):
        notes = [
            {
                "file": "/l/lampwork_3d.h",
                "line": 9,
                "col": 6,
                "message": "candidate function not viable: no known conversion",
            },
            {"file": None, "line": None, "col": None, "message": "in instantiation"},
            {"file": "/l/lampwork_3d.h", "line": 12, "col": 6, "message": "a third"},
        ]
        d = {
            "file": "game/a.cpp",
            "line": 3,
            "col": 7,
            "severity": "error",
            "message": "no matching function",
            "notes": notes,
        }
        self.assertEqual(
            diagnostics.format_one(d),
            "game/a.cpp:3:7: error: no matching function\n"
            "    note: /l/lampwork_3d.h:9: candidate function not viable: no known conversion\n"
            "    note: in instantiation",
        )


if __name__ == "__main__":
    unittest.main()
