# SPDX-License-Identifier: Apache-2.0
"""lampwork mcp --setup: the command it fills in, each client's setup, the install links, and that it only prints."""

import contextlib
import io
import json
import os
import re
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from lampwork import VERSION, cli, mcp_setup, util
from lampwork.util import CHECKOUT, UsageError

UVX = mcp_setup.Server("uvx", [f"lampwork@{VERSION}", "mcp"], "uvx")


def call(*argv):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        status = cli.main(list(argv))
    return status, out.getvalue(), err.getvalue()


class Command(unittest.TestCase):
    def test_this_checkouts_launcher(self):
        s = mcp_setup.server()
        self.assertEqual(s.via, "checkout")
        if os.name == "nt":
            self.assertEqual(s.words, ["py", "-3", str(CHECKOUT / "tools" / "lampwork"), "mcp"])
        else:
            self.assertEqual(s.words, [str(CHECKOUT / "bin" / "lampwork"), "mcp"])

    def test_uvx_needs_no_clone(self):
        self.assertEqual(mcp_setup.server(uvx=True).words, UVX.words)

    def test_an_installed_lampwork(self):
        with mock.patch.object(util, "INSTALLED", True):
            with mock.patch.object(util, "installed_command", return_value="/opt/tools/bin/lampwork"):
                s = mcp_setup.server()
            self.assertEqual((s.words, s.via), (["/opt/tools/bin/lampwork", "mcp"], "installed"))
            with mock.patch.object(util, "installed_command", return_value=None):  # (run by uvx: none lasts)
                self.assertEqual(mcp_setup.server().words, UVX.words)

    def test_a_default_project(self):
        with tempfile.TemporaryDirectory() as tmp:
            s = mcp_setup.server(project=tmp)
        self.assertEqual(s.args[-2:], ["--project", str(Path(tmp).resolve())])


class Links(unittest.TestCase):
    """The install links for the uvx line, as Cursor's and VS Code's docs say to make them."""

    def test_cursor(self):
        self.assertEqual(
            mcp_setup.cursor_link(UVX),
            "https://cursor.com/install-mcp?name=lampwork&config=eyJjb21tYW5kIjoidXZ4IiwiYXJncyI6WyJsYW1wd29ya0AwLjEu"
            # pragma: allowlist nextline secret (the uvx line in base64, as Cursor takes it)
            "MSIsIm1jcCJdfQ%3D%3D",
        )

    def test_vscode(self):
        self.assertEqual(
            mcp_setup.vscode_link(UVX),
            "https://vscode.dev/redirect?url=vscode%3Amcp%2Finstall%3F%257B%2522name%2522%253A%2522lampwork%2522%252C"
            "%2522type%2522%253A%2522stdio%2522%252C%2522command%2522%253A%2522uvx%2522%252C%2522args%2522%253A%2"
            "55B%2522lampwork%25400.1.1%2522%252C%2522mcp%2522%255D%257D",
        )
        self.assertIn("url=vscode-insiders%3Amcp", mcp_setup.vscode_link(UVX, insiders=True))


class DocsPin(unittest.TestCase):
    """The docs' no-clone lines name this version, as util.UVX does, and so does every manifest: a release moves them
    together (and the publish workflow checks the tag against VERSION)."""

    FILES = ("README.md", "llms.txt", "pyproject.toml", "docs/*.md", "skills/*/SKILL.md", "tools/lampwork/README.md")

    def test_every_line_names_this_version(self):
        self.assertEqual(util.UVX, ["uvx", f"lampwork@{VERSION}"])
        globs = (*self.FILES, "tools/lampwork/templates/*/AGENTS.md")
        found = 0
        for path in sorted({p for g in globs for p in CHECKOUT.glob(g)}):
            for m in re.finditer(r"\blampwork@(\w+(?:\.\w+)*)", path.read_text(encoding="utf-8")):
                if m.group(1) != "latest":  # (docs/mcp.md offers lampwork@latest too)
                    found += 1
                    self.assertEqual(m.group(1), VERSION, path.relative_to(CHECKOUT))
        self.assertGreater(found, 20)

    def test_every_manifest_has_this_version(self):
        cmake = (CHECKOUT / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn(f"project(lampwork VERSION {VERSION} ", cmake)
        manifests = sorted(CHECKOUT.glob("components/*/idf_component.yml")) + sorted(
            CHECKOUT.glob("boards/*/idf_component.yml")
        )
        self.assertGreaterEqual(len(manifests), 5)
        for path in manifests:
            versions = re.findall(r'^version: "([^"]+)"$', path.read_text(encoding="utf-8"), re.M)
            self.assertEqual(versions, [VERSION], path.relative_to(CHECKOUT))


class Clients(unittest.TestCase):
    def test_every_client_and_its_formats(self):
        r = mcp_setup.setup(uvx=True)
        self.assertEqual([c["id"] for c in r["clients"]], mcp_setup.IDS)
        self.assertLessEqual(
            {"claude-code", "claude-desktop", "cursor", "vscode", "codex", "antigravity", "gemini", "windsurf", "zed"},
            set(mcp_setup.IDS),
        )
        for c in r["clients"]:
            with self.subTest(client=c["id"]):
                self.assertTrue(c["run"] or c["config"], "a command to run or a block to paste")
                if c["format"] == "json":
                    block = json.loads(c["config"])
                    servers = block.get("mcpServers") or block.get("servers") or block.get("context_servers")
                    self.assertEqual(list(servers), ["lampwork"])
                    self.assertEqual(servers["lampwork"]["args"], UVX.args)
                if c["run"]:
                    self.assertIn("lampwork", c["run"])
        by = {c["id"]: c for c in r["clients"]}
        self.assertEqual(r["first"], f"uvx lampwork@{VERSION} --version")
        copilot = json.loads(by["vscode"]["config"])["mcpServers"]["lampwork"]  # (the Copilot CLI's file, as GitHub's)
        self.assertEqual((copilot["type"], copilot["tools"]), ("local", ["*"]))
        self.assertTrue(by["vscode"]["link"].startswith("https://vscode.dev/redirect?url=vscode%3Amcp%2Finstall"))
        self.assertIn('"context_servers"', by["zed"]["config"])
        self.assertIn("PATH", json.loads(by["claude-desktop"]["config"])["mcpServers"]["lampwork"]["env"])
        toml = by["codex"]["config"].split("\n")
        self.assertEqual(toml[:2], ["[mcp_servers.lampwork]", 'command = "uvx"'])
        self.assertEqual(json.loads(toml[2].split(" = ", 1)[1]), UVX.args)
        self.assertIn("startup_timeout_sec = 120", toml)  # (uvx's first start is slow)
        self.assertEqual(
            by["claude-code"]["run"],
            f"claude mcp add --scope user lampwork -- uvx lampwork@{VERSION} mcp",
        )
        uvx_line = f"uvx lampwork@{VERSION} mcp"
        self.assertEqual(by["vscode"]["run"], "copilot mcp add lampwork -- " + uvx_line)
        self.assertEqual(by["antigravity"]["run"], "agy mcp add lampwork -- " + uvx_line)
        self.assertEqual(by["windsurf"]["run"], "devin mcp add -s user lampwork -- " + uvx_line)
        # gemini's command comes before -- and its arguments after, so none is taken for one of gemini's options
        self.assertTrue(by["gemini"]["run"].startswith("gemini mcp add --scope user lampwork uvx -- lampwork@"))
        self.assertTrue(by["cursor"]["link"].startswith("https://cursor.com/install-mcp?name=lampwork&config="))

    def test_paths_are_quoted(self):
        s = mcp_setup.Server("/home/a b/lampwork/bin/lampwork", ["mcp"], "checkout")
        by = {c.id: c for c in mcp_setup.clients(s)}
        if os.name != "nt":
            self.assertIn("-- '/home/a b/lampwork/bin/lampwork' mcp", by["claude-code"].run)
        self.assertEqual(json.loads(by["generic"].config)["mcpServers"]["lampwork"]["command"], s.command)

    def test_one_client_or_a_wrong_one(self):
        r = mcp_setup.setup("zed")
        self.assertEqual([c["id"] for c in r["clients"]], ["zed"])
        self.assertNotIn("first", r)
        with self.assertRaises(UsageError) as e:
            mcp_setup.setup("emacs")
        self.assertIn("claude-code", str(e.exception))
        self.assertIn("devin for windsurf", str(e.exception))

    def test_other_names(self):
        for alias, client in (("grok", "cursor"), ("copilot", "vscode"), ("agy", "antigravity"), ("devin", "windsurf")):
            self.assertEqual([c["id"] for c in mcp_setup.setup(alias)["clients"]], [client])


class CommandLine(unittest.TestCase):
    def test_prints_only(self):
        """It changes nothing: no file appears in a fresh home or in the folder it runs in."""
        with tempfile.TemporaryDirectory() as home, tempfile.TemporaryDirectory() as here:
            env = {"HOME": home, "USERPROFILE": home, "APPDATA": home, "XDG_CONFIG_HOME": home}
            cwd = os.getcwd()
            try:
                os.chdir(here)
                with mock.patch.dict(os.environ, env):
                    status, out, _ = call("mcp", "--setup")
                    jstatus, jout, _ = call("mcp", "--setup", "claude-code", "--json")
            finally:
                os.chdir(cwd)
            self.assertEqual((status, jstatus), (0, 0))
            self.assertEqual((os.listdir(home), os.listdir(here)), ([], []))
        self.assertIn("lampwork's MCP server starts with: ", out)
        self.assertIn("nothing has changed a client's settings", out)
        self.assertIn("docs/mcp.md", out)  # (a page that exists: docs/mcp.md is the guide it points to)
        self.assertTrue((CHECKOUT / "docs" / "mcp.md").is_file())
        for name in ("Claude Code", "Claude Desktop", "Cursor", "VS Code", "Codex CLI", "Antigravity CLI", "Zed"):
            self.assertIn(f"\n{name}", out)
        result = json.loads(jout)
        self.assertTrue(result["ok"])
        self.assertEqual(result["clients"][0]["id"], "claude-code")

    def test_usage(self):
        status, out, _ = call("mcp", "--setup", "emacs", "--json")
        self.assertEqual((status, json.loads(out)["usage"]), (2, True))
        for flag in ("--json", "--uvx"):  # (without --setup it would serve: stdout is the protocol's)
            status, out, err = call("mcp", flag)
            self.assertEqual(status, 2)
            self.assertIn("only with --setup", out + err)

    def test_help_lists_the_clients(self):
        mcp_help = next(h for h in cli.helps() if h.startswith("usage: lampwork mcp"))
        self.assertTrue(all(c in re.sub(r"\s+", " ", mcp_help) for c in mcp_setup.IDS), mcp_help)


if __name__ == "__main__":
    unittest.main()
