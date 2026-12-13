# SPDX-License-Identifier: Apache-2.0
"""lampwork mcp --setup [CLIENT]: what each MCP client needs to start this lampwork's MCP server, ready to paste or
run, with the command filled in. It only prints: it never reads or changes a client's settings.

The command is this checkout's bin/lampwork (on Windows: py -3 and its tools/lampwork); for an installed lampwork, the
lampwork command on PATH; with --uvx (or for a lampwork run by uvx, which has none that lasts), uvx and the lampwork
package on PyPI, which needs no clone. docs/mcp.md says the same for each client, with where each format comes from.
"""

from __future__ import annotations

import base64
import json
import os
import shutil
import sys
import textwrap
from dataclasses import asdict, dataclass, field
from pathlib import Path
from typing import Any, Dict, List, Optional
from urllib.parse import quote

from . import util
from .util import UVX, UsageError, command_line

NAME = "lampwork"


@dataclass
class Server:
    """How the server starts: its command and arguments, and where that command comes from."""

    command: str
    args: List[str]
    via: str  # checkout, installed or uvx

    @property
    def words(self) -> List[str]:
        return [self.command, *self.args]


@dataclass
class Client:
    """One client's setup: a command to run, or a file to put a block in, or both."""

    id: str
    name: str
    run: Optional[str] = None  # a command line that adds the server
    file: Optional[str] = None  # where the block goes
    config: Optional[str] = None  # the block, as the file's format has it
    format: Optional[str] = None  # json or toml
    link: Optional[str] = None  # an install link the client opens for review
    notes: List[str] = field(default_factory=list)


def server(uvx: bool = False, project: Optional[str] = None) -> Server:
    """The command that starts this lampwork's server (see the module's comment). project: the server's default
    project (its --project), when one is given."""
    if uvx:
        words, via = [*UVX, "mcp"], "uvx"
    elif not util.INSTALLED:
        if os.name == "nt":  # (bin/lampwork is a POSIX shell script, and clients don't start a .cmd without a shell)
            words = ["py", "-3", str(util.CHECKOUT / "tools" / "lampwork"), "mcp"]
        else:
            words = [str(util.CHECKOUT / "bin" / "lampwork"), "mcp"]
        via = "checkout"
    else:
        found = util.installed_command()
        words, via = ([found, "mcp"], "installed") if found else ([*UVX, "mcp"], "uvx")
    if project:
        words += ["--project", str(Path(project).expanduser().resolve())]
    return Server(words[0], words[1:], via)


def _json(value: Any) -> str:
    return json.dumps(value, indent=2, ensure_ascii=False)


def _toml_string(value: str) -> str:
    return json.dumps(value, ensure_ascii=False)  # (a TOML basic string escapes as JSON does for these)


def _gui_command(s: Server) -> str:
    """The command for an app started from the desktop, which may not have the shell's PATH: uvx as a full path."""
    if s.command == "uvx":
        return shutil.which("uvx") or "uvx"
    return s.command


def cursor_link(s: Server) -> str:
    """Cursor's install link (https, as a README can hold it): the server as base64 JSON, the name on its own."""
    config = json.dumps({"command": s.command, "args": s.args}, separators=(",", ":"), ensure_ascii=False)
    encoded = base64.b64encode(config.encode("utf-8")).decode("ascii")
    return f"https://cursor.com/install-mcp?name={NAME}&config={quote(encoded, safe='')}"


def _uri_component(text: str) -> str:
    """JavaScript's encodeURIComponent."""
    return quote(text, safe="-_.!~*'()")


def vscode_link(s: Server, insiders: bool = False) -> str:
    """VS Code's install link, wrapped in vscode.dev's redirect so a web page can hold it."""
    obj = {"name": NAME, "type": "stdio", "command": s.command, "args": s.args}
    scheme = "vscode-insiders" if insiders else "vscode"
    uri = f"{scheme}:mcp/install?" + _uri_component(json.dumps(obj, separators=(",", ":"), ensure_ascii=False))
    return "https://vscode.dev/redirect?url=" + _uri_component(uri)


def clients(s: Server) -> List[Client]:
    """Every client's setup for this server, in the order docs/mcp.md has them."""
    block = {"command": s.command, "args": s.args}
    standard = _json({"mcpServers": {NAME: block}})
    slow = s.via == "uvx"  # (the first start downloads the package: can be past some clients' start-up timeouts)
    out: List[Client] = []

    c = Client("claude-code", "Claude Code")
    c.run = command_line(["claude", "mcp", "add", "--scope", "user", NAME, "--", *s.words])
    c.notes.append(
        "--scope user adds it to every project; leave --scope out for the folder you run it in only. /mcp in a "
        "session lists the servers and their state."
    )
    c.file, c.config, c.format = "a project's .mcp.json (the project scope)", standard, "json"
    out.append(c)

    desktop = {"command": _gui_command(s), "args": s.args, "env": {"PATH": util.child_path()}}
    if sys.platform == "darwin":
        where = "~/Library/Application Support/Claude/claude_desktop_config.json"
    elif os.name == "nt":
        where = r"%APPDATA%\Claude\claude_desktop_config.json"
    else:
        where = "~/.config/Claude/claude_desktop_config.json"
    c = Client("claude-desktop", "Claude Desktop", file=where, config=_json({"mcpServers": {NAME: desktop}}))
    c.format = "json"
    c.notes += [
        "Settings > Developer > Edit Config opens the file; merge the block into its mcpServers, then quit the app "
        "completely and open it again.",
        "An app started from the desktop may not have your shell's PATH, so the block passes this shell's PATH on: "
        "the server finds CMake, the compiler and Python as your shell does.",
    ]
    out.append(c)

    c = Client("cursor", "Cursor (Grok Build)", file="~/.cursor/mcp.json, or a project's .cursor/mcp.json")
    c.config, c.format, c.link = standard, "json", cursor_link(s)
    c.notes.append("The link opens Cursor with the server filled in, for you to confirm.")
    out.append(c)

    c = Client("vscode", "VS Code and the Copilot CLI (GitHub Copilot)")
    c.run = command_line(["copilot", "mcp", "add", NAME, "--", *s.words])
    c.file = "~/.copilot/mcp-config.json (in $COPILOT_HOME when that is set), or a workspace's .mcp.json at its root"
    copilot = {"type": "local", **block, "tools": ["*"]}
    c.config, c.format, c.link = _json({"mcpServers": {NAME: copilot}}), "json", vscode_link(s)
    c.notes += [
        "copilot mcp add writes ~/.copilot/mcp-config.json, which VS Code's Copilot reads too; both also read a "
        "project's .mcp.json, which lampwork new writes unless uvx runs it. The link opens VS Code with the server "
        "filled in, for you to review.",
        "VS Code's older \"servers\" format (code --add-mcp, a workspace's .vscode/mcp.json) is deprecated for new "
        "setups.",
    ]
    out.append(c)

    c = Client("codex", "Codex CLI", run=command_line(["codex", "mcp", "add", NAME, "--", *s.words]))
    lines = [f"[mcp_servers.{NAME}]", f"command = {_toml_string(s.command)}"]
    lines.append("args = [" + ", ".join(_toml_string(a) for a in s.args) + "]")
    if slow:
        lines.append("startup_timeout_sec = 120")
    c.file, c.config, c.format = "~/.codex/config.toml", "\n".join(lines), "toml"
    c.notes.append("The ChatGPT desktop app and the Codex IDE extension read the same file.")
    if slow:
        c.notes.append("Codex waits 10 s for a server to start by default; uvx's first start takes longer.")
    out.append(c)

    c = Client("antigravity", "Antigravity CLI", run=command_line(["agy", "mcp", "add", NAME, "--", *s.words]))
    c.file = "~/.gemini/config/mcp_config.json, or a workspace's .agents/mcp_config.json"
    c.config, c.format = standard, "json"
    c.notes.append("agy mcp add writes the first file. Antigravity CLI replaced Gemini CLI in June 2026.")
    out.append(c)

    c = Client("gemini", "Gemini CLI")
    c.run = command_line(["gemini", "mcp", "add", "--scope", "user", NAME, s.command, "--", *s.args])
    c.file, c.config, c.format = "~/.gemini/settings.json, or a project's .gemini/settings.json", standard, "json"
    c.notes.append("Antigravity CLI replaced Gemini CLI in June 2026: this is for Gemini CLI where it is still used.")
    out.append(c)

    c = Client("windsurf", "Windsurf (Devin Desktop)")
    c.run = command_line(["devin", "mcp", "add", "-s", "user", NAME, "--", *s.words])
    user_file = r"%APPDATA%\devin\mcp_config.json" if os.name == "nt" else "~/.config/devin/mcp_config.json"
    c.file = f"{user_file}, or a project's .devin/mcp_config.json"
    c.config, c.format = _json({"mcpServers": {NAME: dict(block, env={})}}), "json"
    c.notes.append(
        "Devin Desktop and the devin command share these files. Windsurf before its rename read "
        "~/.codeium/windsurf/mcp_config.json, in the same format."
    )
    out.append(c)

    zed = {"context_servers": {NAME: dict(block, env={})}}
    c = Client("zed", "Zed", file="~/.config/zed/settings.json (zed: open settings file)", config=_json(zed))
    c.format = "json"
    c.notes.append(
        'The key is "context_servers", not "mcpServers". Or Settings > AI > MCP Servers > Add Server > Add Local '
        "Server."
    )
    out.append(c)

    c = Client("generic", "Any other MCP client", file="the client's MCP settings", config=standard, format="json")
    c.notes.append("A local server on stdio: most clients take this block as it stands.")
    out.append(c)

    return out


IDS = [c.id for c in clients(Server("lampwork", ["mcp"], "installed"))]
# Other names a client goes by: its products' names now (Grok Build, Devin Desktop) and its command line's.
ALIASES = {"grok": "cursor", "copilot": "vscode", "agy": "antigravity", "devin": "windsurf"}


def setup(client: Optional[str] = None, uvx: bool = False, project: Optional[str] = None) -> Dict[str, Any]:
    """lampwork mcp --setup's result: the server's command, and each client's setup (or only client's)."""
    s = server(uvx, project)
    found = clients(s)
    if client and client != "all":
        found = [c for c in found if c.id == ALIASES.get(client, client)]
        if not found:
            also = ", ".join(f"{k} for {v}" for k, v in ALIASES.items())
            raise UsageError(f'--setup: no client "{client}" (clients: {", ".join(IDS)}, or all; also {also})')
    out = {
        "ok": True,
        "command": s.command,
        "args": s.args,
        "via": s.via,
        "line": command_line(s.words),
        "clients": [asdict(c) for c in found],
        "note": "Printed only: nothing has changed a client's settings. Run or paste what you need.",
    }
    if s.via == "uvx":  # (its first start downloads the package, which can outlast a client's wait for a server)
        out["first"] = command_line([*UVX, "--version"])
    return out


VIA = {
    "checkout": "this checkout's bin/lampwork",
    "installed": "the lampwork command on PATH",
    "uvx": "uvx, from PyPI: no clone",
}


def format_result(r: Dict[str, Any]) -> str:
    """--setup's result for people."""
    out = [f"lampwork's MCP server starts with: {r['line']}"]
    out += textwrap.wrap(f"({VIA[r['via']]}). {r['note']}", 100)
    if r.get("first"):
        out += ["uvx comes with uv. Its first start downloads lampwork from PyPI, so run it once first:"]
        out.append(f"  {r['first']}")
    for c in r["clients"]:
        out += ["", c["name"]]
        if c["run"]:
            out += ["  run:", f"    {c['run']}"]
        if c["config"]:
            out.append(f"  {'or put' if c['run'] else 'put'} this in {c['file']}:")
            out += [f"    {line}" for line in c["config"].split("\n")]
        if c["link"]:
            out += ["  or open:", f"    {c['link']}"]
        for note in c["notes"]:
            out += textwrap.wrap(note, 100, initial_indent="  ", subsequent_indent="  ", break_on_hyphens=False)
    out += ["", "More, with an example session and troubleshooting: docs/mcp.md (lampwork docs --page mcp)."]
    return "\n".join(out)
