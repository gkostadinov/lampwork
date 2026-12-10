# SPDX-License-Identifier: Apache-2.0
"""The command line's exit statuses and its --json output (the commands that need no build)."""

import contextlib
import io
import json
import tempfile
import unittest
from pathlib import Path

from lampwork import build, cli


def call(*argv):
    """Runs the command line: (exit status, stdout, stderr)."""
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        status = cli.main(list(argv))
    return status, out.getvalue(), err.getvalue()


class Usage(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.empty = str(Path(self.tmp.name).resolve())

    def tearDown(self):
        self.tmp.cleanup()

    def test_bad_usage_is_2_and_json_with_json(self):
        for argv in (
            ["frob", "--json"],
            ["run", "--seconds", "abc", "--json"],
            ["build", "--board", "--target", "esp32", "--json"],
            ["build", "--installer", "--target", "esp32p4", "--json"],
            ["run", "--project", self.empty, "--json"],
            ["run", "--input", "foo@1s", "--project", self.empty, "--json"],
        ):
            with self.subTest(argv=argv):
                status, out, _ = call(*argv)
                self.assertEqual(status, 2)
                result = json.loads(out)
                self.assertEqual((result["ok"], result["usage"]), (False, True))
                self.assertTrue(result["error"])

    def test_messages_go_to_stderr_without_json(self):
        status, out, err = call("build", "--board", "--target", "esp32c3")
        self.assertEqual((status, out), (2, ""))
        self.assertIn("esp32s31 (the ESP-Mosaico", err)  # (the targets there are)
        self.assertIn("no floating-point unit", err)  # (and why the C-series isn't one)
        status, out, err = call("check", "--project", self.empty)
        self.assertEqual(status, 2)
        self.assertIn("no lampwork.json", err)
        self.assertIn("lampwork new", err)

    def test_no_command(self):
        status, _, err = call()
        self.assertEqual(status, 2)
        self.assertIn("usage: lampwork", err)


class Docs(unittest.TestCase):
    def test_query_as_json(self):
        status, out, _ = call("docs", "--query", "draw_box", "--limit", "2", "--json")
        self.assertEqual(status, 0)
        result = json.loads(out)
        self.assertTrue(result["ok"])
        self.assertEqual(result["results"][0]["symbol"], "lampwork::draw_box")

    def test_list_and_pages(self):
        status, out, _ = call("docs")
        self.assertEqual(status, 0)
        self.assertIn("pages:", out)
        status, out, _ = call("docs", "--page", "cli")
        self.assertEqual(status, 0)
        self.assertIn("usage: lampwork run", out)
        self.assertEqual(call("docs", "--page", "nosuch")[0], 2)
        self.assertEqual(call("docs", "--query", "x", "--limit", "0")[0], 2)


class BuildSummary(unittest.TestCase):
    def test_names_the_player_or_says_why_there_is_none(self):
        r = {"ok": True, "kind": "desktop", "seconds": 2.8, "log": "build/desktop/lampwork-build.log"}
        both = build.format_result({**r, "targets": {"run": "build/desktop/m_run", "play": "build/desktop/m_play"}})
        self.assertIn("  runner: build/desktop/m_run\n  player: build/desktop/m_play (lampwork play)", both)
        alone = build.format_result({**r, "targets": {"run": "build/desktop/m_run", "play": None}})
        self.assertIn("  player: none, as SDL2 wasn't found", alone)
        sanitize = {**r, "kind": "sanitize", "targets": {"run": "build/sanitize/m_run", "play": None}}
        self.assertNotIn("player", build.format_result(sanitize))


if __name__ == "__main__":
    unittest.main()
