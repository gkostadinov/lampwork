# SPDX-License-Identifier: Apache-2.0
"""lampwork docs: the checkout's pages (README.md, AGENTS.md, docs/*.md with docs/README.md as index, and the tools' own
pages on scenarios, checks, this command line and its MCP server's tools), and a search over the public headers that answers with declarations and the
comments above them, so an agent reads the engine as it is rather than from memory.

A search result: {kind, symbol, signature, file, line, snippet}. kind is struct, class, enum, enumerator, function,
method, field, constant, variable, type or macro for a declaration; doc for a section of a page. The first result from
each header also has "about": the overview comment at the top of that header. A search needs every word; when nothing
has them all, the results that have the most of them come back, marked "closest".
"""

from __future__ import annotations

import re
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Any, Dict, Iterator, List, Optional, Tuple

from .util import UsageError

DEFAULT_LIMIT = 8
THIN = 3  # fewer results with every word than this: those with some of the words follow them (partial)
SNIPPET_LINES = 10
ABOUT_LINES = 12  # (of a header's overview, given with its first result)
# The headers a game uses: the engine's, and the one that names a game to the tools.
HEADER_GLOBS = ("components/lampwork/*.h", "tools/runner/lampwork_game.h")

_ID = re.compile(r"[A-Za-z_]\w*")
_QUALIFIERS = re.compile(r"^(?:\s|const\b|override\b|final\b|noexcept\b|volatile\b|&|->\s*[\w:<>*&\s]+)*$")
_SKIP_START = ("static_assert", "friend", "using namespace", "template class", "extern template")
# Words a question has that no declaration does (left out of a search that found nothing with every word).
STOP_WORDS = {"a", "an", "and", "the", "to", "of", "in", "on", "for", "with", "how", "do", "i", "is", "can", "what"}


@dataclass
class Decl:
    kind: str
    symbol: str
    signature: str
    file: str
    line: int
    snippet: str
    comment: str = ""


@dataclass
class _Scope:
    kind: str  # namespace, struct, enum, body (a function's), init (a braced initializer), extern
    name: str = ""
    public: bool = True
    scoped_enum: bool = False
    visible: bool = True  # (inside a public part all the way up)


def _clean(text: str) -> Tuple[str, str, Dict[int, str], List[Tuple[int, str, str]]]:
    """The code with comments, literals' contents and preprocessor lines blanked (same length, newlines kept); the same
    with the literals kept (for signatures); each line's comment text; and the #defines (line, name, text)."""
    out = list(text)
    kept: List[Tuple[int, int]] = []
    comments: Dict[int, str] = {}
    defines: List[Tuple[int, str, str]] = []
    i, n, line = 0, len(text), 1
    at_line_start = True

    def blank(a: int, b: int) -> None:
        for k in range(a, b):
            if out[k] != "\n":
                out[k] = " "

    while i < n:
        c = text[i]
        if c == "\n":
            line += 1
            at_line_start = True
            i += 1
            continue
        if at_line_start and c == "#":
            j = i
            while j < n and (text[j] != "\n" or text[j - 1] == "\\"):
                j += 1
            directive = text[i:j]
            m = re.match(r"#\s*define\s+(\w+)", directive)
            if m:
                defines.append((line, m.group(1), directive))
            blank(i, j)
            line += directive.count("\n")
            i = j
            continue
        if not c.isspace():
            at_line_start = False
        if text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            comments[line] = (comments.get(line, "") + " " + text[i + 2 : j].strip()).strip()
            blank(i, j)
            i = j
            continue
        if text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            for k, part in enumerate(text[i + 2 : j - 2].split("\n")):
                part = part.strip().lstrip("*").strip()
                if part:
                    comments[line + k] = (comments.get(line + k, "") + " " + part).strip()
            line_end = line + text[i:j].count("\n")
            blank(i, j)
            line = line_end
            i = j
            continue
        if c in "\"'":
            j = i + 1
            while j < n and text[j] != c and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            kept.append((i + 1, min(j, n)))
            i = j + 1
            continue
        i += 1
    with_literals = list(out)
    for a, b in kept:
        for k in range(a, b):
            with_literals[k] = text[k]
        for k in range(a, b):
            out[k] = " " if out[k] != "\n" else "\n"
    return "".join(out), "".join(with_literals), comments, defines


def _comment_above(lines: List[str], comments: Dict[int, str], line: int) -> Tuple[str, int]:
    """The comment lines right above line (no blank line between): their text, and the first one's number."""
    first = line
    k = line - 1
    while k >= 1 and lines[k - 1].strip().startswith(("//", "/*", "*")) and k in comments:
        first = k
        k -= 1
    return " ".join(comments[j] for j in range(first, line)), first


def _top_level_paren(head: str) -> int:
    """Where the first '(' outside template brackets is, or -1."""
    angle = 0
    for i, c in enumerate(head):
        if c == "<":
            angle += 1
        elif c == ">" and angle:
            angle -= 1
        elif c == "(" and angle == 0:
            return i
    return -1


def _matching(head: str, start: int) -> int:
    depth = 0
    for i in range(start, len(head)):
        if head[i] == "(":
            depth += 1
        elif head[i] == ")":
            depth -= 1
            if depth == 0:
                return i
    return -1


def _function_name(head: str, paren: int) -> str:
    before = head[:paren].rstrip()
    m = re.search(r"(operator\s*(?:\(\)|\[\]|[^\s\w(]+)|~?[A-Za-z_]\w*)$", before)
    return re.sub(r"\s+", "", m.group(1)) if m else ""


def _is_function_body(head: str) -> bool:
    """Whether a '{' after head opens a function's body (not a braced initializer)."""
    paren = _top_level_paren(head)
    if paren < 0 or "=" in head[:paren].replace("==", "").replace("operator=", ""):
        return False
    close = _matching(head, paren)
    if close < 0:
        return False
    rest = head[close + 1 :]
    return bool(_QUALIFIERS.match(rest)) or rest.lstrip().startswith(":")


def _signature(head: str) -> str:
    """A declaration's text on one line, without a constructor's initializer list or a default body."""
    paren = _top_level_paren(head)
    close = _matching(head, paren) if paren >= 0 else -1
    if close >= 0:
        rest = head[close + 1 :]
        m = re.match(r"^((?:\s|const\b|override\b|final\b|noexcept\b|volatile\b|&|->\s*[\w:<>*&\s]+?)*)", rest)
        head = head[: close + 1] + (m.group(1) if m else "")
    return re.sub(r"\s+", " ", head).strip()


class _Parser:
    def __init__(self, path: Path, shown: str):
        self.raw = path.read_text(encoding="utf-8", errors="replace")
        self.lines = self.raw.split("\n")
        self.code, self.text, self.comments, self.defines = _clean(self.raw)
        self.shown = shown
        self.decls: List[Decl] = []
        self.scopes: List[_Scope] = [_Scope("namespace")]
        self.line_at: List[int] = []
        line = 1
        for ch in self.code:
            self.line_at.append(line)
            if ch == "\n":
                line += 1

    def qualified(self, name: str) -> str:
        parts = [s.name for s in self.scopes if s.name and (s.kind != "enum" or s.scoped_enum)]
        return "::".join(parts + [name]) if name else "::".join(parts)

    def add(self, kind: str, name: str, signature: str, start: int, end: int) -> None:
        comment, first = _comment_above(self.lines, self.comments, start)
        trailing = " ".join(self.comments[k] for k in range(start, end + 1) if k in self.comments and k >= start)
        if trailing and not self.lines[start - 1].strip().startswith("//"):
            comment = (comment + " " + trailing).strip()
        body = self.lines[first - 1 : min(end, start + SNIPPET_LINES - 1)]
        if end > start + SNIPPET_LINES - 1:
            body.append("    ...")
        self.decls.append(
            Decl(kind, self.qualified(name), signature, self.shown, start, "\n".join(body).rstrip(), comment.strip())
        )

    def public(self) -> bool:
        top = self.scopes[-1]
        return top.visible and (top.kind != "struct" or top.public)

    def push(self, scope: _Scope) -> None:
        scope.visible = self.public()
        self.scopes.append(scope)

    def statement(self, begin: int, end: int) -> None:
        """A statement ending in ';' (or an enumerator) at a declaration scope."""
        text = self.code[begin:end]
        top = self.scopes[-1]
        while True:  # (access specifiers: they end at their colon, not at a ';')
            m = re.match(r"\s*(public|private|protected)\s*:(?!:)", text)
            if not m:
                break
            if top.kind == "struct":
                top.public = m.group(1) == "public"
            begin += m.end()
            text = text[m.end() :]
        stripped = text.strip()
        sig = re.sub(r"\s+", " ", self.text[begin:end]).strip()  # (the same, its literals kept)
        if not stripped or top.kind in ("body", "init") or not self.public():
            return
        lead = len(text) - len(text.lstrip())
        start_line = self.line_at[begin + lead] if begin + lead < len(self.line_at) else self.line_at[-1]
        end_line = self.line_at[max(begin, end - 1)]
        one = re.sub(r"\s+", " ", stripped)
        if top.kind == "enum":
            m = _ID.match(one)  # (an enum's scope is visible when the enum is)
            if m:
                self.add("enumerator", m.group(0), sig, start_line, end_line)
            return
        if one.startswith(_SKIP_START) or len(one.split()) < 2 and not one.startswith("using"):
            return
        if one.startswith("using "):
            m = re.match(r"using\s+(\w+)\s*=", one)
            if m:
                self.add("type", m.group(1), sig, start_line, end_line)
            return
        if one.startswith("typedef "):
            names = _ID.findall(one)
            self.add("type", names[-1] if names else "", sig, start_line, end_line)
            return
        if re.match(r"^(?:template\s*<.*>\s*)?(struct|class|union|enum)\b[^({=]*$", one):
            m = re.match(r"^(?:template\s*<.*>\s*)?(struct|class|union|enum)(?:\s+class)?\s+(\w+)", one)
            if m:  # (a forward declaration)
                self.add("class" if m.group(1) == "class" else m.group(1), m.group(2), sig, start_line, end_line)
            return
        in_type = top.kind == "struct"
        paren = _top_level_paren(one)
        eq = one.find("=")
        brace = one.find("{")
        first_init = min(x for x in (eq, brace, len(one)) if x >= 0)
        if paren >= 0 and paren < first_init:
            if one[paren + 1 :].lstrip().startswith("*"):  # a pointer to a function
                m = re.search(r"\(\s*\*\s*(\w+)\s*\)", one)
                self.add("field" if in_type else "variable", m.group(1) if m else "", sig, start_line, end_line)
                return
            name = _function_name(one, paren)
            self.add("method" if in_type else "function", name, _signature(sig), start_line, end_line)
            return
        m = re.search(r"([A-Za-z_]\w*)\s*(?:\[[^\]]*\]\s*)*(?=[=,{;]|$)", one)
        name = m.group(1) if m else ""
        kind = "field" if in_type else ("constant" if re.search(r"\b(constexpr|const)\b", one) else "variable")
        self.add(kind, name, sig, start_line, end_line)

    def open_brace(self, begin: int, at: int) -> int:
        """A '{' at a declaration scope: what it opens; returns where the next statement starts."""
        head = self.code[begin:at]
        top = self.scopes[-1]
        while True:
            m = re.match(r"\s*(public|private|protected)\s*:(?!:)", head)
            if not m:
                break
            if top.kind == "struct":
                top.public = m.group(1) == "public"
            begin += m.end()
            head = head[m.end() :]
        one = re.sub(r"\s+", " ", head).strip()
        sig = re.sub(r"\s+", " ", self.text[begin:at]).strip()  # (the same, its literals kept)
        lead = len(head) - len(head.lstrip())
        start_line = self.line_at[begin + lead] if one else self.line_at[at]
        end_line = self.line_at[at]
        visible = self.public()
        m = re.match(r"^namespace\s*(\w*)", one)
        if m or not one:
            self.push(_Scope("namespace" if m else "body", m.group(1) if m else ""))
            return at + 1
        if one.startswith('extern "') or one.startswith("extern  "):
            self.push(_Scope("extern"))
            return at + 1
        m = re.match(r"^(?:template\s*<.*>\s*)?(struct|class|union)\s+(\w+)?", one)
        if m and _top_level_paren(one) < 0:
            name = m.group(2) or ""
            if visible and name:
                self.add("class" if m.group(1) == "class" else "struct", name, one, start_line, end_line)
            self.push(_Scope("struct", name, public=m.group(1) != "class"))
            return at + 1
        m = re.match(r"^(?:typedef\s+)?enum\b(\s+class\b|\s+struct\b)?\s*(\w*)", one)
        if m:
            name = m.group(2) if m.group(2) not in ("", None) else ""
            if visible:
                self.add("enum", name, one, start_line, end_line)
            self.push(_Scope("enum", name, scoped_enum=bool(m.group(1))))
            return at + 1
        if _is_function_body(one):
            if visible:
                paren = _top_level_paren(one)
                kind = "method" if top.kind == "struct" else "function"
                self.add(kind, _function_name(one, paren), _signature(sig), start_line, end_line)
            self.push(_Scope("body"))
            return at + 1
        self.push(_Scope("init"))
        return -1  # (the statement goes on after the initializer)

    def parse(self) -> List[Decl]:
        code = self.code
        begin = 0
        i = 0
        while i < len(code):
            c = code[i]
            top = self.scopes[-1]
            if top.kind in ("body", "init"):
                if c == "{":
                    self.scopes.append(_Scope(top.kind))
                elif c == "}":
                    self.scopes.pop()
                    if top.kind == "body" and self.scopes[-1].kind not in ("body", "init"):
                        begin = i + 1
                i += 1
                continue
            if c == "{":
                nxt = self.open_brace(begin, i)
                if nxt >= 0:
                    begin = nxt
            elif c == "}":
                if top.kind == "enum":
                    self.statement(begin, i)
                if len(self.scopes) > 1:
                    self.scopes.pop()
                begin = i + 1
            elif c == ";":
                self.statement(begin, i)
                begin = i + 1
            elif c == "," and top.kind == "enum":
                self.statement(begin, i)
                begin = i + 1
            i += 1
        for line, name, text in self.defines:
            if name.isupper() and not name.startswith("LAMPWORK_FRAME") or name.startswith("LAMPWORK_GAME"):
                comment, first = _comment_above(self.lines, self.comments, line)
                sig = re.sub(r"\s*\\\n\s*", " ", text).strip()
                sig = sig[:160] + (" ..." if len(sig) > 160 else "")
                body = self.lines[first - 1 : line + min(SNIPPET_LINES, text.count("\n") + 1) - 1]
                self.decls.append(Decl("macro", name, sig, self.shown, line, "\n".join(body), comment))
        return self.decls


_CACHE: Dict[Tuple[str, float], List[Decl]] = {}  # (path, mtime): declarations; headers rarely change


def header_files(checkout: Path) -> List[Path]:
    """The headers a game uses."""
    return [path for pattern in HEADER_GLOBS for path in sorted(checkout.glob(pattern))]


def declarations(checkout: Path) -> List[Decl]:
    """Every public declaration in the headers a game uses."""
    out: List[Decl] = []
    for path in header_files(checkout):
        key = (str(path), path.stat().st_mtime)
        if key not in _CACHE:
            _CACHE[key] = _Parser(path, path.relative_to(checkout).as_posix()).parse()
        out.extend(_CACHE[key])
    return out


def overview(path: Path) -> str:
    """A header's overview: the comment at its top (after the licence line), as written."""
    lines = []
    try:
        text = path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return ""
    for raw in text.split("\n"):
        line = raw.strip()
        if not line.startswith("//"):
            break
        if "SPDX-License-Identifier" in line:
            continue
        lines.append(line[2:].strip())
    return "\n".join(lines).strip()


def about(path: Path) -> str:
    """What a header holds, in a line: its overview's first sentence (up to a list or a colon that opens one)."""
    words: List[str] = []
    for line in overview(path).split("\n"):
        if not line or (words and line.startswith("- ")):
            break
        words.append(line)
        if line.endswith((".", ":")):
            break
    text = " ".join(words)
    m = re.search(r"(?<=[a-z0-9)])\. ", text)
    if m:
        text = text[: m.start() + 1]
    text = text.rstrip(":")
    return text if len(text) <= 160 else text[:157].rstrip() + "..."


# ---- pages --------------------------------------------------------------------------------------------------------


def _builtin_pages() -> Dict[str, Tuple[str, str]]:
    """The tools' own pages (name: (title, text)), for a checkout whose docs/ doesn't have them yet."""
    # imported here: these modules use this one
    from . import checks, cli, expect, mcp_server, scenario

    rows = "\n".join(f"| `{c.name}` | {'full' if c.full else 'quick'} | {c.requires} |" for c in checks.CHECKS)
    usage = "\n".join(f"```\n{h.rstrip()}\n```\n" for h in cli.helps())
    return {
        "cli": ("The lampwork command line", "# The lampwork command line\n\n" + (cli.__doc__ or "") + "\n" + usage),
        "scenarios": (
            "Scenarios",
            "# Scenarios\n\n" + (scenario.__doc__ or "") + "\n## Expectations\n\n" + (expect.__doc__ or ""),
        ),
        "checks": (
            "Checks",
            "# Checks\n\n"
            + (checks.__doc__ or "")
            + "\n| Check | Set | What it requires |\n|---|---|---|\n"
            + rows
            + "\n",
        ),
        "mcp-tools": ("The MCP server's tools, prompt and resources", mcp_server.docs_page()),
    }


def pages(checkout: Path) -> Dict[str, Dict[str, Any]]:
    """The pages there are: name: {file, title, text}. A page is named by its file's stem, but docs/README.md, the docs'
    index, is "index" (README is the checkout's own)."""
    found: Dict[str, Dict[str, Any]] = {}
    files = [checkout / "README.md", checkout / "AGENTS.md", *sorted((checkout / "docs").glob("*.md"))]
    for f in files:
        if f.is_file():
            text = f.read_text(encoding="utf-8", errors="replace")
            m = re.search(r"^#\s+(.+)$", text, re.M)
            name = "index" if f.parent != checkout and f.stem == "README" else f.stem
            found[name] = {
                "file": f.relative_to(checkout).as_posix(),
                "title": m.group(1).strip() if m else f.stem,
                "text": text,
            }
    for name, (title, text) in _builtin_pages().items():
        found.setdefault(name, {"file": "built in", "title": title, "text": text})
    return found


def _sections(text: str) -> Iterator[Tuple[int, str, str]]:
    """A page's sections: (line, heading, text)."""
    line, heading, body = 1, "", []
    for n, raw in enumerate(text.split("\n"), 1):
        if re.match(r"^#{1,6}\s", raw):
            if body or heading:
                yield line, heading, "\n".join(body)
            line, heading, body = n, raw.lstrip("#").strip(), []
        else:
            body.append(raw)
    yield line, heading, "\n".join(body)


# ---- search -------------------------------------------------------------------------------------------------------


def _terms(query: str) -> List[str]:
    return [t.lower() for t in re.findall(r"[A-Za-z0-9_:.]+", query) if t.strip(":.")]


def _score_decl(d: Decl, q: str, terms: List[str], loose: bool = False) -> int:
    """How well a declaration matches: 0 when a word misses (loose: each word found is worth far more than the rest,
    so the results with the most words come first)."""
    name = d.symbol.split("::")[-1].lower()
    sym, sig, com, file = d.symbol.lower(), d.signature.lower(), d.comment.lower(), d.file.lower()
    score = 0
    if name == q:
        score += 100
    elif sym.endswith("::" + q) or sym == q:
        score += 90
    elif q in sym:
        score += 40
    for t in terms:
        hit = False
        if t == name:
            score, hit = score + 20, True
        elif t in name or t in sym:
            score, hit = score + 10, True
        if t in sig:
            score, hit = score + 4, True
        if t in com:
            score, hit = score + 2 * min(3, com.count(t)), True
        if t in file:  # (loose: not a word found on its own, as every header is lampwork_*.h)
            score, hit = score + 1, hit or not loose
        if hit:
            score += 1000 if loose else 0
        elif not loose:
            return 0
    if score and d.kind in ("struct", "class", "function", "enum"):
        score += 1
    return score


def _score_section(heading: str, body: str, q: str, terms: List[str], loose: bool = False) -> int:
    h, b = heading.lower(), body.lower()
    score = 30 if q and q in h else 0
    for t in terms:
        if t not in h and t not in b:
            if not loose:
                return 0
            continue
        score += 8 * (t in h) + min(5, b.count(t)) + (1000 if loose else 0)
    return score


def _header(checkout: Path, page: str) -> Optional[Path]:
    """A public header named as a page: "lampwork_terrain.h" (or its path in the checkout)."""
    for path in header_files(checkout):
        if page in (path.name, path.relative_to(checkout).as_posix()):
            return path
    return None


def search(checkout: Path, query: str, limit: int = DEFAULT_LIMIT, page: Optional[str] = None) -> Dict[str, Any]:
    """Declarations and page sections that match query, best first (page: only that page's, or that header's)."""
    q = query.strip().lower()
    terms = _terms(query)
    if not terms:
        raise UsageError("--query: give a word to look for, e.g. draw_box or Hud meter")
    all_pages = pages(checkout)
    header = _header(checkout, page) if page is not None and page not in all_pages else None
    if page is not None and page not in all_pages and header is None:
        raise UsageError(_no_page(checkout, page, all_pages))
    found = _search(checkout, q, terms, page, header, all_pages, loose=False)
    kept = [t for t in terms if t not in STOP_WORDS] or terms
    closest = False
    if not found:
        found = _search(checkout, q, kept, page, header, all_pages, loose=True)
        closest = bool(found) and len(terms) > 1
    elif len(found) < THIN and len(kept) > 1:
        # few have every word ("water sea": two built-in pages, by a template's blurb): those with some of the words
        # follow them, marked partial, so the headers' answers aren't crowded out
        have = {(x["file"], x["line"], x["symbol"]) for _, _, x in found}
        found = [(s + 1_000_000, o, x) for s, o, x in found]
        for s, o, x in _search(checkout, q, kept, page, header, all_pages, loose=True):
            if (x["file"], x["line"], x["symbol"]) not in have:
                found.append((s, o, {**x, "partial": True}))
    found.sort(key=lambda x: (-x[0], x[1]))
    results = [item for _, _, item in found[:limit]]
    seen = set()
    for item in results:
        if item["kind"] != "doc" and item["file"] not in seen:
            seen.add(item["file"])
            text = overview(checkout / item["file"]).split("\n")
            if text[0]:
                cut = len(text) > ABOUT_LINES
                item["about"] = "\n".join(text[:ABOUT_LINES]) + (
                    "\n... (lampwork docs --page reads it all)" if cut else ""
                )
    out = {"ok": True, "query": query, "count": len(found), "truncated": len(found) > limit, "results": results}
    if closest:
        out["closest"] = True
    return out


def _search(
    checkout: Path,
    q: str,
    terms: List[str],
    page: Optional[str],
    header: Optional[Path],
    all_pages: Dict[str, Dict[str, Any]],
    loose: bool,
) -> List[Tuple[int, int, Dict[str, Any]]]:
    scored: List[Tuple[int, int, Dict[str, Any]]] = []
    order = 0
    if page is None or header is not None:
        shown = header.relative_to(checkout).as_posix() if header is not None else None
        for d in declarations(checkout):
            if shown is not None and d.file != shown:
                continue
            s = _score_decl(d, q, terms, loose)
            if s:
                item = asdict(d)
                item.pop("comment")
                scored.append((s, order, item))
                order += 1
    if header is not None:
        return scored
    for name, p in all_pages.items():
        if page is not None and name != page:
            continue
        for line, heading, body in _sections(p["text"]):
            s = _score_section(heading, body, q, terms, loose)
            if s:
                text = "\n".join(body.strip("\n").split("\n")[:SNIPPET_LINES])
                item = {
                    "kind": "doc",
                    "symbol": heading or p["title"],
                    "signature": name,
                    "file": p["file"],
                    "line": line,
                    "snippet": text,
                }
                scored.append((s, order, item))
                order += 1
    return scored


def _no_page(checkout: Path, page: str, all_pages: Dict[str, Any]) -> str:
    names = ", ".join(sorted(all_pages))
    headers = ", ".join(p.name for p in header_files(checkout))
    return f'no page "{page}" (pages: {names}; headers: {headers})'


def docs(
    checkout: Path, page: Optional[str] = None, query: Optional[str] = None, limit: int = DEFAULT_LIMIT
) -> Dict[str, Any]:
    """lampwork docs: a page, a search, or (neither) the list of pages."""
    if limit < 1:
        raise UsageError("--limit: at least 1")
    if query:
        return search(checkout, query, limit, page)
    all_pages = pages(checkout)
    if page:
        if page not in all_pages:
            header = _header(checkout, page)
            if header is None:
                raise UsageError(_no_page(checkout, page, all_pages))
            text = header.read_text(encoding="utf-8", errors="replace")
            shown = header.relative_to(checkout).as_posix()
            return {"ok": True, "page": page, "file": shown, "title": about(header) or header.name, "text": text}
        p = all_pages[page]
        return {"ok": True, "page": page, "file": p["file"], "title": p["title"], "text": p["text"]}
    files = header_files(checkout)
    headers = sorted(p.relative_to(checkout).as_posix() for p in files)
    listed = [
        {"name": n, "file": p["file"], "title": p["title"], "lines": p["text"].count("\n") + 1}
        for n, p in sorted(all_pages.items(), key=lambda kv: kv[0].lower())
    ]
    return {
        "ok": True,
        "pages": listed,
        "headers": headers,
        "about": {p.relative_to(checkout).as_posix(): about(p) for p in files},
        "hint": "lampwork docs --page NAME reads a page or a header (lampwork_3d.h); lampwork docs --query WORDS "
        "searches the headers and pages",
    }


def format_result(r: Dict[str, Any]) -> str:
    """docs' result for people."""
    if "results" in r:
        if not r["results"]:
            return f"nothing found for {r['query']!r}"
        out = [f"no result has all of {r['query']!r}; closest:"] if r.get("closest") else []
        partial = False
        for x in r["results"]:
            if x.get("partial") and not partial:
                partial = True
                out.append(f"(these have only some of {r['query']!r})")
            if x.get("about"):
                out.append(f"{x['file']}: what it holds:")
                out.append("    " + x["about"].replace("\n", "\n    "))
            out.append(f"{x['file']}:{x['line']}: {x['kind']} {x['symbol']}")
            out.append("    " + x["snippet"].replace("\n", "\n    "))
        if r["truncated"]:
            out.append(f"({r['count']} matches; --limit shows more)")
        return "\n".join(out)
    if "text" in r:
        return r["text"].rstrip()
    pad = max((len(p["name"]) for p in r["pages"]), default=0) + 1
    lines = ["pages:"] + [f"  {p['name']:<{pad}} {p['title']} ({p['file']})" for p in r["pages"]]
    lines.append("headers (searched by --query, read with --page NAME):")
    lines += [f"  {Path(h).name}: {r.get('about', {}).get(h, '')}".rstrip(": ") for h in r["headers"]]
    lines.append(r["hint"])
    return "\n".join(lines)
