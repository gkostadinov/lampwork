# SPDX-License-Identifier: Apache-2.0
"""The MCP server's protocol in-process (no build): both eras' handshakes and errors, tools/list, the calls that need
no compiler, prompts, resources, subscriptions and cancellation; and the PNG shrinker and the schema checker it uses."""

import contextlib
import io
import json
import random
import struct
import tempfile
import threading
import time
import unittest
import zlib
from pathlib import Path
from unittest import mock

from lampwork import images, mcp_server, mcp_tools, procs, schema_check

MODERN = "2026-07-28"
META = {
    "io.modelcontextprotocol/protocolVersion": MODERN,
    "io.modelcontextprotocol/clientCapabilities": {},
}


def request(rid, method, params=None, meta=True):
    params = dict(params or {})
    if meta:
        params["_meta"] = dict(META)
    return {"jsonrpc": "2.0", "id": rid, "method": method, "params": params}


class Client:
    """A client's end of the server's input: the lines (a function among them is waited on before the next line), then
    (as a client that has read its answers closes its end) the end of input once the server has no call left to
    answer; or at once, with hang_up."""

    def __init__(self, lines, hang_up=False):
        self.lines = list(lines)
        self.hang_up = hang_up
        self.server = None

    def readline(self):
        while self.lines and callable(self.lines[0]):
            self.lines.pop(0)()
        if self.lines:
            return self.lines.pop(0)
        deadline = time.monotonic() + 30
        while not self.hang_up and self.server._pending and time.monotonic() < deadline:
            time.sleep(0.01)
        return b""


class Session(unittest.TestCase):
    """Plays lines into a server and reads back what it wrote."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.place = mcp_tools.Place(Path(self.tmp.name).resolve())

    def tearDown(self):
        self.tmp.cleanup()

    def play(self, *messages, server_class=mcp_server.Server, hang_up=False):
        """Every message the server wrote for these (dicts, or raw lines as str), to the end of input."""
        lines = [
            m if callable(m) else ((m if isinstance(m, str) else json.dumps(m)) + "\n").encode("utf-8")
            for m in messages
        ]
        out, notes = io.BytesIO(), io.StringIO()
        client = Client(lines, hang_up)
        with contextlib.redirect_stderr(notes):  # (the server's notes for people)
            server = client.server = server_class(out, self.place)
            server.serve(client)
        written = out.getvalue().decode("utf-8")
        self.assertTrue(written == "" or written.endswith("\n"))
        return [json.loads(line) for line in written.splitlines()]

    def answer(self, *messages):
        """The one answer to the last message, a request (the ones before it set things up)."""
        rid = messages[-1]["id"]
        got = [m for m in self.play(*messages) if m.get("id") == rid and "method" not in m]
        self.assertEqual(len(got), 1, got)
        return got[0]


class Modern(Session):
    def test_discover(self):
        r = self.answer(request(1, "server/discover"))["result"]
        self.assertEqual(r["resultType"], "complete")
        self.assertEqual(r["supportedVersions"][0], MODERN)
        self.assertIn("2025-11-25", r["supportedVersions"])
        self.assertEqual(set(r["capabilities"]), {"tools", "prompts", "resources"})
        self.assertGreaterEqual(r["ttlMs"], 0)
        self.assertIn(r["cacheScope"], ("public", "private"))
        self.assertEqual(r["_meta"]["io.modelcontextprotocol/serverInfo"]["name"], "lampwork")
        self.assertIn("lampwork_check", r["instructions"])

    def test_unknown_version(self):
        message = request(1, "tools/list")
        message["params"]["_meta"]["io.modelcontextprotocol/protocolVersion"] = "1900-01-01"
        e = self.answer(message)["error"]
        self.assertEqual(e["code"], -32022)
        self.assertEqual(e["data"]["requested"], "1900-01-01")
        self.assertIn(MODERN, e["data"]["supported"])

    def test_required_meta(self):
        self.assertEqual(self.answer(request(1, "tools/list", meta=False))["error"]["code"], -32602)
        message = request(2, "tools/list")
        del message["params"]["_meta"]["io.modelcontextprotocol/clientCapabilities"]
        e = self.answer(message)["error"]
        self.assertEqual(e["code"], -32602)
        self.assertIn("clientCapabilities", e["message"])

    def test_no_state_between_requests(self):
        # (a modern request after another still needs its own _meta)
        got = self.play(request(1, "tools/list"), request(2, "tools/list", meta=False))
        self.assertIn("result", got[0])
        self.assertEqual(got[1]["error"]["code"], -32602)

    def test_ping_is_gone(self):
        self.assertEqual(self.answer(request(1, "ping"))["error"]["code"], -32601)

    def test_tools_list(self):
        r = self.answer(request(1, "tools/list"))["result"]
        names = [t["name"] for t in r["tools"]]
        self.assertEqual(names, ["lampwork_new", "lampwork_build", "lampwork_run", "lampwork_check", "lampwork_docs"])
        self.assertEqual(r["cacheScope"], "public")
        for t in r["tools"]:
            self.assertEqual(t["inputSchema"]["type"], "object")
            self.assertFalse(t["inputSchema"]["additionalProperties"])
            self.assertIn("project", t["inputSchema"]["properties"])
            self.assertIn("ok", t["outputSchema"]["required"])
            self.assertFalse(t["annotations"]["destructiveHint"])
            self.assertEqual(t["annotations"]["readOnlyHint"], t["name"] == "lampwork_docs")
            self.assertTrue(t["title"] and t["description"])
        self.assertEqual(self.answer(request(1, "tools/list"))["result"]["tools"], r["tools"])  # (the same order)

    def test_docs_call(self):
        call = request(1, "tools/call", {"name": "lampwork_docs", "arguments": {"query": "draw_box", "limit": 1}})
        r = self.answer(call)["result"]
        self.assertFalse(r["isError"])
        self.assertEqual(r["structuredContent"]["results"][0]["symbol"], "lampwork::draw_box")
        self.assertEqual(schema_check.check(r["structuredContent"], mcp_tools.DOCS_OUT), [])
        self.assertIn("lampwork_3d.h", r["content"][0]["text"])

    def test_tool_errors(self):
        unknown = request(1, "tools/call", {"name": "lampwork_frob", "arguments": {}})
        self.assertEqual(self.answer(unknown)["error"]["code"], -32602)
        bad_args = request(2, "tools/call", {"name": "lampwork_docs", "arguments": []})
        self.assertEqual(self.answer(bad_args)["error"]["code"], -32602)
        # wrong argument values are the tool's own errors, which the model can fix
        extra = request(3, "tools/call", {"name": "lampwork_docs", "arguments": {"frob": 1}})
        r = self.answer(extra)["result"]
        self.assertTrue(r["isError"])
        self.assertTrue(r["structuredContent"]["usage"])
        self.assertIn("frob", r["content"][0]["text"])
        # a call that needs a project, in a folder without one (queued for the worker)
        build = request(4, "tools/call", {"name": "lampwork_build", "arguments": {}})
        r = self.answer(build)["result"]
        self.assertTrue(r["isError"])
        self.assertIn("no lampwork.json", r["structuredContent"]["error"])
        self.assertIn("lampwork_new", r["content"][0]["text"])
        self.assertEqual(schema_check.check(r["structuredContent"], mcp_tools.BUILD_OUT), [])
        self.assertEqual(json.loads(r["content"][-1]["text"]), r["structuredContent"])

    def test_cancelled_call_is_not_answered(self):
        cancelled = threading.Event()
        real_call = mcp_tools.call

        def slow_call(tool, arguments, place):
            cancelled.wait(10)  # (the call is still running when its cancellation comes)
            return real_call(tool, arguments, place)

        class Watched(mcp_server.Server):
            def cancel(self, rid, reason=None):
                super().cancel(rid, reason)
                cancelled.set()

        with mock.patch.object(mcp_tools, "call", slow_call):
            got = self.play(
                request(1, "tools/call", {"name": "lampwork_build", "arguments": {}}),
                {"jsonrpc": "2.0", "method": "notifications/cancelled", "params": {"requestId": 1, "reason": "test"}},
                request(2, "tools/call", {"name": "lampwork_check", "arguments": {}}),
                {"jsonrpc": "2.0", "method": "notifications/cancelled", "params": {"requestId": 99}},
                server_class=Watched,
            )
        self.assertEqual([m["id"] for m in got], [2])

    def test_cancel_stops_the_running_call(self):
        seen = []
        real_call = mcp_tools.call
        building = threading.Event()

        def call(tool, arguments, place):
            if tool.name == "lampwork_build":  # (a build that runs until it is stopped)
                building.set()
                deadline = time.monotonic() + 10
                while not procs.stopping() and time.monotonic() < deadline:
                    time.sleep(0.01)
            seen.append((tool.name, procs.stopping()))
            return real_call(tool, arguments, place)

        build = request(1, "tools/call", {"name": "lampwork_build", "arguments": {}})
        cancel = {"jsonrpc": "2.0", "method": "notifications/cancelled", "params": {"requestId": 1}}
        check = request(2, "tools/call", {"name": "lampwork_check", "arguments": {}})
        started = time.monotonic()
        with mock.patch.object(mcp_tools, "call", call):
            got = self.play(build, lambda: building.wait(10), cancel, check)
        self.assertLess(time.monotonic() - started, 8)
        self.assertEqual([m["id"] for m in got], [2])
        self.assertEqual(seen, [("lampwork_build", True), ("lampwork_check", False)])  # (the next call may run)

    def test_end_of_input_drops_the_calls(self):
        seen = []

        def call(tool, arguments, place):
            seen.append(arguments["n"])
            deadline = time.monotonic() + 10
            while not procs.stopping() and time.monotonic() < deadline:
                time.sleep(0.01)
            return mcp_tools.Outcome({"ok": True}, "done")

        calls = [request(n, "tools/call", {"name": "lampwork_build", "arguments": {"n": n}}) for n in (1, 2, 3)]
        started = time.monotonic()
        with mock.patch.object(mcp_tools, "call", call):
            got = self.play(*calls, hang_up=True)
        self.assertLess(time.monotonic() - started, 8)
        self.assertEqual(got, [])  # (nobody is there to read an answer)
        self.assertLessEqual(len(seen), 1)  # (the queued ones never start)
        self.assertFalse(procs.stopping())

    def test_prompts(self):
        r = self.answer(request(1, "prompts/list"))["result"]
        self.assertEqual([p["name"] for p in r["prompts"]], ["new_game"])
        args = {"idea": "a marble rolling down a hill collecting three stars", "name": "Marble Hill"}
        r = self.answer(request(2, "prompts/get", {"name": "new_game", "arguments": args}))["result"]
        text = r["messages"][0]["content"]["text"]
        self.assertEqual(r["messages"][0]["role"], "user")
        for word in ("three stars", '"Marble Hill"', "<home>/games/marble_hill", "absolute path", "lampwork_check"):
            self.assertIn(word, text)
        for wrong in ({}, {"idea": ""}, {"idea": "x", "name": "a" * 40}, {"idea": 3}):
            e = self.answer(request(3, "prompts/get", {"name": "new_game", "arguments": wrong}))["error"]
            self.assertEqual(e["code"], -32602, wrong)
        e = self.answer(request(4, "prompts/get", {"name": "nope"}))["error"]
        self.assertEqual(e["code"], -32602)

    def test_resources(self):
        r = self.answer(request(1, "resources/list"))["result"]
        uris = [x["uri"] for x in r["resources"]]
        for uri in ("lampwork://docs/scenarios", "lampwork://docs/mcp-tools", "lampwork://headers/lampwork.h"):
            self.assertIn(uri, uris)
        self.assertIn("ttlMs", r)
        r = self.answer(request(2, "resources/read", {"uri": "lampwork://headers/lampwork.h"}))["result"]
        self.assertIn("struct Hud", r["contents"][0]["text"])
        self.assertEqual(r["contents"][0]["mimeType"], "text/x-c++hdr")
        for uri in ("lampwork://headers/../../lampwork.json", "file:///etc/hosts", "lampwork://docs/nope"):
            e = self.answer(request(3, "resources/read", {"uri": uri}))["error"]
            self.assertEqual((e["code"], e["data"]["uri"]), (-32602, uri))
        r = self.answer(request(4, "resources/templates/list"))["result"]
        self.assertEqual(r["resourceTemplates"], [])

    def test_lists_have_one_page(self):
        e = self.answer(request(1, "tools/list", {"cursor": "2"}))["error"]
        self.assertEqual(e["code"], -32602)

    def test_subscription(self):
        listen = request(7, "subscriptions/listen", {"notifications": {"toolsListChanged": True}})
        got = self.play(listen)
        self.assertEqual(got[0]["method"], "notifications/subscriptions/acknowledged")
        self.assertEqual(got[0]["params"]["_meta"]["io.modelcontextprotocol/subscriptionId"], 7)
        self.assertEqual(got[0]["params"]["notifications"], {})
        self.assertEqual(got[1]["id"], 7)  # (closed gracefully at the end of input)
        self.assertEqual(got[1]["result"]["_meta"]["io.modelcontextprotocol/subscriptionId"], 7)
        cancel = {"jsonrpc": "2.0", "method": "notifications/cancelled", "params": {"requestId": 7}}
        got = self.play(listen, cancel)
        self.assertEqual([m.get("method") for m in got], ["notifications/subscriptions/acknowledged"])


class Legacy(Session):
    def init(self, version="2025-11-25", rid=0):
        return request(rid, "initialize", {"protocolVersion": version, "capabilities": {}}, meta=False)

    def test_handshake(self):
        got = self.play(
            self.init(),
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            request(1, "tools/list", meta=False),
        )
        self.assertEqual([m["id"] for m in got], [0, 1])
        r = got[0]["result"]
        self.assertEqual(r["protocolVersion"], "2025-11-25")
        self.assertEqual(r["serverInfo"]["name"], "lampwork")
        self.assertIn("tools", r["capabilities"])
        self.assertNotIn("resultType", got[1]["result"])
        self.assertNotIn("ttlMs", got[1]["result"])
        self.assertIn("outputSchema", got[1]["result"]["tools"][0])

    def test_versions(self):
        for asked, agreed in (
            ("2025-06-18", "2025-06-18"),
            ("2025-03-26", "2025-03-26"),
            ("2024-11-05", "2025-11-25"),
            (MODERN, "2025-11-25"),
            ("nonsense", "2025-11-25"),
        ):
            self.assertEqual(self.answer(self.init(asked))["result"]["protocolVersion"], agreed, asked)
        e = self.answer(request(0, "initialize", {"capabilities": {}}, meta=False))["error"]
        self.assertEqual(e["code"], -32602)

    def test_oldest_version_shapes(self):
        call = request(2, "tools/call", {"name": "lampwork_docs", "arguments": {"page": "checks"}}, meta=False)
        got = self.play(self.init("2025-03-26"), request(1, "tools/list", meta=False), call)
        tools = got[1]["result"]["tools"]
        self.assertNotIn("outputSchema", tools[0])
        self.assertNotIn("title", tools[0])
        self.assertIn("annotations", tools[0])
        self.assertNotIn("structuredContent", got[2]["result"])
        self.assertIn("Checks", got[2]["result"]["content"][0]["text"])

    def test_ping(self):
        self.assertEqual(self.answer(request(1, "ping", meta=False))["result"], {})  # (before initialize too)

    def test_modern_methods_are_unknown(self):
        e = self.answer(self.init(), request(1, "server/discover", meta=False))["error"]
        self.assertEqual(e["code"], -32601)

    def test_resource_not_found(self):
        e = self.answer(self.init(), request(1, "resources/read", {"uri": "lampwork://docs/x"}, meta=False))["error"]
        self.assertEqual(e["code"], -32002)


class Wire(Session):
    def test_bad_messages(self):
        got = self.play(
            "{not json",
            '[{"jsonrpc": "2.0", "id": 1, "method": "ping"}]',
            '{"id": 2, "method": "ping"}',
            '{"jsonrpc": "2.0", "id": null, "method": "ping"}',
            '{"jsonrpc": "2.0", "id": 3, "method": 5}',
            '{"jsonrpc": "2.0", "id": 4, "method": "tools/list", "params": [1]}',
            '{"jsonrpc": "2.0", "id": 5, "method": "frob/nicate"}',
            '{"jsonrpc": "2.0", "method": "notifications/frob"}',
            '{"jsonrpc": "2.0", "id": 9, "result": {}}',
            "",
            '{"jsonrpc": "2.0", "id": "last", "method": "ping"}',
        )
        codes = [(m.get("id"), m["error"]["code"]) if "error" in m else (m["id"], "ok") for m in got]
        self.assertEqual(
            codes,
            [(None, -32700), (None, -32600), (2, -32600), (None, -32600), (3, -32600), (4, -32602), (5, -32601)]
            + [("last", "ok")],
        )
        self.assertNotIn("id", got[0])  # (an id that couldn't be read is left out)

    def test_one_message_a_line(self):
        call = request(1, "tools/call", {"name": "lampwork_docs", "arguments": {"page": "scenarios"}})
        out = io.BytesIO()
        mcp_server.Server(out, self.place).serve(io.BytesIO((json.dumps(call) + "\n").encode()))
        lines = out.getvalue().split(b"\n")
        self.assertEqual(len(lines), 2)  # (one line, then the end)
        self.assertIn("\n", json.loads(lines[0])["result"]["content"][0]["text"])

    def test_docs_page_lists_the_tools(self):
        page = mcp_server.docs_page()
        for tool in mcp_tools.TOOLS:
            self.assertIn(f"### {tool.name}", page)
        self.assertIn('"mcpServers"', page)
        self.assertIn("except through uvx", page)  # (a project made through uvx gets no .mcp.json)


def stored_png(width, height, rows, filters=None):
    """A PNG as the runner writes one (stored deflate), with these filter bytes on its rows."""
    filters = filters or [0] * height
    raw = b"".join(bytes([f]) + r for f, r in zip(filters, rows))

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    return images.SIGNATURE + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw, 0)) + chunk(b"IEND", b"")


def filtered(rows, kind):
    """Rows with a PNG filter applied (the inverse of what images._unfilter undoes)."""
    out, prior = [], bytes(len(rows[0]))
    for r in rows:
        line = bytearray(len(r))
        for i in range(len(r)):
            a = r[i - 3] if i >= 3 else 0
            b, c = prior[i], prior[i - 3] if i >= 3 else 0
            if kind == 1:
                pred = a
            elif kind == 2:
                pred = b
            elif kind == 3:
                pred = (a + b) >> 1
            else:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pred = a if pa <= pb and pa <= pc else b if pb <= pc else c
            line[i] = (r[i] - pred) & 0xFF
        out.append(bytes(line))
        prior = r
    return out


class Images(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)
        rng = random.Random(7)
        self.rows = [bytes(rng.randrange(256) for _ in range(3 * 6)) for _ in range(5)]

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, data):
        path = self.dir / "x.png"
        path.write_bytes(data)
        return path

    def test_filters_are_undone(self):
        for kind in (0, 1, 2, 3, 4):
            rows = filtered(self.rows, kind) if kind else self.rows
            path = self.write(stored_png(6, 5, rows, [kind] * 5))
            self.assertEqual(images.read_rgb(path), (6, 5, self.rows), kind)

    def test_small_png_keeps_the_pixels(self):
        flat = [bytes([10, 20, 30]) * 300 for _ in range(200)]
        path = self.write(stored_png(300, 200, flat))
        small = images.small_png(path)
        self.assertLess(len(small), path.stat().st_size // 20)
        self.assertEqual(images.read_rgb(self.write(small)), (300, 200, flat))

    def test_halved_when_too_big(self):
        rng = random.Random(1)
        noise = [bytes(rng.randrange(256) for _ in range(3 * 400)) for _ in range(400)]
        path = self.write(stored_png(400, 400, noise))
        small = images.small_png(path, max_bytes=200 * 1024)
        width, height, _ = images.read_rgb(self.write(small))
        self.assertEqual((width, height), (200, 200))
        self.assertIsNone(images.small_png(path, max_bytes=1000))  # (never below 160 pixels)

    def test_not_a_png(self):
        self.assertIsNone(images.small_png(self.write(b"GIF89a")))
        self.assertIsNone(images.small_png(self.dir / "missing.png"))


class Schemas(unittest.TestCase):
    def test_keywords(self):
        schema = {
            "type": "object",
            "properties": {
                "n": {"type": "integer", "minimum": 1, "maximum": 3},
                "s": {"type": "string", "pattern": "^[a-z]+$", "maxLength": 4},
                "e": {"type": "array", "items": {"enum": ["a", "b"]}, "uniqueItems": True},
                "x": {"type": "number", "exclusiveMinimum": 0},
                "b": {"type": "boolean"},
                "z": {"type": ["string", "null"]},
            },
            "required": ["n"],
            "additionalProperties": False,
            "anyOf": [{"required": ["s"]}, {"required": ["e"]}],
        }
        self.assertEqual(schema_check.check({"n": 2, "s": "ab", "z": None}, schema), [])
        for wrong in (
            {"s": "ab"},
            {"n": True, "s": "ab"},
            {"n": 4, "s": "ab"},
            {"n": 1, "s": "AB"},
            {"n": 1, "s": "abcde"},
            {"n": 1, "e": ["a", "a"]},
            {"n": 1, "e": ["c"]},
            {"n": 1, "s": "a", "x": 0},
            {"n": 1, "s": "a", "q": 1},
            {"n": 1},
            {"n": 1, "s": "a", "b": "yes"},
            {"n": 1, "s": "a", "z": 3},
        ):
            self.assertTrue(schema_check.check(wrong, schema), wrong)

    def test_a_pattern_ends_at_the_end(self):
        schema = {"type": "string", "pattern": "^[a-z]{2,4}$", "description": "2 to 4 letters"}
        self.assertEqual(schema_check.check("abc", schema), [])
        problems = schema_check.check("abc\n", schema, "arguments.id")
        self.assertEqual(len(problems), 1)
        self.assertIn("2 to 4 letters", problems[0])

    def test_the_tools_schemas_take_their_failures(self):
        failure = {"ok": False, "error": "x", "usage": True}
        for tool in mcp_tools.TOOLS:
            self.assertEqual(schema_check.check(failure, tool.output_schema), [], tool.name)
            self.assertTrue(schema_check.check({"ok": True}, tool.output_schema), tool.name)


if __name__ == "__main__":
    unittest.main()
