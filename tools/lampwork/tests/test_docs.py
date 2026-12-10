# SPDX-License-Identifier: Apache-2.0
"""lampwork docs: the header parser, the search and the pages, on a small made-up checkout and on this one."""

import tempfile
import unittest
from pathlib import Path

from lampwork import docs
from lampwork.util import CHECKOUT, UsageError

HEADER = """// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>

#define LAMPWORK_DEMO_MAX 8  // the most demos

namespace lampwork {

// How bright a lamp is, 0..1.
float lamp_level(float t, float fade = 0.5f);

/* A lamp on a pole. */
struct Lamp {
    float x = 0, y = 0;  // where it stands
    uint32_t color = 0xFFCC66;

    // Lights it; braces in a default argument aren't a body: {1, 2}.
    void light(float level, const char *why = "{not a body}");

private:
    struct Secret {
        int hidden;
    };
    int count_ = 0;
};

enum Glow : uint8_t {
    GLOW_SOFT,  // a soft glow
    GLOW_HARD,
};

inline int twice(int v) {
    int local = v;
    return local * 2;
}

}  // namespace lampwork
"""

GUIDE = """# The guide

Some words.

## Lamps

Lamps glow; see lamp_level.

## Boats

Boats float.
"""


class FakeCheckout(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        (self.root / "components" / "lampwork").mkdir(parents=True)
        (self.root / "components" / "lampwork" / "lampwork_demo.h").write_text(HEADER, encoding="utf-8")
        (self.root / "README.md").write_text("# Fake Lampwork\n\nA checkout for the tests.\n", encoding="utf-8")

    def tearDown(self):
        self.tmp.cleanup()

    def decls(self):
        return {d.symbol: d for d in docs.declarations(self.root)}

    def test_declarations(self):
        d = self.decls()
        self.assertEqual(d["lampwork::lamp_level"].kind, "function")
        self.assertEqual(d["lampwork::lamp_level"].signature, "float lamp_level(float t, float fade = 0.5f)")
        self.assertEqual(d["lampwork::lamp_level"].line, 10)
        self.assertEqual(d["lampwork::lamp_level"].comment, "How bright a lamp is, 0..1.")
        self.assertEqual(d["lampwork::Lamp"].kind, "struct")
        self.assertEqual(d["lampwork::Lamp"].comment, "A lamp on a pole.")
        self.assertEqual(d["lampwork::Lamp::x"].kind, "field")
        self.assertEqual(d["lampwork::Lamp::x"].comment, "where it stands")
        self.assertEqual(d["lampwork::Lamp::light"].kind, "method")
        self.assertEqual(
            d["lampwork::Lamp::light"].signature, 'void light(float level, const char *why = "{not a body}")'
        )
        self.assertEqual(d["lampwork::Glow"].kind, "enum")
        self.assertEqual(d["lampwork::GLOW_SOFT"].kind, "enumerator")
        self.assertEqual(d["lampwork::twice"].signature, "inline int twice(int v)")
        self.assertEqual(d["LAMPWORK_DEMO_MAX"].kind, "macro")

    def test_private_parts_and_bodies_are_left_out(self):
        names = set(self.decls())
        for hidden in ("lampwork::Lamp::Secret", "lampwork::Lamp::count_", "lampwork::Lamp::Secret::hidden"):
            self.assertNotIn(hidden, names)
        self.assertFalse([n for n in names if n.endswith("local")])

    def test_search_answers_with_declarations(self):
        r = docs.search(self.root, "lamp light")
        self.assertEqual(len([x for x in r["results"] if not x.get("partial")]), 1)
        hit = r["results"][0]
        self.assertEqual(set(hit), {"kind", "symbol", "signature", "file", "line", "snippet"})
        self.assertEqual(hit["symbol"], "lampwork::Lamp::light")
        self.assertEqual(hit["file"], "components/lampwork/lampwork_demo.h")
        self.assertEqual(hit["line"], 18)
        self.assertIn("// Lights it", hit["snippet"])

    def test_search_ranks_the_name_first(self):
        r = docs.search(self.root, "lamp_level")
        self.assertEqual(r["results"][0]["symbol"], "lampwork::lamp_level")

    def test_search_limit_and_nothing_found(self):
        r = docs.search(self.root, "lamp", limit=1)
        self.assertEqual(len(r["results"]), 1)
        self.assertTrue(r["truncated"])
        self.assertEqual(docs.search(self.root, "zzqqx")["results"], [])
        with self.assertRaises(UsageError):
            docs.search(self.root, "  ")

    def test_a_search_with_no_result_for_every_word_gives_the_closest(self):
        r = docs.search(self.root, "how to light a lamp quickly")
        self.assertTrue(r["closest"])
        self.assertEqual(r["results"][0]["symbol"], "lampwork::Lamp::light")
        self.assertIn("closest", docs.format_result(r))
        self.assertNotIn("closest", docs.search(self.root, "lamp light"))

    def test_few_with_every_word_are_followed_by_those_with_some(self):
        (self.root / "docs").mkdir()
        (self.root / "docs" / "guide.md").write_text(GUIDE, encoding="utf-8")
        r = docs.search(self.root, "soft glow")
        first, rest = r["results"][0], r["results"][1:]
        self.assertEqual(first["symbol"], "lampwork::GLOW_SOFT")  # (the one with both words)
        self.assertNotIn("partial", first)
        self.assertTrue(rest and all(x["partial"] for x in rest))
        self.assertEqual([x["symbol"] for x in rest[:3]], ["lampwork::Glow", "lampwork::GLOW_HARD", "Lamps"])
        self.assertIn("(these have only some of 'soft glow')", docs.format_result(r))
        self.assertNotIn("partial", str(docs.search(self.root, "lamp_level")["results"]))  # (one word: no top-up)

    def test_a_header_s_overview(self):
        (self.root / "components" / "lampwork" / "lampwork_land.h").write_text(
            "// SPDX-License-Identifier: Apache-2.0\n// Land for scenes: hills.\n// - Hill: one hill.\n#pragma once\n"
            "namespace lampwork {\nstruct Hill {\n    float h;\n};\n}\n",
            encoding="utf-8",
        )
        listed = docs.docs(self.root)
        self.assertEqual(listed["about"]["components/lampwork/lampwork_land.h"], "Land for scenes: hills.")
        r = docs.search(self.root, "Hill")
        self.assertIn("- Hill: one hill.", r["results"][0]["about"])
        self.assertNotIn("about", r["results"][1:2] and r["results"][1] or {})
        page = docs.docs(self.root, page="lampwork_land.h")
        self.assertIn("struct Hill", page["text"])
        self.assertEqual(page["file"], "components/lampwork/lampwork_land.h")
        searched = docs.docs(self.root, page="lampwork_land.h", query="h")
        self.assertEqual({x["file"] for x in searched["results"]}, {"components/lampwork/lampwork_land.h"})

    def test_pages_without_a_docs_folder(self):
        r = docs.docs(self.root)
        names = [p["name"] for p in r["pages"]]
        self.assertIn("README", names)
        for builtin in ("cli", "scenarios", "checks", "mcp-tools"):
            self.assertIn(builtin, names)
        self.assertEqual(r["headers"], ["components/lampwork/lampwork_demo.h"])
        # each title starts in the same column, however long a page's name ("getting-started", say)
        r["pages"].append({"name": "getting-started", "title": "Getting started", "file": "docs/getting-started.md"})
        listed = docs.format_result(r).split("\n")[1 : len(r["pages"]) + 1]
        starts = {len(line) - len(line.split(None, 1)[1]) for line in listed}
        self.assertEqual(len(starts), 1, listed)

    def test_pages_from_docs(self):
        (self.root / "docs").mkdir()
        (self.root / "docs" / "guide.md").write_text(GUIDE, encoding="utf-8")
        page = docs.docs(self.root, page="guide")
        self.assertEqual((page["file"], page["title"]), ("docs/guide.md", "The guide"))
        r = docs.search(self.root, "boats")
        self.assertEqual(r["results"][0]["kind"], "doc")
        self.assertEqual(r["results"][0]["symbol"], "Boats")
        self.assertEqual(r["results"][0]["file"], "docs/guide.md")
        r = docs.docs(self.root, page="guide", query="lamp")
        self.assertTrue(all(x["file"] == "docs/guide.md" for x in r["results"]))

    def test_the_docs_index_is_not_the_readme(self):
        (self.root / "docs").mkdir()
        (self.root / "docs" / "README.md").write_text("# The docs\n\n- [guide](guide.md)\n", encoding="utf-8")
        all_pages = docs.pages(self.root)
        self.assertEqual(all_pages["index"]["file"], "docs/README.md")
        self.assertEqual(all_pages["README"]["file"], "README.md")

    def test_unknown_page(self):
        with self.assertRaises(UsageError) as e:
            docs.docs(self.root, page="nosuch")
        self.assertIn("README", str(e.exception))


class ThisCheckout(unittest.TestCase):
    def test_the_engine_api_is_found(self):
        r = docs.search(CHECKOUT, "draw_box", limit=3)
        top = r["results"][0]
        self.assertEqual((top["kind"], top["symbol"]), ("function", "lampwork::draw_box"))
        self.assertTrue(top["file"].startswith("components/lampwork/"))
        self.assertIn("draw_box(", top["signature"])

    def test_the_game_interface_is_found(self):
        symbols = [x["symbol"] for x in docs.search(CHECKOUT, "Game step", limit=20)["results"]]
        self.assertIn("lampwork::Game::step", symbols)


if __name__ == "__main__":
    unittest.main()
