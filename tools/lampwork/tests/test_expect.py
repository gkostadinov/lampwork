# SPDX-License-Identifier: Apache-2.0
"""Expectations: parsed from a scenario, then checked against a run's report.json."""

import unittest

from lampwork import expect
from lampwork.scenario import END
from lampwork.util import UsageError

# A report.json as the runner writes it, cut down to what expectations read.
REPORT = {
    "frames_run": 300,
    "over": {"over": True, "frame": 240},
    "end": {
        "frame": 299,
        "hud": {"score": 3, "meter": 0.25, "line": "Lanterns 3", "buttons": [{"label": "Map"}]},
        "menu": {"open": True, "title": "Paused", "rows": [{"row": "Resume"}]},
        "inspect_text": "x=12.5 speed=4.1 mode=climb",
        "inspect": {"x": 12.5, "speed": 4.1, "mode": "climb"},
    },
    "captures": [
        {"frame": 0, "hud": {"score": 0, "meter": 1.0}, "inspect_text": "", "inspect": {}},
        {"frame": 90, "hud": {"score": 1, "meter": 0.75}, "inspect_text": "speed=2", "inspect": {"speed": 2}},
    ],
    "events": {"EV_PICKUP": {"count": 7, "first": [40, 80, 120, 160, 200]}, "EV_POWER": {"count": 1, "first": [210]}},
    "allocations": {"step": {"rest": {"count": 0}}},
}


def check(entries, frames=300, report=REPORT):
    return expect.evaluate(expect.parse(entries, "t.expect", frames), report)


class Parse(unittest.TestCase):
    def test_fields_and_defaults(self):
        x = expect.parse([{"hud": "score", "value": 1}], "t", 300)[0]
        self.assertEqual((x["kind"], x["path"], x["op"], x["frame"], x["value"]), ("hud", "score", "==", END, 1))
        self.assertEqual(x["label"], "hud.score at end == 1")
        e = expect.parse([{"event": "pickup", "by": "2s"}], "t", 300)[0]
        self.assertEqual((e["path"], e["op"], e["value"], e["by"]), ("EV_PICKUP", ">=", 1, 60))
        self.assertEqual(e["label"], "EV_PICKUP count >= 1 by 2s (frame 60)")

    def test_errors(self):
        cases = [
            ([{"hud": "score", ">=": 1}], 'goes in "op"'),
            ([{"hud": "score", "value": 1, "bogus": 2}], 'unknown key "bogus"'),
            ([{"hud": "score"}], "give the value"),
            ([{"hud": "score", "event": "pickup", "value": 1}], "give one of"),
            ([{"hud": "score", "op": "~", "value": 1}], 'op "~"'),
            ([{"hud": "score", "at": "20s", "value": 1}], "after the run's 300 frames"),
            ([{"report": "score", "at": "2s", "value": 1}], 'has no "at"'),
            ([{"event": "EV_NOPE"}], "EV_NOPE"),
            ([{"event": "pickup", "count": -1}], "whole number"),
            ([{"event": "pickup", "op": "contains"}], "an event's count"),
            ([{"over": "yes"}], "true or false"),
            ([{"hud": "score", "value": 1, "by": "2s"}], '"by" is for events'),
            ({"hud": "score"}, "a list"),
            (["score"], "an expectation is an object"),
        ]
        for entries, words in cases:
            with self.subTest(entries=entries), self.assertRaises(UsageError) as e:
                expect.parse(entries, "t.expect", 300)
            self.assertIn(words, str(e.exception))


class Evaluate(unittest.TestCase):
    def test_hud_at_a_time_and_the_end(self):
        r = check(
            [
                {"hud": "score", "op": ">=", "value": 3},
                {"at": "3s", "hud": "score", "value": 1},
                {"at": 0, "hud": "meter", "value": 1},
                {"hud": "line", "op": "contains", "value": "Lanterns"},
                {"hud": "buttons.0.label", "value": "Map"},
                {"hud": "buttons", "value": 1},
            ]
        )
        self.assertEqual([x["ok"] for x in r], [True] * 6, r)
        self.assertEqual(r[1]["frame"], 90)

    def test_failures_say_what_it_was(self):
        r = check([{"hud": "score", "op": ">", "value": 5, "note": "three lanterns"}])[0]
        self.assertFalse(r["ok"])
        self.assertEqual(r["actual"], 3)
        self.assertIn("failed: it was 3", r["detail"])
        self.assertIn("(three lanterns)", r["detail"])

    def test_missing_fields_suggest_names(self):
        r = check([{"hud": "scroe", "value": 1}, {"report": "allocations.play", "value": 0}])
        self.assertIn("did you mean 'score'?", r[0]["detail"])
        self.assertIn("report.allocations (there: step)", r[1]["detail"])
        r = check([{"hud": "buttons.3.label", "value": "x"}])[0]
        self.assertIn("it has 1 items", r["detail"])

    def test_a_time_the_run_never_reached(self):
        report = dict(REPORT, captures=[])
        r = check([{"at": "5s", "hud": "score", "value": 1}], report=report)[0]
        self.assertFalse(r["ok"])
        self.assertIn("the run ended after 300 frames (over at 8s (frame 240))", r["detail"])

    def test_inspect(self):
        r = check(
            [
                {"inspect": "speed", "op": ">", "value": 3},
                {"at": "3s", "inspect": "speed", "op": "<", "value": 3},
                {"inspect": "mode", "value": "climb"},
                {"inspect": "x", "op": ">=", "value": 12},
            ]
        )
        self.assertEqual([x["ok"] for x in r], [True] * 4, r)
        self.assertEqual(r[0]["expect"], "inspect.speed at end > 3")
        self.assertEqual(r[1]["frame"], 90)
        nothing = check([{"at": 0, "inspect": "speed", "value": 1}])[0]
        self.assertFalse(nothing["ok"])
        self.assertIn("inspect() wrote nothing", nothing["detail"])
        missing = check([{"inspect": "sped", "value": 1}])[0]
        self.assertIn("did you mean 'speed'", missing["detail"])
        old = {**REPORT, "end": {"frame": 299, "hud": {}}}
        self.assertIn("build the game again", check([{"inspect": "speed", "value": 1}], report=old)[0]["detail"])
        with self.assertRaises(UsageError) as e:
            expect.parse([{"inspect": "", "value": 1}], "t", 300)
        self.assertIn('e.g. "speed"', str(e.exception))

    def test_inspect_keys_with_dots_and_a_cut_readout(self):
        end = {"frame": 299, "hud": {}, "inspect_text": "pos.x=1.5 k=1", "inspect": {"pos.x": 1.5, "k": 1}}
        dotted = check([{"inspect": "pos.x", "value": 1.5}], report={**REPORT, "end": end})[0]
        self.assertTrue(dotted["ok"], dotted)
        cut = {**end, "inspect_cut": True}
        lost = check([{"inspect": "tail", "value": 9}], report={**REPORT, "end": cut})[0]
        self.assertFalse(lost["ok"])
        self.assertIn("cut there (inspect_cut)", lost["detail"])
        whole = check([{"inspect": "tail", "value": 9}], report={**REPORT, "end": end})[0]
        self.assertNotIn("inspect_cut", whole["detail"])

    def test_menu(self):
        r = check([{"menu": "title", "value": "Paused"}, {"menu": "rows.0.row", "value": "Resume"}])
        self.assertTrue(all(x["ok"] for x in r), r)
        report = dict(REPORT, end={"frame": 299, "hud": {}})
        self.assertIn("no menu", check([{"menu": "open", "value": True}], report=report)[0]["detail"])

    def test_events(self):
        r = check(
            [
                {"event": "EV_PICKUP", "count": 7},
                {"event": "pickup", "count": 2, "by": "3s"},
                {"event": "EV_PICKUP", "op": "==", "count": 3, "by": "4s"},
                {"event": "EV_HIT", "op": "==", "count": 0},
                {"event": "power", "count": 1, "by": "5s"},
            ]
        )
        self.assertEqual([x["ok"] for x in r], [True, True, True, True, False], r)
        self.assertEqual(r[4]["actual"], 0)
        self.assertIn("count >= 2", r[1]["detail"])  # (an event's count is at least, by default)

    def test_events_by_a_frame_count_past_the_first_five(self):
        tallied = dict(
            REPORT, events={"EV_PICKUP": {"count": 14, "first": [75, 195, 366, 515, 635], "by": {"1650": 13}}}
        )
        r = check([{"event": "pickup", "count": 10, "by": "55s"}], frames=1800, report=tallied)
        self.assertTrue(r[0]["ok"], r)
        self.assertEqual(r[0]["actual"], 13)
        # a report from a runner that kept no tally of that frame says so, not "it was 5"
        r = check([{"event": "pickup", "count": 10, "by": "55s"}], frames=1800)
        self.assertFalse(r[0]["ok"])
        self.assertIn("build the game again", r[0]["detail"])

    def test_contains_takes_text(self):
        with self.assertRaises(UsageError) as e:
            expect.parse([{"hud": "line", "op": "contains", "value": True}], "t.expect", 300)
        self.assertIn("contains", str(e.exception))
        r = check([{"hud": "line", "op": "contains", "value": 3}])  # (a number in a text: a result, not a crash)
        self.assertFalse(r[0]["ok"])
        self.assertIn('give "3"', r[0]["detail"])
        self.assertTrue(check([{"hud": "line", "op": "contains", "value": "Lanterns"}])[0]["ok"])

    def test_after_a_shortened_run_s_end(self):
        dropped = []
        parsed = expect.parse(
            [{"at": "2s", "hud": "score", "value": 0}, {"at": "20s", "hud": "score", "value": 9}], "t", 90, dropped
        )
        self.assertEqual(len(parsed), 1)
        self.assertEqual(len(dropped), 1)
        self.assertIn("20s", dropped[0])

    def test_over(self):
        r = check([{"over": True}, {"over": True, "by": "10s"}, {"over": True, "by": "5s"}, {"over": False}])
        self.assertEqual([x["ok"] for x in r], [True, True, False, False], r)

    def test_report_fields(self):
        r = check(
            [{"report": "allocations.step.rest.count", "value": 0}, {"report": "frames_run", "op": "<", "value": 301}]
        )
        self.assertTrue(all(x["ok"] for x in r), r)


class Compare(unittest.TestCase):
    def test_numbers(self):
        self.assertTrue(expect.compare(0.1 + 0.2, "==", 0.3))
        self.assertTrue(expect.compare(2, "!=", 3))
        self.assertTrue(expect.compare(2, "<=", 2))
        self.assertFalse(expect.compare("2", ">", 1))
        self.assertFalse(expect.compare(True, ">", 0))

    def test_lists_compare_by_length_with_a_number(self):
        self.assertTrue(expect.compare([1, 2], "==", 2))
        self.assertTrue(expect.compare([1, 2], "contains", 2))
        self.assertTrue(expect.compare([1, 2], "==", [1, 2]))

    def test_text(self):
        self.assertTrue(expect.compare("Night fell", "contains", "Night"))
        self.assertFalse(expect.compare(None, "contains", "x"))
        self.assertTrue(expect.compare("a", "==", "a"))


class Dig(unittest.TestCase):
    def test_paths(self):
        obj = {"a": [{"b": 1}]}
        self.assertEqual(expect.dig(obj, "a.0.b"), 1)
        for path in ("a.1.b", "a.0.c", "x", "a.0.b.c"):
            with self.subTest(path=path), self.assertRaises(KeyError):
                expect.dig(obj, path)


if __name__ == "__main__":
    unittest.main()
