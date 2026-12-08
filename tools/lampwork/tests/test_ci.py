# SPDX-License-Identifier: Apache-2.0
"""tools/ci/idf_check.py, the check CI makes of each ESP-IDF build: the warnings it counts as Lampwork's and those it
leaves to others, and where the engine's hot code landed (here in made-up logs and map files: nothing is built)."""

import contextlib
import importlib.util
import io
import tempfile
import unittest
from pathlib import Path

from lampwork import board
from lampwork.util import CHECKOUT

_spec = importlib.util.spec_from_file_location("idf_check", CHECKOUT / "tools" / "ci" / "idf_check.py")
idf_check = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(idf_check)

LIB = "/b/esp-idf/lampwork/liblampwork.a"


def map_text(hot, flash=()):
    """A map with each of hot in .iram0.text, and each of flash in .flash.text."""
    lines = ["Linker script and memory map", ".iram0.text     0x40800000     0x4000"]
    lines += [f" .text.{o}      0x40800000      0x100 {LIB}({o}.cpp.obj)" for o in hot]
    lines += [".flash.text     0x42000000     0x2000"]
    lines += [f" .text.{o}      0x42000000       0x40 {LIB}({o}.cpp.obj)" for o in flash]
    return "\n".join(lines) + "\n"


class Warnings(unittest.TestCase):
    def test_only_lampworks_own_and_each_once(self):
        build = CHECKOUT / "build" / "bench-esp32p4"
        engine = CHECKOUT / "components" / "lampwork" / "lampwork_sky.cpp"
        log = "\n".join(
            [
                f"\x1b[01m\x1b[K{engine}:12:5:\x1b[m\x1b[K \x1b[01;35m\x1b[Kwarning: \x1b[m\x1b[Kunused variable 'x'",
                f"{engine}:12:5: warning: unused variable 'x'",  # (the same again: counted once)
                f"{engine}:12:5: note: declared here",
                "../../components/lampwork_esp32/src/run.cpp:7: warning: a relative path, from the build folder",
                "/opt/esp/idf/components/log/log.c:5:1: warning: ESP-IDF's own",
                f"{CHECKOUT}/examples/esp32/bench/managed_components/x/y.c:3:1: warning: a fetched component's",
                f"{build}/config/sdkconfig.h:1:1: warning: made by the build",
                "ld: warning: the linker's, with no file",
                "[12/340] Building CXX object esp-idf/lampwork/CMakeFiles/lampwork.dir/lampwork_sky.cpp.obj",
            ]
        )
        self.assertEqual(
            idf_check.our_warnings(log, CHECKOUT, build),
            [
                "components/lampwork/lampwork_sky.cpp:12: unused variable 'x'",
                "components/lampwork_esp32/src/run.cpp:7: a relative path, from the build folder",
            ],
        )


class Check(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.build = Path(self.tmp.name) / "build"
        self.build.mkdir()
        self.log = Path(self.tmp.name) / "build.log"
        self.log.write_text("[1/1] Linking CXX executable bench.elf\n", encoding="utf-8")
        self.hot = board.hot_objects(CHECKOUT)

    def tearDown(self):
        self.tmp.cleanup()

    def run_check(self, *flags):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(io.StringIO()):
            status = idf_check.main([*flags, "--log", str(self.log), str(self.build)])
        return status, out.getvalue()

    def test_hot_code_in_iram(self):
        (self.build / "bench.map").write_text(map_text(self.hot, flash=["lampwork_model"]), encoding="utf-8")
        status, out = self.run_check("--all-hot")
        self.assertEqual(status, 0, out)
        self.assertIn("warnings in Lampwork's sources: 0", out)
        self.assertIn(f"the engine's code in .iram0.text: {0x100 * len(self.hot)} bytes (bench.map)", out)
        self.assertIn("hot objects all in IRAM", out)

    def test_one_not_linked_passes_unless_all_are_asked_for(self):
        (self.build / "spin.map").write_text(map_text(self.hot[:-1]), encoding="utf-8")
        status, out = self.run_check()
        self.assertEqual(status, 0, out)
        self.assertIn(f"hot objects not linked: {self.hot[-1]}", out)
        status, out = self.run_check("--all-hot")
        self.assertEqual(status, 1, out)
        self.assertIn("HOT OBJECTS NOT ALL IN IRAM", out)

    def test_hot_code_in_flash_or_a_warning_fails(self):
        (self.build / "bench.map").write_text(map_text(self.hot[1:], flash=self.hot[:1]), encoding="utf-8")
        status, out = self.run_check()
        self.assertEqual(status, 1, out)
        self.assertIn(f"hot objects with code in flash: {self.hot[0]}", out)
        (self.build / "bench.map").write_text(map_text(self.hot), encoding="utf-8")
        engine = CHECKOUT / "components" / "lampwork" / "lampwork_3d.cpp"
        self.log.write_text(f"{engine}:40:9: warning: comparison of integers of different signs\n", encoding="utf-8")
        status, out = self.run_check()
        self.assertEqual(status, 1, out)
        self.assertIn("warnings in Lampwork's sources: 1\n  components/lampwork/lampwork_3d.cpp:40: comparison", out)

    def test_no_map_or_no_log(self):
        self.assertEqual(self.run_check()[0], 2)
        (self.build / "bench.map").write_text("not a map\n", encoding="utf-8")
        self.assertEqual(self.run_check()[0], 2)
        self.log.unlink()
        self.assertEqual(self.run_check()[0], 2)


if __name__ == "__main__":
    unittest.main()
