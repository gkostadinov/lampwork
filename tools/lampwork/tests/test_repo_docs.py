# SPDX-License-Identifier: Apache-2.0
"""The checkout's own docs: quoted code matches its file, relative links and pictures resolve, every picture in
docs/media is shown somewhere, llms.txt and the Agent Skill keep their formats, and tools/media/make_media.py still
reads the engine's font."""

import importlib.util
import re
import unittest
from pathlib import Path
from typing import Dict, Iterator, List, Set, Tuple

from lampwork.util import CHECKOUT

# The Markdown files that are docs of the checkout (not a template's, whose links are a future project's).
PATTERNS = (
    "*.md",
    "docs/*.md",
    "skills/*/SKILL.md",
    "components/*/README.md",
    "components/*/test_apps/*/README.md",
    "boards/**/README.md",
    "examples/**/README.md",
    "tools/*/README.md",
)
SKIP = re.compile(r"^(build|cmake-build|managed_components|runs$|\.)")
QUOTE = re.compile(r"^<!--\s*quote:\s*(\S+)\s*-->\s*$")
LINK = re.compile(r"\[[^\]]*\]\(([^)\s]+)(?:\s+\"[^\"]*\")?\)|\bsrc=\"([^\"]+)\"")


def doc_files() -> List[Path]:
    found: Set[Path] = set()
    for pattern in PATTERNS:
        for f in CHECKOUT.glob(pattern):
            if f.is_file() and not any(SKIP.match(p) for p in f.relative_to(CHECKOUT).parts[:-1]):
                found.add(f)
    found.add(CHECKOUT / "llms.txt")
    return sorted(found)


def prose(text: str) -> Iterator[Tuple[int, str]]:
    """A page's lines outside fenced code, with inline code taken out: (line number, line)."""
    fence = ""
    for n, line in enumerate(text.split("\n"), 1):
        m = re.match(r"^\s*(```+|~~~+)", line)
        if m:
            if not fence:
                fence = m.group(1)
            elif m.group(1).startswith(fence):
                fence = ""
            continue
        if not fence:
            yield n, re.sub(r"`[^`]*`", "", line)


def slug(heading: str) -> str:
    """GitHub's anchor for a heading."""
    text = re.sub(r"[`*_]|<[^>]+>", "", heading.strip()).lower()
    return re.sub(r" ", "-", re.sub(r"[^\w\- ]", "", text))


def anchors(page: Path) -> Set[str]:
    return {
        slug(line.lstrip("#")) for _, line in prose(page.read_text(encoding="utf-8")) if re.match(r"^#{1,6}\s", line)
    }


def links(page: Path) -> Iterator[Tuple[int, str]]:
    for n, line in prose(page.read_text(encoding="utf-8")):
        for m in LINK.finditer(line):
            yield n, m.group(1) or m.group(2)


class QuotedCode(unittest.TestCase):
    def quotes(self, page: Path) -> List[Tuple[int, str, List[str]]]:
        """Each <!-- quote: PATH --> and the fenced block right after it: (line, PATH, the block's lines)."""
        lines = page.read_text(encoding="utf-8").split("\n")
        found = []
        for i, line in enumerate(lines):
            m = QUOTE.match(line)
            if not m:
                continue
            self.assertTrue(
                i + 1 < len(lines) and lines[i + 1].startswith("```"),
                f"{page.name}:{i + 1}: a quote marker must sit on the line before a fenced block",
            )
            end = next((j for j in range(i + 2, len(lines)) if lines[j].startswith("```")), None)
            self.assertIsNotNone(end, f"{page.name}:{i + 2}: the quoted block never ends")
            found.append((i + 1, m.group(1), lines[i + 2 : end]))
        return found

    def test_quoted_code_is_the_files_own(self):
        seen = 0
        for page in doc_files():
            for line, path, block in self.quotes(page):
                seen += 1
                source = (page.parent / path) if path.startswith(".") else (CHECKOUT / path)
                self.assertTrue(source.is_file(), f"{page.relative_to(CHECKOUT)}:{line}: no such file {path}")
                have = source.read_text(encoding="utf-8").split("\n")
                at = [k for k in range(len(have) - len(block) + 1) if have[k : k + len(block)] == block]
                self.assertTrue(
                    block and at,
                    f"{page.relative_to(CHECKOUT)}:{line}: the block quoted from {path} is not that file's lines "
                    "(copy it again from the file)",
                )
        self.assertGreater(seen, 0, "README.md quotes the hello example: its marker is missing")


class Links(unittest.TestCase):
    def test_relative_links_and_pictures_resolve(self):
        bad = []
        for page in doc_files():
            for line, target in links(page):
                if re.match(r"^[a-z][a-z0-9+.-]*:", target) or target.startswith("#") and page.suffix != ".md":
                    continue
                path, _, anchor = target.partition("#")
                dest = (page.parent / path).resolve() if path else page
                where = f"{page.relative_to(CHECKOUT)}:{line}: {target}"
                if not dest.exists():
                    bad.append(where + " (no such file)")
                elif anchor and dest.suffix == ".md" and anchor not in anchors(dest):
                    bad.append(where + " (no such heading)")
        self.assertEqual(bad, [])

    def test_every_picture_in_docs_media_is_shown(self):
        shown: Set[Path] = set()
        for page in doc_files():
            for _, target in links(page):
                if not re.match(r"^[a-z][a-z0-9+.-]*:", target):
                    shown.add((page.parent / target.partition("#")[0]).resolve())
        media = sorted(p for p in (CHECKOUT / "docs" / "media").glob("*") if p.suffix in (".png", ".gif", ".webp"))
        self.assertTrue(media)
        self.assertEqual([p.name for p in media if p.resolve() not in shown], [])


class SameLoop(unittest.TestCase):
    """docs/agents.md, the Agent Skill and the templates' AGENTS.md (copied into every new project) tell the loop in
    the same words (AGENTS.md, "Docs"), and a template's pages hold for a project made from a checkout and for one made
    by an installed lampwork or uvx, which records no checkout and may have no .mcp.json."""

    JSON = "Every command takes `--json` (`mcp` only with `--setup`)"
    STALE = ("but `mcp`", "in that checkout", "python3 <checkout>", "this folder's `.mcp.json` starts")

    def flat(self, path: Path) -> str:
        return " ".join(path.read_text(encoding="utf-8").split())

    def test_the_same_words(self):
        for page in (CHECKOUT / "docs" / "agents.md", CHECKOUT / "skills" / "lampwork" / "SKILL.md"):
            self.assertIn(self.JSON, self.flat(page), page.name)
        found = sorted((CHECKOUT / "tools" / "lampwork" / "templates").glob("*/AGENTS.md"))
        self.assertEqual(len(found), 4)
        for page in found:
            text = self.flat(page)
            where = page.relative_to(CHECKOUT).as_posix()
            self.assertIn(self.JSON, text, where)
            self.assertIn("`lampwork mcp --setup`", text, where)
            for page_text in (text, self.flat(page.with_name("README.md"))):
                self.assertIn("when a Lampwork checkout made the project", page_text, where)
                self.assertEqual([s for s in self.STALE if s in page_text], [], where)


class Formats(unittest.TestCase):
    def test_llms_txt(self):
        """llmstxt.org: a title, a quoted summary, then sections of links."""
        lines = (CHECKOUT / "llms.txt").read_text(encoding="utf-8").split("\n")
        self.assertTrue(lines[0].startswith("# ") and len(lines[0]) > 2)
        first = next(line for line in lines[1:] if line.strip())
        self.assertTrue(first.startswith("> "), "the summary, a > quote, comes right after the title")
        sections: Dict[str, int] = {}
        current = ""
        for line in lines:
            if line.startswith("## "):
                current = line[3:].strip()
                sections[current] = 0
            elif current and line.startswith("- "):
                self.assertRegex(line, r"^- \[[^\]]+\]\([^)\s]+\)(: .+)?$")
                sections[current] += 1
        self.assertIn("Docs", sections)
        self.assertTrue(all(sections.values()), f"a section with no links: {sections}")

    def test_skill_frontmatter(self):
        for skill in sorted((CHECKOUT / "skills").glob("*/SKILL.md")):
            text = skill.read_text(encoding="utf-8")
            m = re.match(r"^---\n(.*?)\n---\n", text, re.S)
            self.assertIsNotNone(m, f"{skill}: YAML frontmatter between --- lines first")
            fields = dict(re.findall(r"^([a-z_-]+):\s*(.*)$", m.group(1), re.M))
            name, description = fields.get("name", ""), fields.get("description", "")
            self.assertEqual(name, skill.parent.name)
            self.assertRegex(name, r"^[a-z0-9]+(-[a-z0-9]+)*$")
            self.assertLessEqual(len(name), 64)
            self.assertTrue(description and len(description) <= 1024, "a description of 1 to 1024 characters")
            self.assertNotRegex(description, r"[<>]")
            self.assertIn("Use when", description, "the description says when to use the skill")


class MediaScript(unittest.TestCase):
    def test_reads_the_engines_font(self):
        """make_media.py draws the social preview's words in the engine's font, read from the glyph pictures in
        lampwork_font.cpp: a change to that table's shape shows up here, not at the next release's pictures."""
        spec = importlib.util.spec_from_file_location("make_media", CHECKOUT / "tools" / "media" / "make_media.py")
        media = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(media)
        glyphs = media.engine_font()
        self.assertEqual(len(glyphs), 99)
        self.assertEqual(glyphs[0][0], 3, "the space is 3 pixels wide")
        self.assertEqual(glyphs[ord("M") - 32][0], 5)
        self.assertTrue(all(len(pic) == 9 and all(len(row) == 5 for row in pic) for _, pic in glyphs))
        w, h, mask = media.text_mask("Lampwork 3D", "small", 2)
        self.assertEqual((h, len(mask)), (18, w * h))
        self.assertTrue(set(mask) == {0, 255})
        big_w, big_h, _ = media.text_mask("Lampwork 3D", "large", 1)
        self.assertEqual((big_w, big_h), (w, 18), "the large face is the small one doubled, its gap too")


if __name__ == "__main__":
    unittest.main()
