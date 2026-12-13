#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Makes README.md ready to be the package's page on PyPI, in place. The publish workflow runs it on its own checkout,
just before it builds the package; nothing commits the result.

PyPI shows the README on its own, away from the repository, so this:
- makes each relative link and picture absolute: a link to the file on GitHub, a picture from GitHub's raw files, both
  at the release's tag (an anchor alone goes to the README on GitHub);
- replaces each Mermaid diagram, which PyPI can't draw, with a line that links to it on GitHub;
- turns GitHub's alerts (`> [!NOTE]`) into a bold word, which PyPI shows as written.
Code blocks and inline code stay as they are.

    python3 tools/ci/pypi_readme.py README.md v0.1.1
"""

import re
import sys
from pathlib import Path

REPOSITORY = "https://github.com/gkostadinov/lampwork"
RAW = "https://raw.githubusercontent.com/gkostadinov/lampwork"
ALERTS = {"NOTE": "Note", "TIP": "Tip", "IMPORTANT": "Important", "WARNING": "Warning", "CAUTION": "Caution"}
FENCE = re.compile(r"^\s*(```|~~~)")
INLINE_CODE = re.compile(r"(`+)(?:(?!\1).)+?\1")
MD_LINK = re.compile(r"(!?)\[((?:[^\[\]]|\[[^\]]*\])*)\]\(([^()\s]+)((?:\s+\"[^\"]*\")?)\)")
HTML_ATTR = re.compile(r"\b(src|href|srcset)=\"([^\"]+)\"")


def absolute(target: str, ref: str, picture: bool) -> str:
    """The URL a relative target names from the repository's root at ref; an absolute one as it is."""
    if re.match(r"^[a-z][a-z0-9+.-]*:", target, re.I) or target.startswith("//"):
        return target
    if target.startswith("#"):
        return f"{REPOSITORY}/blob/{ref}/README.md{target}"
    path = target[2:] if target.startswith("./") else target
    return f"{RAW}/{ref}/{path}" if picture else f"{REPOSITORY}/blob/{ref}/{path}"


def _outside_code(text: str, ref: str) -> str:
    def md(m: "re.Match[str]") -> str:
        return f"{m.group(1)}[{m.group(2)}]({absolute(m.group(3), ref, m.group(1) == '!')}{m.group(4)})"

    def html(m: "re.Match[str]") -> str:
        return f'{m.group(1)}="{absolute(m.group(2), ref, m.group(1) != "href")}"'

    return HTML_ATTR.sub(html, MD_LINK.sub(md, text))


def rewrite_line(line: str, ref: str) -> str:
    """One line outside a code block: links and pictures made absolute, inline code left alone."""
    alert = re.match(r"^(\s*>\s*)\[!(\w+)\]\s*$", line)
    if alert and alert.group(2).upper() in ALERTS:
        return f"{alert.group(1)}**{ALERTS[alert.group(2).upper()]}:**"
    spans = []  # (inline code, held out while the links change: a link's text may be code, and code may hold "](")

    def hold(m: "re.Match[str]") -> str:
        spans.append(m.group(0))
        return f"\0{len(spans) - 1}\0"

    held = _outside_code(INLINE_CODE.sub(hold, line), ref)
    return re.sub("\0(\\d+)\0", lambda m: spans[int(m.group(1))], held)


def rewrite(text: str, ref: str) -> str:
    out, fence, mermaid = [], None, False
    for line in text.split("\n"):
        m = FENCE.match(line)
        if fence is None and m:
            fence, mermaid = m.group(1), line.strip()[3:].strip().lower() == "mermaid"
            if mermaid:
                out.append(
                    f"*A diagram goes here: see it [in the README on GitHub]({REPOSITORY}/blob/{ref}/README.md).*"
                )
            else:
                out.append(line)
        elif fence is not None:
            if line.strip().startswith(fence) and not line.strip()[3:].strip():
                fence = None
                if mermaid:
                    mermaid = False
                    continue
            if not mermaid:
                out.append(line)
        else:
            out.append(rewrite_line(line, ref))
    return "\n".join(out)


def main(argv: "list[str]") -> int:
    if len(argv) != 2 or not argv[1]:
        print(__doc__.strip().splitlines()[-1].strip(), file=sys.stderr)
        return 2
    path = Path(argv[0])
    path.write_text(rewrite(path.read_text(encoding="utf-8"), argv[1]), encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
