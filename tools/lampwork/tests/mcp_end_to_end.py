# SPDX-License-Identifier: Apache-2.0
"""The MCP server end to end: ``lampwork mcp`` started as a subprocess and driven over stdio twice, once as a legacy
client (initialize, 2025-11-25) and once as a stateless one (2026-07-28 requests): tools/list, then lampwork_new into a
temporary folder, lampwork_build, lampwork_run, lampwork_check and lampwork_docs, with the results' shapes checked
against the tools' outputSchema and the contact sheets read back as PNGs. The stateless pass also breaks the game to
see the build error come back as a tool result. Then (POSIX) the shutdown: the end of input and SIGTERM in the middle
of a build leave nothing building. Needs CMake and a C++17 compiler; takes well under a minute.

    python3 tools/lampwork/tests/mcp_end_to_end.py [--work DIR] [--keep] [--command CMD]

--work is where the temporary projects go (default: the system's temporary folder); they are deleted when everything
passed, and kept to look at when something failed (or with --keep). --command starts another lampwork command's
server than this checkout's, such as an installed one (--command lampwork).
"""

from __future__ import annotations

import argparse
import base64
import json
import os
import queue
import shlex
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zlib
from pathlib import Path
from typing import Any, Dict, List, Optional

CHECKOUT = Path(__file__).resolve().parents[3]
CLI = CHECKOUT / "tools" / "lampwork"
sys.path.insert(0, str(CHECKOUT / "tools"))

from lampwork import schema_check  # noqa: E402  (the checkout's own, found through the line above)

TEMPLATES = sorted(d.name for d in (CLI / "templates").iterdir() if (d / "template.json").is_file())
MODERN = "2026-07-28"
LEGACY = "2025-11-25"
TOOLS = ["lampwork_new", "lampwork_build", "lampwork_run", "lampwork_check", "lampwork_docs"]
TIMEOUT = 300  # seconds a request may take
COMMAND = [sys.executable, str(CLI)]  # the lampwork command whose server is tested (--command replaces it)


class Failed(Exception):
    """A step didn't do what it should."""


def expect(condition: bool, what: str, shown: Any = None) -> None:
    if not condition:
        raise Failed(what + ("" if shown is None else "\n" + json.dumps(shown, indent=2)[:4000]))


def check_png(data: bytes) -> str:
    """Reads a PNG back: its signature, every chunk's CRC, IHDR, and the pixels' size. Returns "W x H"."""
    expect(data.startswith(b"\x89PNG\r\n\x1a\n"), "the image is a PNG")
    pos, kinds, idat = 8, [], b""
    width = height = 0
    while pos < len(data):
        (length,) = struct.unpack(">I", data[pos : pos + 4])
        kind, body = data[pos + 4 : pos + 8], data[pos + 8 : pos + 8 + length]
        (crc,) = struct.unpack(">I", data[pos + 8 + length : pos + 12 + length])
        expect(crc == zlib.crc32(kind + body) & 0xFFFFFFFF, f"the PNG's {kind!r} chunk has the right CRC")
        if kind == b"IHDR":
            width, height, depth, color = struct.unpack(">IIBB", body[:10])
            expect((depth, color) == (8, 2), "the PNG is 8-bit RGB")
        elif kind == b"IDAT":
            idat += body
        kinds.append(kind)
        pos += 12 + length
    expect(kinds[0] == b"IHDR" and kinds[-1] == b"IEND", "the PNG starts with IHDR and ends with IEND")
    expect(len(zlib.decompress(idat)) == height * (width * 3 + 1), "the PNG's pixels fill its IHDR size")
    return f"{width} x {height}"


class Client:
    """The server in a subprocess, and a client of one protocol version for it."""

    def __init__(self, version: str, cwd: Path):
        self.version = version
        self.modern = version == MODERN
        env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1")
        env.pop("LAMPWORK_PROJECT", None)
        self.proc = subprocess.Popen(
            [*COMMAND, "mcp"],
            cwd=str(cwd),
            env=env,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        self.lines: "queue.Queue[Optional[bytes]]" = queue.Queue()
        self.stderr: List[str] = []
        self.seen: List[Dict[str, Any]] = []  # every message the server sent
        self.next_id = 1
        self.readers = [threading.Thread(target=f, daemon=True) for f in (self._read_stdout, self._read_stderr)]
        for t in self.readers:
            t.start()

    def _read_stdout(self) -> None:
        for line in self.proc.stdout:
            self.lines.put(line)
        self.lines.put(None)

    def _read_stderr(self) -> None:
        for line in self.proc.stderr:
            self.stderr.append(line.decode("utf-8", "replace").rstrip())

    def send(self, message: Dict[str, Any]) -> None:
        self.proc.stdin.write((json.dumps(message) + "\n").encode("utf-8"))
        self.proc.stdin.flush()

    def params(self, params: Optional[Dict[str, Any]]) -> Dict[str, Any]:
        """A request's params, with the stateless protocol's _meta when this client speaks it."""
        params = dict(params or {})
        if self.modern:
            params["_meta"] = {
                "io.modelcontextprotocol/protocolVersion": MODERN,
                "io.modelcontextprotocol/clientCapabilities": {},
                "io.modelcontextprotocol/clientInfo": {"name": "lampwork-e2e", "version": "1"},
            }
        return params

    def start(self, method: str, params: Optional[Dict[str, Any]] = None) -> int:
        """Sends a request; its id."""
        rid = self.next_id
        self.next_id += 1
        self.send({"jsonrpc": "2.0", "id": rid, "method": method, "params": self.params(params)})
        return rid

    def wait(self, rid: int) -> Dict[str, Any]:
        """The answer to request rid (every line on stdout must be a JSON-RPC message)."""
        deadline = time.monotonic() + TIMEOUT
        while True:
            try:
                line = self.lines.get(timeout=max(0.1, deadline - time.monotonic()))
            except queue.Empty:
                raise Failed(f"no answer to request {rid} in {TIMEOUT} s") from None
            if line is None:
                raise Failed(f"the server's stdout closed before answering request {rid}:\n" + "\n".join(self.stderr))
            try:
                message = json.loads(line)
            except ValueError:
                raise Failed(f"stdout had a line that isn't JSON: {line[:200]!r}") from None
            expect(isinstance(message, dict) and message.get("jsonrpc") == "2.0", "a JSON-RPC 2.0 message", message)
            self.seen.append(message)
            if message.get("id") == rid and "method" not in message:
                return message

    def request(self, method: str, params: Optional[Dict[str, Any]] = None) -> Dict[str, Any]:
        """A request's result (fails on an error answer)."""
        answer = self.wait(self.start(method, params))
        expect("result" in answer, f"{method} answered with a result", answer)
        result = answer["result"]
        if self.modern:
            expect(result.get("resultType") == "complete", f"{method}: resultType complete", result)
            info = result.get("_meta", {}).get("io.modelcontextprotocol/serverInfo", {})
            expect(info.get("name") == "lampwork", f"{method}: serverInfo in _meta", result)
        else:
            expect("resultType" not in result, f"{method}: no resultType for a {self.version} client", result)
        return result

    def error(self, method: str, params: Optional[Dict[str, Any]] = None) -> Dict[str, Any]:
        """A request's error (fails on a result)."""
        answer = self.wait(self.start(method, params))
        expect("error" in answer and isinstance(answer["error"].get("code"), int), f"{method}: an error", answer)
        return answer["error"]

    def close(self) -> int:
        """Ends the input, as a client shuts a stdio server down; the exit status. Checks stderr's notes too."""
        self.proc.stdin.close()
        try:
            status = self.proc.wait(timeout=60)
        finally:
            if self.proc.poll() is None:
                self.proc.kill()
        for t in self.readers:
            t.join(timeout=10)
        bad = [line for line in self.stderr if "outputSchema" in line or "Traceback" in line]
        expect(not bad, "the server's stderr has no schema mismatches or tracebacks", bad)
        return status


def call_tool(client: Client, tools: Dict[str, Dict[str, Any]], name: str, arguments: Dict[str, Any]) -> tuple:
    """Calls a tool: (structuredContent, its text, its image or None, isError), with the shapes checked."""
    started = time.monotonic()
    r = client.request("tools/call", {"name": name, "arguments": arguments})
    took = time.monotonic() - started
    content = r.get("content")
    expect(isinstance(content, list) and content and content[0]["type"] == "text", f"{name}: a text summary first", r)
    sc = r.get("structuredContent")
    expect(isinstance(sc, dict), f"{name}: structuredContent", r)
    schema = tools[name]["outputSchema"]
    expect(all(k in sc for k in schema["required"]), f"{name}: structuredContent has outputSchema's required", sc)
    problems = schema_check.check(sc, schema)
    expect(not problems, f"{name}: structuredContent matches its outputSchema: {problems}", sc)
    expect(r.get("isError") is (not sc["ok"]), f"{name}: isError is true exactly when ok is false", r)
    images = [c for c in content if c["type"] == "image"]
    expect(len(images) <= 1, f"{name}: at most one image", content)
    image = None
    if images:
        expect(images[0]["mimeType"] == "image/png", f"{name}: the image is image/png")
        image = check_png(base64.b64decode(images[0]["data"], validate=True))
    texts = [c["text"] for c in content if c["type"] == "text"]
    if name != "lampwork_docs":
        expect(json.loads(texts[-1]) == sc, f"{name}: the last text block is structuredContent as JSON", texts[-1])
    return sc, texts[0], image, took


def tools_list(client: Client) -> Dict[str, Dict[str, Any]]:
    r = client.request("tools/list")
    names = [t["name"] for t in r["tools"]]
    expect(names == TOOLS, "tools/list gives the five tools in order", names)
    for t in r["tools"]:
        expect(t["inputSchema"].get("type") == "object", f"{t['name']}: inputSchema is an object schema", t)
        expect("project" in t["inputSchema"]["properties"], f"{t['name']}: takes project", t)
        expect(t["outputSchema"].get("type") == "object", f"{t['name']}: has an outputSchema", t)
        hints = t["annotations"]
        expect(hints["destructiveHint"] is False, f"{t['name']}: destructiveHint false", t)
        expect(hints["readOnlyHint"] is (t["name"] == "lampwork_docs"), f"{t['name']}: readOnlyHint only for docs", t)
    if client.modern:
        expect(r.get("ttlMs", -1) >= 0 and r.get("cacheScope") in ("public", "private"), "tools/list cache hints", r)
    template = r["tools"][0]["inputSchema"]["properties"]["template"]
    expect(template["enum"] == TEMPLATES, "lampwork_new offers every template on disk", template)
    expect(all(f"{t}: " in template["description"] for t in TEMPLATES), "and describes each", template)
    return {t["name"]: t for t in r["tools"]}


def the_loop(client: Client, root: Path, game: str) -> List[str]:
    """tools/list, then new, build, run, check and docs; the lines it reports."""
    done: List[str] = []
    tools = tools_list(client)
    project = str(root / game)

    sc, text, _, took = call_tool(
        client, tools, "lampwork_new", {"project": project, "name": "Lantern Test", "id": game}
    )
    expect(sc["ok"] and f"game/{game}.cpp" in sc["files"] and text.startswith("Made"), "new made the project", sc)
    again, _, _, _ = call_tool(client, tools, "lampwork_new", {"project": project})
    expect(not again["ok"] and again["usage"] and "isn't empty" in again["error"], "new refuses a used folder", again)
    done.append(f"new: {len(sc['files'])} files ({took:.1f} s)")

    sc, text, _, took = call_tool(client, tools, "lampwork_build", {"project": project})
    expect(sc["ok"] and sc["errors"] == 0 and sc["targets"]["run"], "the template builds", sc)
    expect(text.startswith("Built"), "build's summary leads with the outcome", text)
    done.append(f"build: {sc['targets']['run']} ({took:.1f} s)")

    sc, text, image, took = call_tool(client, tools, "lampwork_run", {"project": project, "scenario": "smoke"})
    expect(sc["ok"] and sc["expect_ok"] and sc["frames_run"] > 0, "the smoke scenario's expectations hold", sc)
    expect(image is not None and "shown below" in text, "run returns the contact sheet as an image", text)
    expect(
        "speed=" in sc.get("inspect", "") and "inspect() at the end: x=" in text, "run says the game's inspect()", text
    )
    done.append(f"run smoke: {len(sc['expect'])} expectations held, sheet {image} ({took:.1f} s)")

    arguments = {"project": project, "input": "y=1@0s-2s; action@2s", "seconds": 3, "image": False}
    sc, text, image, took = call_tool(client, tools, "lampwork_run", arguments)
    expect(sc["ok"] and sc["frames_run"] == 90 and image is None, "a run of input alone, without its image", sc)
    done.append(f"run input: {sc['frames_run']} frames ({took:.1f} s)")

    sc, text, image, took = call_tool(client, tools, "lampwork_check", {"project": project})
    failed = [c for c in sc.get("checks", []) if not c["ok"]]
    expect(sc["ok"] and not failed and len(sc["checks"]) >= 10, "the template passes every check", failed or sc)
    expect(text.startswith("Check passed") and image is not None, "check's summary and contact sheet", text)
    done.append(f"check: {len(sc['checks'])} passed, sheet {image} ({took:.1f} s)")

    sc, text, _, took = call_tool(client, tools, "lampwork_docs", {"project": project, "query": "draw_box", "limit": 2})
    expect(sc["results"][0]["symbol"] == "lampwork::draw_box", "docs finds draw_box", sc)
    expect("lampwork_3d.h" in text, "docs' text names the header", text)
    done.append(f"docs: {sc['results'][0]['file']}:{sc['results'][0]['line']} ({took:.1f} s)")
    return done


def legacy_pass(root: Path) -> List[str]:
    client = Client(LEGACY, root)
    init = client.wait(
        client.start(
            "initialize",
            {"protocolVersion": LEGACY, "capabilities": {}, "clientInfo": {"name": "lampwork-e2e", "version": "1"}},
        )
    )["result"]
    expect(
        init["protocolVersion"] == LEGACY and "tools" in init["capabilities"], "initialize agrees on 2025-11-25", init
    )
    client.send({"jsonrpc": "2.0", "method": "notifications/initialized"})
    expect(client.request("ping") == {}, "ping answers {}")
    done = [f"initialize: {init['serverInfo']['name']} {init['serverInfo']['version']}, protocol {LEGACY}"]
    done += the_loop(client, root, "legacy_game")
    status = client.close()
    expect(status == 0, f"the server exits 0 at the end of its input (it was {status})")
    return [f"legacy {LEGACY}: {line}" for line in done]


def modern_pass(root: Path) -> List[str]:
    client = Client(MODERN, root)
    found = client.request("server/discover")
    expect(MODERN in found["supportedVersions"] and LEGACY in found["supportedVersions"], "discover's versions", found)
    expect("tools" in found["capabilities"] and found["ttlMs"] >= 0, "discover's capabilities and cache hints", found)
    meta = {"io.modelcontextprotocol/protocolVersion": "1900-01-01", "io.modelcontextprotocol/clientCapabilities": {}}
    bad = client.wait(_raw(client, "tools/list", {"_meta": meta}))["error"]
    expect(bad["code"] == -32022 and MODERN in bad["data"]["supported"], "an unknown version: -32022", bad)
    bare = client.wait(_raw(client, "tools/list", {}))["error"]
    expect(bare["code"] == -32602, "a request without _meta (and no initialize): -32602", bare)
    done = [f"server/discover: {', '.join(found['supportedVersions'])}"]
    done += the_loop(client, root, "modern_game")
    tools = {t["name"]: t for t in client.request("tools/list")["tools"]}
    project = root / "modern_game"

    # a mistake, read back as a tool result with isError: file:line: message
    source = project / "game" / "modern_game.cpp"
    text = source.read_text(encoding="utf-8").splitlines(keepends=True)
    step = next(i for i, line in enumerate(text) if "void step(" in line)
    at = next(i for i in range(step, len(text)) if text[i].rstrip().endswith("{")) + 1
    text.insert(at, "        draw_cube();\n")
    source.write_text("".join(text), encoding="utf-8")
    sc, summary, _, took = call_tool(client, tools, "lampwork_build", {"project": str(project)})
    first = sc["diagnostics"][0] if sc.get("diagnostics") else {}
    expect(
        not sc["ok"] and first.get("file") == "game/modern_game.cpp" and first.get("line") == at + 1, "the error", sc
    )
    expect(summary.startswith("Build FAILED") and f"game/modern_game.cpp:{at + 1}" in summary, "it leads", summary)
    sc, summary, image, _ = call_tool(client, tools, "lampwork_run", {"project": str(project)})
    expect(sc["error"] == "the build failed" and image is None, "run reports the failed build", sc)
    done.append(f"build error: {first['file']}:{first['line']}: {first['message']} ({took:.1f} s)")

    unknown = client.error("tools/call", {"name": "lampwork_frob", "arguments": {}})
    expect(unknown["code"] == -32602, "an unknown tool is a protocol error", unknown)
    wrong, summary, _, _ = call_tool(client, tools, "lampwork_run", {"project": str(project), "seconds": "ten"})
    expect(wrong["usage"] and "seconds" in wrong["error"], "a wrong argument is a tool error", wrong)
    prompt = client.request("prompts/get", {"name": "new_game", "arguments": {"idea": "a marble on a hill"}})
    expect("lampwork_new" in prompt["messages"][0]["content"]["text"], "the new_game prompt", prompt)
    page = client.request("resources/read", {"uri": "lampwork://docs/scenarios"})
    expect("expect" in page["contents"][0]["text"], "the scenarios page as a resource", page)
    done.append("errors, the prompt and a resource: ok")

    # each other template made (the command line's end-to-end test builds, runs and checks them)
    for name in [t for t in TEMPLATES if t != "minimal"]:
        game = f"{name}_game"
        sc, summary, _, _ = call_tool(client, tools, "lampwork_new", {"project": str(root / game), "template": name})
        expect(sc["ok"] and sc["template"] == name and f"game/{game}.cpp" in sc["files"], f"new from {name}", sc)
        expect(f"from the {name} template" in summary, f"new's summary names the {name} template", summary)
    done.append(f"templates: {', '.join(TEMPLATES)} made")

    # a cancelled call is never answered; the worker takes the next one
    cancelled = client.start("tools/call", {"name": "lampwork_check", "arguments": {"project": str(project)}})
    client.send({"jsonrpc": "2.0", "method": "notifications/cancelled", "params": {"requestId": cancelled}})
    after = client.request("tools/call", {"name": "lampwork_docs", "arguments": {"page": "checks"}})
    nxt = client.wait(client.start("tools/call", {"name": "lampwork_build", "arguments": {"project": str(project)}}))
    expect("result" in nxt and after["structuredContent"]["ok"], "calls after a cancelled one are answered", nxt)
    expect(not [m for m in client.seen if m.get("id") == cancelled], "the cancelled call got no answer")
    done.append("cancellation: ok")

    status = client.close()
    expect(status == 0, f"the server exits 0 at the end of its input (it was {status})")
    return [f"stateless {MODERN}: {line}" for line in done]


def _building(project: Path) -> List[str]:
    """The processes whose command lines name the project's folder (its build tool and compilers)."""
    ps = subprocess.run(["ps", "-ax", "-o", "pid=,command="], capture_output=True, text=True, check=True).stdout
    me = str(os.getpid())
    return [line.strip() for line in ps.splitlines() if str(project) in line and line.split()[0] != me]


def _gone(project: Path, seconds: float) -> List[str]:
    """What still builds in the project after up to seconds (an empty list: nothing)."""
    deadline = time.monotonic() + seconds
    left = _building(project)
    while left and time.monotonic() < deadline:
        time.sleep(0.1)
        left = _building(project)
    return left


def shutdown_pass(root: Path) -> List[str]:
    """A client going away mid-build: closing the input, then SIGTERM. Nothing may go on building."""
    if os.name != "posix":
        return ["shutdown: skipped (POSIX only)"]
    project = root / "legacy_game"
    done = []
    client = Client(MODERN, root)
    build = {"name": "lampwork_build", "arguments": {"project": str(project), "clean": True}}
    calls = [client.start("tools/call", build) for _ in range(3)]
    deadline = time.monotonic() + 60
    while not _building(project) and time.monotonic() < deadline:
        time.sleep(0.05)
    started = time.monotonic()
    status = client.close()
    took = time.monotonic() - started
    answered = [m for m in client.seen if m.get("id") in calls]
    expect(status == 0 and took < 15, f"the server exits soon after its input ends ({took:.1f} s, status {status})")
    expect(not answered and not _gone(project, 5), "nothing answered, nothing left building", _building(project))
    done.append(f"end of input mid-build: exited in {took:.1f} s, nothing left building")

    client = Client(MODERN, root)
    client.start("tools/call", {"name": "lampwork_build", "arguments": {"project": str(project), "clean": True}})
    deadline = time.monotonic() + 60
    while not _building(project) and time.monotonic() < deadline:
        time.sleep(0.05)
    expect(bool(_building(project)), "a build started")
    client.proc.send_signal(signal.SIGTERM)
    status = client.proc.wait(timeout=30)
    expect(status != 0, "SIGTERM ends the server", status)
    left = _gone(project, 5)
    expect(not left, "SIGTERM leaves nothing building", left)
    done.append(f"SIGTERM mid-build: status {status}, nothing left building")

    client = Client(MODERN, root)  # (its lock, left by the killed server, is taken over)
    tools = tools_list(client)
    sc, _, _, took = call_tool(client, tools, "lampwork_build", {"project": str(project)})
    expect(sc["ok"], "the next build works", sc)
    client.close()
    done.append(f"the next build: ok ({took:.1f} s)")
    return [f"shutdown: {line}" for line in done]


def _raw(client: Client, method: str, params: Dict[str, Any]) -> int:
    """Sends a request with exactly these params (no _meta added); its id."""
    rid = client.next_id
    client.next_id += 1
    client.send({"jsonrpc": "2.0", "id": rid, "method": method, "params": params})
    return rid


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--work", help="where the temporary projects go")
    ap.add_argument("--keep", action="store_true", help="keep the projects afterwards")
    ap.add_argument("--command", help="the lampwork command to test (default: this checkout's, with this Python)")
    args = ap.parse_args()
    if args.command:
        COMMAND[:] = shlex.split(args.command)
    if args.work:
        Path(args.work).mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix="lampwork-mcp-e2e-", dir=args.work)).resolve()
    start = time.monotonic()
    try:
        for step in (legacy_pass, modern_pass, shutdown_pass):
            for line in step(root):
                print(line, flush=True)
    except (Failed, subprocess.TimeoutExpired) as e:
        print(f"FAILED: {e}\n(the projects are kept in {root})", file=sys.stderr)
        return 1
    print(f"mcp end to end: passed in {time.monotonic() - start:.1f} s")
    if args.keep:
        print(f"(kept in {root})")
    else:
        shutil.rmtree(root, ignore_errors=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
