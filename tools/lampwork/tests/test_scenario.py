# SPDX-License-Identifier: Apache-2.0
"""Scenarios and the compact --input string, turned into the runner's script."""

import json
import tempfile
import unittest
from pathlib import Path

from lampwork import scenario
from lampwork.util import UsageError


def body(plan: scenario.Plan) -> list:
    """A plan's script without its comment line."""
    return [line for line in plan.script if not line.startswith("#")]


class ParseTime(unittest.TestCase):
    def test_frames_and_seconds(self):
        self.assertEqual(scenario.parse_time(75, "t"), 75)
        self.assertEqual(scenario.parse_time("75", "t"), 75)
        self.assertEqual(scenario.parse_time("2.5s", "t"), 75)
        self.assertEqual(scenario.parse_time("0s", "t"), 0)

    def test_seconds_round_to_the_nearest_frame(self):
        # 1/60 s is half a frame: halves round up, as the runner rounds
        self.assertEqual(scenario.parse_time("0.0166667s", "t"), 1)
        self.assertEqual(scenario.parse_time("0.01s", "t"), 0)

    def test_end_only_where_allowed(self):
        self.assertEqual(scenario.parse_time("end", "t", allow_end=True), scenario.END)
        with self.assertRaises(UsageError):
            scenario.parse_time("end", "t")

    def test_bad_times(self):
        for bad in ("-1s", "abc", "nan s", True, None, 1.5, -3, "99999s", [1]):
            with self.subTest(value=bad), self.assertRaises(UsageError):
                scenario.parse_time(bad, "t")

    def test_message_names_the_place(self):
        with self.assertRaises(UsageError) as e:
            scenario.parse_time("soon", "smoke.json.inputs[2].at")
        self.assertIn("smoke.json.inputs[2].at", str(e.exception))
        self.assertIn('"2.5s"', str(e.exception))


class ParseInput(unittest.TestCase):
    def test_the_grammar(self):
        text = "y=1@0s-4s; tap=120,200@5s; action@6s; choice=close@4s; debug=1,50@0; scanned=#FF8000@2s"
        self.assertEqual(
            scenario.parse_input(text),
            [
                {"from": "0s", "hold": {"y": 1}, "to": "4s"},
                {"at": "5s", "tap": [120, 200]},
                {"at": "6s", "action": True},
                {"at": "4s", "choice": "close"},
                {"at": "0", "debug": [1, 50]},
                {"at": "2s", "scanned": "#FF8000"},
            ],
        )

    def test_held_input(self):
        self.assertEqual(scenario.parse_input("y=1"), [{"from": "0", "hold": {"y": 1}}])
        self.assertEqual(scenario.parse_input("y=1@2s"), [{"from": "2s", "hold": {"y": 1}}])
        self.assertEqual(
            scenario.parse_input("x=-0.6 absolute=1@8s-9s"),
            [{"from": "8s", "hold": {"x": -0.6, "absolute": True}, "to": "9s"}],
        )
        self.assertEqual(scenario.parse_input("look=0.5,-0.2@1s")[0]["hold"], {"look": [0.5, -0.2]})
        self.assertEqual(scenario.parse_input("y=1 weave=1.2"), [{"from": "0", "hold": {"y": 1, "weave": 1.2}}])

    def test_one_frame_input(self):
        self.assertEqual(
            scenario.parse_input("shake@1s; save@2s; roundtrip@3s; button=0@3s; choice=1@4s"),
            [
                {"at": "1s", "shake": True},
                {"at": "2s", "save": True},
                {"at": "3s", "roundtrip": True},
                {"at": "3s", "button": 0},
                {"at": "4s", "choice": 1},
            ],
        )

    def test_empty_items_and_newlines(self):
        self.assertEqual(len(scenario.parse_input("y=1@0s-1s;; action@2s\nshake@3s;")), 3)
        self.assertEqual(scenario.parse_input(""), [])

    def test_errors_say_what_is_wrong(self):
        cases = {
            "foo@1s": "isn't an input",
            "tap=1@1s": "tap takes x,y",
            "action@": "needs a time",
            "action=1@2s": "takes no value",
            "action@1s-2s": "at one time",
            "y=1 action@2s": "split them",
            "choice=bogus@1s": "choice takes 0..5 or close",
            "button=x@1s": "button takes 0..3",
            "look=1@1s": "look takes lx,ly",
        }
        for text, words in cases.items():
            with self.subTest(text=text), self.assertRaises(UsageError) as e:
                scenario.parse_input(text)
            self.assertIn(words, str(e.exception))
            self.assertIn("--input", str(e.exception))
        for text in ("y=1@0s-4s; jump@2s", "x=1@0s; shake=1@2s"):  # (a later item's message names --input too)
            with self.subTest(text=text), self.assertRaises(UsageError) as e:
                scenario.parse_input(text)
            self.assertTrue(str(e.exception).startswith("--input item 2 "), str(e.exception))


class Plan(unittest.TestCase):
    def test_defaults(self):
        p = scenario.plan({}, "t", "t")
        self.assertEqual(p.frames, scenario.DEFAULT_SECONDS * scenario.FPS)
        self.assertEqual(body(p), ["seed 1", "mode play", "level 1", "frames 300", "stop over", "view panel"])
        self.assertEqual(p.captures, scenario.default_captures(300))

    def test_inputs_become_script_lines(self):
        data = {
            "seconds": 4,
            "mode": "bot",
            "after_demo": "2s",
            "dim": 8,
            "stop": "never",
            "view": "both",
            "capture": {"every": "1s"},
            "inputs": scenario.parse_input(
                "x=-0.6 absolute=1@1s-2s; scanned=#FF8000@2s; scanned=-1@3s; choice=close@1s; debug=1,50@0; "
                "button=2@1s; look=0.5,-0.2@1s-2s; y=1 weave=1.2"
            ),
        }
        self.assertEqual(
            body(scenario.plan(data, "t", "t")),
            [
                "seed 1",
                "mode bot",
                "level 1",
                "frames 120",
                "stop never",
                "view both",
                "after_demo 60",
                "dim 8",
                "hold 30 60 x=-0.6 absolute=1",
                "scanned 60 16744448",
                "scanned 90 -1",
                "choice 30 -2",
                "debug 0 1 50",
                "button 30 2",
                "hold 30 60 look=0.5,-0.2",
                "hold 0 end y=1 weave=1.2",
                "capture every 30",
            ],
        )

    def test_extra_input_and_expect_frames_are_captured(self):
        data = {
            "seed": 3,
            "inputs": [{"from": "0s", "to": "4s", "hold": {"y": 1}}, {"at": "5s", "tap": [120, 200]}],
            "expect": [{"at": "3s", "hud": "score", "value": 0}],
        }
        p = scenario.plan(data, "t", "t", extra_inputs=scenario.parse_input("action@6s"))
        lines = body(p)
        self.assertIn("seed 3", lines)
        self.assertIn("hold 0 120 y=1", lines)
        self.assertIn("tap 150 120 200", lines)
        self.assertIn("action 180", lines)
        # the defaults stay (a capture line drops the runner's own), and the expectation's frame is added
        self.assertEqual(lines[-1], "capture 0 75 150 225 end 90")
        self.assertEqual(p.inputs, 3)
        self.assertEqual(p.expect[0]["frame"], 90)

    def test_overrides(self):
        p = scenario.plan({"seconds": 20, "seed": 4, "view": "frame"}, "t", "t", seconds=2, seed=9, view="panel")
        self.assertEqual((p.frames, p.seed), (60, 9))
        self.assertIn("view panel", p.script)

    def test_capture_list(self):
        p = scenario.plan({"frames": 10, "capture": ["0", 5, "end"]}, "t", "t")
        self.assertEqual(body(p)[-1], "capture 0 5 end")

    def test_bad_scenarios(self):
        cases = [
            ({"secnds": 3}, 'unknown key "secnds"'),
            ({"seconds": 3, "frames": 90}, "not both"),
            ({"seconds": 0}, "seconds"),
            ({"mode": "fast"}, "mode"),
            ({"inputs": {}}, "a list"),
            ({"seconds": 2, "inputs": [{"at": "3s", "action": True}]}, "after the run's 60 frames"),
            ({"inputs": [{"from": "4s", "to": "2s", "hold": {"y": 1}}]}, "must come after"),
            ({"inputs": [{"from": "0s", "hold": {"y": 2}}]}, "outside -1..1"),
            ({"inputs": [{"from": "0s", "hold": {"weave": 12}}]}, "outside -10..10"),
            ({"inputs": [{"from": "0s", "hold": {"x": 0.5, "weave": 1.2}}]}, "x and weave both set x"),
            ({"inputs": [{"at": "1s", "tapp": [1, 2]}]}, 'unknown key "tapp"'),
            ({"capture": {"every": 2}, "seconds": 60}, "at most 120"),
            ({"capture": {"every": "0.01s"}}, "at least one frame"),
            ([], "a JSON object"),
        ]
        for data, words in cases:
            with self.subTest(data=data), self.assertRaises(UsageError) as e:
                scenario.plan(data, "s.json", "s")
            self.assertIn(words, str(e.exception))
            self.assertIn("s.json", str(e.exception))

    def test_mixed_units_are_refused(self):
        with self.assertRaises(UsageError) as e:
            scenario.parse_input("y=1@0s-4")
        self.assertIn("mixes seconds and frames", str(e.exception))
        self.assertIn('"4s"', str(e.exception))
        self.assertEqual(scenario.parse_input("y=1@0-4")[0]["to"], "4")  # (frames both ends: fine)
        with self.assertRaises(UsageError):
            scenario.plan({"inputs": [{"from": "0s", "to": "4", "hold": {"y": 1}}]}, "s.json", "s")
        # a JSON number is a frame, so it can go with either
        scenario.plan({"inputs": [{"from": "1s", "to": 60, "hold": {"y": 1}}]}, "s.json", "s")

    def test_capture_option(self):
        self.assertEqual(scenario.parse_capture("every=0.5s"), {"every": "0.5s"})
        self.assertEqual(scenario.parse_capture("0,1.8s,4.3s,end"), {"at": ["0", "1.8s", "4.3s", "end"]})
        self.assertEqual(scenario.parse_capture("every=1s,end"), {"every": "1s", "at": ["end"]})
        for bad in ("every=", "every=x", "", "1x", "every=1s,every=2s"):
            with self.subTest(bad=bad), self.assertRaises(UsageError):
                scenario.parse_capture(bad)
        p = scenario.plan({"seconds": 4}, "t", "t", capture=scenario.parse_capture("every=0.5s"))
        self.assertEqual(body(p)[-1], "capture every 15")

    def test_the_capture_count_is_the_runner_s(self):
        # every 1 s over 120 s, and the end: 121 pictures, one more than a run takes
        with self.assertRaises(UsageError) as e:
            scenario.plan({"seconds": 120, "capture": {"every": "1s", "at": ["end"]}}, "s.json", "s")
        self.assertIn("at most 120", str(e.exception))
        self.assertEqual(scenario.capture_count([], 30, 3600), 120)

    def test_seconds_drop_what_comes_after_the_end(self):
        data = {
            "seconds": 10,
            "inputs": [{"at": "2s", "action": True}, {"at": "8s", "action": True}],
            "capture": ["1s", "9s", "end"],
            "expect": [{"at": "9s", "hud": "score", "value": 1}],
        }
        p = scenario.plan(data, "s.json", "s", seconds=5)
        self.assertEqual(p.frames, 150)
        self.assertEqual(len(p.dropped), 3, p.dropped)
        self.assertTrue(all("(frame" in d for d in p.dropped), p.dropped)
        with self.assertRaises(UsageError):  # (without --seconds, an input after the end is a mistake)
            scenario.plan(dict(data, seconds=5), "s.json", "s")

    def test_a_shorter_run_doesn_t_judge_the_whole_run(self):
        data = {
            "seconds": 50,
            "expect": [
                {"at": "5s", "hud": "score", "op": ">=", "value": 0},
                {"hud": "score", "op": ">=", "value": 8},
                {"event": "pickup", "count": 8},
                {"event": "pickup", "count": 1, "by": "8s"},
                {"over": False},
                {"report": "progress", "op": ">=", "value": 500},
            ],
        }
        p = scenario.plan(data, "gates.json", "gates", seconds=10)
        self.assertEqual(
            [x["label"] for x in p.expect],
            ["hud.score at 5s (frame 150) >= 0", "EV_PICKUP count >= 1 by 8s (frame 240)"],
        )
        self.assertEqual(len(p.dropped), 4, p.dropped)
        self.assertTrue(all("(about the whole run, not judged: the scenario runs 50 s)" in d for d in p.dropped))
        for seconds in (None, 50, 60):  # (the scenario's whole length, or more: all judged)
            self.assertEqual(len(scenario.plan(data, "gates.json", "gates", seconds=seconds).expect), 6, seconds)

    def test_paths_the_script_can_t_hold_are_refused(self):
        for bad in ("a\nb.bin", "my #1.bin", " lead.bin"):
            with self.subTest(bad=bad), self.assertRaises(UsageError):
                scenario.plan({"load": bad}, "s.json", "s")


class Files(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        (self.root / "scenarios").mkdir()
        (self.root / "scenarios" / "smoke.json").write_text(json.dumps({"seconds": 2}), encoding="utf-8")

    def tearDown(self):
        self.tmp.cleanup()

    def test_find_by_name_or_path(self):
        smoke = (self.root / "scenarios" / "smoke.json").resolve()
        self.assertEqual(scenario.find("smoke", self.root), smoke)
        self.assertEqual(scenario.find("scenarios/smoke.json", self.root), smoke)
        self.assertEqual(scenario.find(str(smoke), self.root), smoke)

    def test_find_lists_what_there_is(self):
        with self.assertRaises(UsageError) as e:
            scenario.find("nosuch", self.root)
        self.assertIn("smoke", str(e.exception))

    def test_load_file(self):
        self.assertEqual(scenario.load_file(self.root / "scenarios" / "smoke.json"), {"seconds": 2})
        bad = self.root / "bad.json"
        bad.write_text('{"seconds": 2,', encoding="utf-8")
        with self.assertRaises(UsageError) as e:
            scenario.load_file(bad)
        self.assertIn("isn't valid JSON: line 1", str(e.exception))


if __name__ == "__main__":
    unittest.main()
