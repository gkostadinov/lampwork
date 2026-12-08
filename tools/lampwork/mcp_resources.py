# SPDX-License-Identifier: Apache-2.0
"""The MCP server's resources: each docs page (lampwork://docs/<page>) and each public header
(lampwork://headers/<file>), as text, read from the Lampwork checkout the default project builds against.

A resource is only ever looked up in the list made here, so a URI can't name any other file.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
from typing import Dict, List, Optional

from . import docs

DOCS = "lampwork://docs/"
HEADERS = "lampwork://headers/"


@dataclass(frozen=True)
class Resource:
    uri: str
    name: str
    title: str
    description: str
    mime_type: str
    text: str

    def listing(self) -> Dict[str, object]:
        """The resource as resources/list gives it."""
        return {
            "uri": self.uri,
            "name": self.name,
            "title": self.title,
            "description": self.description,
            "mimeType": self.mime_type,
            "size": len(self.text.encode("utf-8")),
        }

    def contents(self) -> Dict[str, str]:
        """The resource as resources/read gives it."""
        return {"uri": self.uri, "mimeType": self.mime_type, "text": self.text}


def _headers(checkout: Path) -> List[Path]:
    found: List[Path] = []
    for pattern in docs.HEADER_GLOBS:
        found += sorted(checkout.glob(pattern))
    return found


def resources(checkout: Path) -> List[Resource]:
    """Every resource: the pages first (as lampwork_docs lists them), then the headers."""
    out: List[Resource] = []
    for name, page in sorted(docs.pages(checkout).items(), key=lambda kv: kv[0].lower()):
        where = "built into the tools" if page["file"] == "built in" else page["file"]
        out.append(
            Resource(
                uri=DOCS + name,
                name=name,
                title=page["title"],
                description=f"Lampwork docs: {page['title']} ({where})",
                mime_type="text/markdown",
                text=page["text"],
            )
        )
    for path in _headers(checkout):
        shown = path.relative_to(checkout).as_posix()
        out.append(
            Resource(
                uri=HEADERS + path.name,
                name=path.name,
                title=f"{path.name}: a public header",
                description=f"The engine's API as declared, with its comments ({shown})",
                mime_type="text/x-c++hdr",
                text=path.read_text(encoding="utf-8", errors="replace"),
            )
        )
    return out


def find(checkout: Path, uri: str) -> Optional[Resource]:
    """The resource with this URI, or None."""
    if not uri.startswith((DOCS, HEADERS)):
        return None
    return next((r for r in resources(checkout) if r.uri == uri), None)
