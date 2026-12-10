# SPDX-License-Identifier: Apache-2.0
"""The MCP server: ``python3 tools/lampwork mcp`` speaks the Model Context Protocol on stdin and stdout.

Messages are JSON-RPC 2.0, one a line; only protocol messages go to stdout, and the server's own notes go to stderr.
Both eras of the protocol are served:

- 2026-07-28 (modern, stateless): there is no handshake. Every request carries its protocol version and the client's
  capabilities in params._meta ("io.modelcontextprotocol/protocolVersion", ".../clientCapabilities"); results carry
  resultType and the server's identity, and lists carry caching hints. server/discover says what is supported.
- 2025-11-25, 2025-06-18 and 2025-03-26 (legacy): the client opens with initialize, the server answers with the
  version to use (the one asked for, else 2025-11-25), and requests without _meta use it for the rest of the process.

A version the server doesn't know is answered with UnsupportedProtocolVersionError (-32022) and the supported list.
Tool calls run one at a time on a worker thread, in the order they came, so the server keeps reading (a cancellation,
a docs search) while a build runs. A cancelled call that hasn't started is dropped; one that has is stopped, with the
programs it started (the build tool and compilers, the runner), and isn't answered. The end of input is the client
going away: the calls not started are dropped, the running one is stopped, and the server exits. So does SIGTERM
(and SIGHUP, or CTRL_BREAK on Windows), after stopping those programs.
"""

from __future__ import annotations

import base64
import json
import os
import queue
import signal
import sys
import threading
import traceback
from dataclasses import dataclass
from pathlib import Path
from typing import Any, BinaryIO, Dict, List, Optional, Tuple

from . import VERSION, mcp_prompts, mcp_resources, mcp_tools, new, procs, schema_check
from .mcp_tools import Place, Tool
from .util import UVX

MODERN = ("2026-07-28",)
LEGACY = ("2025-11-25", "2025-06-18", "2025-03-26")
SUPPORTED = MODERN + LEGACY

META_VERSION = "io.modelcontextprotocol/protocolVersion"
META_CAPABILITIES = "io.modelcontextprotocol/clientCapabilities"
META_SERVER = "io.modelcontextprotocol/serverInfo"
META_SUBSCRIPTION = "io.modelcontextprotocol/subscriptionId"

PARSE_ERROR = -32700
INVALID_REQUEST = -32600
METHOD_NOT_FOUND = -32601
INVALID_PARAMS = -32602
INTERNAL_ERROR = -32603
UNSUPPORTED_VERSION = -32022
LEGACY_RESOURCE_NOT_FOUND = -32002  # (2025-11-25 and earlier; 2026-07-28 uses -32602)

# Caching hints (ttlMs, cacheScope) for the results that carry them: the tools and prompts don't change while the
# server runs; the docs and headers can, when someone edits the checkout.
STATIC = (3600000, "public")
FILES = (60000, "private")

COMMON = {
    "tools/list",
    "tools/call",
    "prompts/list",
    "prompts/get",
    "resources/list",
    "resources/read",
    "resources/templates/list",
}
MODERN_ONLY = {"server/discover", "subscriptions/listen"}

INSTRUCTIONS = (
    "Make, build, run and check games for the Lampwork 3D Engine (C++17, a 240 x 240 frame drawn in software, made "
    "for ESP32 boards). Start with the new_game prompt or lampwork_new, then loop: change game/<id>.cpp, "
    "lampwork_build, lampwork_run (look at the contact sheet), a scenario with expectations for each feature, "
    "lampwork_check. Look the engine's API up with lampwork_docs instead of guessing. A game is done when "
    "lampwork_check passes with full: true. Every tool takes project: the game's folder (default: the server's "
    "working folder, or LAMPWORK_PROJECT)."
)


class RpcError(Exception):
    """A JSON-RPC error answer."""

    def __init__(self, code: int, message: str, data: Any = None):
        super().__init__(message)
        self.code, self.message, self.data = code, message, data


@dataclass(frozen=True)
class Era:
    """How a request is served: its protocol version, and whether that is the stateless (modern) kind."""

    version: str
    modern: bool


@dataclass
class Job:
    """A tool call waiting for (or on) the worker."""

    key: Tuple[str, Any]
    id: Any
    era: Era
    tool: Tool
    arguments: Dict[str, Any]


def log(message: str) -> None:
    """A note for people, on stderr (the protocol has stdout)."""
    sys.stderr.write(f"lampwork mcp: {message}\n")
    sys.stderr.flush()


def _valid_id(value: Any) -> bool:
    return isinstance(value, str) or (isinstance(value, int) and not isinstance(value, bool))


def _key(value: Any) -> Tuple[str, Any]:
    """A request id as a key: 1 and "1" are different ids."""
    return (type(value).__name__, value)


def server_info(version: str) -> Dict[str, Any]:
    info: Dict[str, Any] = {"name": "lampwork", "version": VERSION}
    if version >= "2025-06-18":
        info["title"] = "Lampwork 3D Engine: game tools"
    return info


def _plain(listing: Dict[str, Any], version: str) -> Dict[str, Any]:
    """A prompt as a client before 2025-06-18 knows it: without the display titles."""
    if version >= "2025-06-18":
        return listing
    out = {k: v for k, v in listing.items() if k != "title"}
    if "arguments" in out:
        out["arguments"] = [{k: v for k, v in a.items() if k != "title"} for a in out["arguments"]]
    return out


class Server:
    """One server: the protocol's state for this process (the legacy handshake, the calls in flight)."""

    def __init__(self, out: BinaryIO, place: Place):
        self.place = place
        self.legacy_version: Optional[str] = None  # set by initialize
        self._out = out
        self._write_lock = threading.Lock()
        self._state_lock = threading.Lock()
        self._closed = False
        self._pending: Dict[Tuple[str, Any], Job] = {}
        self._cancelled: set = set()
        self._running: Optional[Tuple[str, Any]] = None  # the call on the worker now
        self._closing = False
        self._subscriptions: Dict[Tuple[str, Any], Any] = {}  # open subscriptions/listen requests: key -> id
        self._queue: "queue.Queue[Optional[Job]]" = queue.Queue()
        self._worker = threading.Thread(target=self._work, name="lampwork-mcp-tools", daemon=True)
        self._worker.start()

    # ---- the wire ----------------------------------------------------------------------------------------------

    def send(self, message: Dict[str, Any]) -> None:
        """Writes one message as one line (JSON escapes newlines inside strings, so there are none in it)."""
        data = (json.dumps(message, ensure_ascii=False, separators=(",", ":")) + "\n").encode("utf-8")
        with self._write_lock:
            if self._closed:
                return
            try:
                self._out.write(data)
                self._out.flush()
            except (BrokenPipeError, OSError) as e:
                self._closed = True
                log(f"the client stopped reading ({e})")

    def _error(self, rid: Any, code: int, message: str, data: Any = None) -> None:
        error: Dict[str, Any] = {"code": code, "message": message}
        if data is not None:
            error["data"] = data
        reply: Dict[str, Any] = {"jsonrpc": "2.0"}
        if rid is not None:  # (no id when it couldn't be read: the MCP schema has the id optional, never null)
            reply["id"] = rid
        reply["error"] = error
        self.send(reply)

    def _reply(self, rid: Any, result: Dict[str, Any], era: Optional[Era], cache: Optional[Tuple] = None) -> None:
        if era is not None and era.modern:
            result = dict(result, resultType="complete")
            result["_meta"] = dict(result.get("_meta", {}), **{META_SERVER: server_info(era.version)})
            if cache:
                result["ttlMs"], result["cacheScope"] = cache
        self.send({"jsonrpc": "2.0", "id": rid, "result": result})

    def serve(self, stdin: BinaryIO) -> None:
        """Reads messages until the end of input, then stops (see close)."""
        while True:
            line = stdin.readline()
            if not line:
                break
            self.handle(line)
        self.close()

    def close(self) -> None:
        """The client has gone: the calls not started are dropped, the running one is stopped (with its programs) and
        not answered, and open subscriptions end."""
        with self._state_lock:
            self._closing = True
            self._cancelled.update(self._pending)
        procs.stop(wait=True)
        self._queue.put(None)
        self._worker.join()
        procs.reset()  # (nothing runs now; the process exits, or, in a test, another server starts)
        with self._state_lock:
            open_subscriptions = list(self._subscriptions.values())
            self._subscriptions.clear()
        for rid in open_subscriptions:  # (a graceful end, as the server closes)
            self._reply(rid, {"_meta": {META_SUBSCRIPTION: rid}}, Era(MODERN[0], True))

    # ---- messages ----------------------------------------------------------------------------------------------

    def handle(self, line: bytes) -> None:
        """One line from the client."""
        text = line.strip()
        if not text:
            return
        try:
            message = json.loads(text.decode("utf-8"))
        except (UnicodeDecodeError, ValueError) as e:
            self._error(None, PARSE_ERROR, f"Parse error: {e}")
            return
        if isinstance(message, list):
            self._error(None, INVALID_REQUEST, "Invalid Request: batches aren't supported; send one message a line")
            return
        rid = message.get("id") if isinstance(message, dict) else None
        rid = rid if _valid_id(rid) else None
        if not isinstance(message, dict) or message.get("jsonrpc") != "2.0":
            self._error(rid, INVALID_REQUEST, 'Invalid Request: a JSON-RPC 2.0 object, with "jsonrpc": "2.0"')
            return
        method = message.get("method")
        if method is None and ("result" in message or "error" in message):
            return  # (an answer: this server sends no requests, so there is nothing it answers)
        if not isinstance(method, str):
            self._error(rid, INVALID_REQUEST, "Invalid Request: method must be a string")
            return
        if "id" not in message:
            self._notification(method, message.get("params"))
            return
        if rid is None:
            self._error(None, INVALID_REQUEST, "Invalid Request: id must be a string or an integer")
            return
        try:
            self._request(rid, method, message.get("params"))
        except RpcError as e:
            self._error(rid, e.code, e.message, e.data)
        except Exception as e:  # (a bug here: say so, and keep serving)
            log("".join(traceback.format_exception(type(e), e, e.__traceback__)).rstrip())
            self._error(rid, INTERNAL_ERROR, f"Internal error: {type(e).__name__}: {e}")

    def _notification(self, method: str, params: Any) -> None:
        if method == "notifications/cancelled" and isinstance(params, dict) and _valid_id(params.get("requestId")):
            self.cancel(params["requestId"], params.get("reason"))
        # (notifications/initialized and the rest need nothing; unknown ones are ignored, as notifications are)

    def cancel(self, rid: Any, reason: Any = None) -> None:
        """Stops answering a request: a subscription ends, a call that hasn't started is dropped, and the running one
        is stopped."""
        key = _key(rid)
        with self._state_lock:
            if self._subscriptions.pop(key, None) is not None:
                return
            if key not in self._pending:
                return  # (unknown, or already answered)
            self._cancelled.add(key)
            if self._running == key:  # (under the lock: the worker can't move on to the next call meanwhile)
                procs.stop(wait=False)
        log(f"request {rid!r} cancelled" + (f": {reason}" if isinstance(reason, str) and reason else ""))

    def _era(self, params: Dict[str, Any]) -> Era:
        """The protocol a request is served by: its own _meta's (modern), else the handshake's (legacy)."""
        meta = params.get("_meta")
        version = meta.get(META_VERSION) if isinstance(meta, dict) else None
        if version is not None:
            if not isinstance(version, str):
                raise RpcError(INVALID_PARAMS, f"Invalid params: _meta {META_VERSION} must be a string")
            if version not in SUPPORTED:
                raise RpcError(
                    UNSUPPORTED_VERSION,
                    "Unsupported protocol version",
                    {"supported": list(SUPPORTED), "requested": version},
                )
            if not isinstance(meta.get(META_CAPABILITIES), dict):
                raise RpcError(INVALID_PARAMS, f"Invalid params: _meta needs {META_CAPABILITIES} (an object)")
            return Era(version, version in MODERN)
        if self.legacy_version is not None:
            return Era(self.legacy_version, False)
        raise RpcError(
            INVALID_PARAMS,
            f"Invalid params: no {META_VERSION} in params._meta. Send it with {META_CAPABILITIES} on every request "
            f"(protocol {MODERN[0]}), or open with initialize ({', '.join(LEGACY)})",
        )

    def _request(self, rid: Any, method: str, params: Any) -> None:
        if params is None:
            params = {}
        if not isinstance(params, dict):
            raise RpcError(INVALID_PARAMS, "Invalid params: params must be an object")
        if method == "initialize":
            self._reply(rid, self._initialize(params), None)
            return
        if method == "ping":  # (the legacy versions' liveness check; 2026-07-28 has none)
            meta = params.get("_meta")
            if isinstance(meta, dict) and meta.get(META_VERSION) in MODERN:
                raise RpcError(METHOD_NOT_FOUND, f"Method not found: ping (protocol {MODERN[0]} has no ping)")
            self._reply(rid, {}, None)
            return
        if method not in COMMON and method not in MODERN_ONLY:
            raise RpcError(METHOD_NOT_FOUND, f"Method not found: {method}")
        era = self._era(params)
        if method in MODERN_ONLY and not era.modern:
            raise RpcError(METHOD_NOT_FOUND, f"Method not found: {method} (protocol {era.version} has none)")
        if method.endswith("/list") and params.get("cursor") is not None:
            raise RpcError(INVALID_PARAMS, "Invalid params: unknown cursor (every list here fits on one page)")
        if method == "server/discover":
            capabilities = {"tools": {}, "prompts": {}, "resources": {}}
            result = {"supportedVersions": list(SUPPORTED), "capabilities": capabilities, "instructions": INSTRUCTIONS}
            self._reply(rid, result, era, STATIC)
        elif method == "tools/list":
            self._reply(rid, {"tools": [t.listing(era.version) for t in mcp_tools.TOOLS]}, era, STATIC)
        elif method == "tools/call":
            self._tools_call(rid, params, era)
        elif method == "prompts/list":
            prompts = [_plain(p, era.version) for p in mcp_prompts.PROMPTS]
            self._reply(rid, {"prompts": prompts}, era, STATIC)
        elif method == "prompts/get":
            try:
                result = mcp_prompts.get(params.get("name"), params.get("arguments") or {})
            except mcp_prompts.PromptError as e:
                raise RpcError(INVALID_PARAMS, f"Invalid params: {e}") from None
            self._reply(rid, result, era)
        elif method == "resources/list":
            listed = [_plain(r.listing(), era.version) for r in mcp_resources.resources(self._checkout())]
            self._reply(rid, {"resources": listed}, era, FILES)
        elif method == "resources/templates/list":
            self._reply(rid, {"resourceTemplates": []}, era, STATIC)
        elif method == "resources/read":
            self._resources_read(rid, params, era)
        elif method == "subscriptions/listen":
            self._listen(rid, params)

    def _initialize(self, params: Dict[str, Any]) -> Dict[str, Any]:
        """The legacy handshake: the version asked for when it is one of the legacy ones, else the newest of them."""
        requested = params.get("protocolVersion")
        if not isinstance(requested, str):
            raise RpcError(INVALID_PARAMS, "Invalid params: initialize needs protocolVersion (a string)")
        chosen = requested if requested in LEGACY else LEGACY[0]
        self.legacy_version = chosen
        client = params.get("clientInfo")
        if isinstance(client, dict):
            log(f"initialize from {client.get('name')} {client.get('version')}: protocol {chosen}")
        capabilities = {
            "tools": {"listChanged": False},
            "prompts": {"listChanged": False},
            "resources": {"subscribe": False, "listChanged": False},
        }
        return {
            "protocolVersion": chosen,
            "capabilities": capabilities,
            "serverInfo": server_info(chosen),
            "instructions": INSTRUCTIONS,
        }

    def _checkout(self) -> Path:
        return mcp_tools.docs_checkout(self.place.default_project)

    def _resources_read(self, rid: Any, params: Dict[str, Any], era: Era) -> None:
        uri = params.get("uri")
        if not isinstance(uri, str):
            raise RpcError(INVALID_PARAMS, "Invalid params: resources/read needs uri (a string)")
        found = mcp_resources.find(self._checkout(), uri)
        if found is None:
            code = INVALID_PARAMS if era.modern else LEGACY_RESOURCE_NOT_FOUND
            raise RpcError(code, "Resource not found", {"uri": uri})
        self._reply(rid, {"contents": [found.contents()]}, era, FILES)

    def _listen(self, rid: Any, params: Dict[str, Any]) -> None:
        """Opens a subscription: nothing here changes while the server runs, so it is acknowledged with none of the
        notification types asked for, and stays open until the client cancels it (or the server ends)."""
        key = _key(rid)
        with self._state_lock:
            if key in self._subscriptions or key in self._pending:
                raise RpcError(INVALID_REQUEST, f"Invalid Request: id {rid!r} is already in use")
            self._subscriptions[key] = rid
        ack = {"_meta": {META_SUBSCRIPTION: rid}, "notifications": {}}
        self.send({"jsonrpc": "2.0", "method": "notifications/subscriptions/acknowledged", "params": ack})

    # ---- tool calls --------------------------------------------------------------------------------------------

    def _tools_call(self, rid: Any, params: Dict[str, Any], era: Era) -> None:
        name = params.get("name")
        if not isinstance(name, str):
            raise RpcError(INVALID_PARAMS, "Invalid params: tools/call needs name (a string)")
        tool = mcp_tools.BY_NAME.get(name)
        if tool is None:
            raise RpcError(INVALID_PARAMS, f"Unknown tool: {name} (tools: {', '.join(mcp_tools.BY_NAME)})")
        arguments = params.get("arguments")
        arguments = {} if arguments is None else arguments
        if not isinstance(arguments, dict):
            raise RpcError(INVALID_PARAMS, "Invalid params: tools/call's arguments must be an object")
        job = Job(_key(rid), rid, era, tool, arguments)
        if tool.quick:
            self._reply(rid, self._run_tool(job), era)
            return
        with self._state_lock:
            if job.key in self._pending or job.key in self._subscriptions:
                raise RpcError(INVALID_REQUEST, f"Invalid Request: id {rid!r} is already in use")
            self._pending[job.key] = job
        self._queue.put(job)

    def _run_tool(self, job: Job) -> Dict[str, Any]:
        """A tool call's result, shaped for the request's protocol version."""
        outcome = mcp_tools.call(job.tool, job.arguments, self.place)
        mismatch = schema_check.check(outcome.structured, job.tool.output_schema, "structuredContent")
        if mismatch:  # (a bug in the tools: worth a note, not worth failing the call)
            log(f"{job.tool.name}: the result doesn't match its outputSchema: {'; '.join(mismatch[:3])}")
        content = [{"type": "text", "text": outcome.text}]
        if outcome.image:
            content.append(
                {"type": "image", "data": base64.b64encode(outcome.image).decode("ascii"), "mimeType": "image/png"}
            )
        if outcome.json_text:  # (the result as JSON text too, for clients that don't read structuredContent)
            content.append({"type": "text", "text": json.dumps(outcome.structured, ensure_ascii=False)})
        result: Dict[str, Any] = {"content": content, "isError": outcome.is_error}
        if job.era.version >= "2025-06-18":  # (structured content came with 2025-06-18)
            result["structuredContent"] = outcome.structured
        return result

    def _work(self) -> None:
        """The worker: runs the queued tool calls one at a time, and answers the ones not cancelled meanwhile."""
        while True:
            job = self._queue.get()
            if job is None:
                return
            with self._state_lock:
                dropped = job.key in self._cancelled
                self._running = None if dropped else job.key
            answer: Any = None
            if not dropped:
                try:
                    answer = self._run_tool(job)
                except Exception as e:
                    log("".join(traceback.format_exception(type(e), e, e.__traceback__)).rstrip())
                    answer = RpcError(INTERNAL_ERROR, f"Internal error: {type(e).__name__}: {e}")
            with self._state_lock:
                dropped = job.key in self._cancelled
                self._cancelled.discard(job.key)
                self._pending.pop(job.key, None)
                self._running = None
                if not self._closing:
                    procs.reset()  # (a cancellation stopped only that call: the next one may start programs)
            if dropped:
                continue
            if isinstance(answer, RpcError):
                self._error(job.id, answer.code, answer.message, answer.data)
            else:
                self._reply(job.id, answer, job.era)


def _arguments(tool: Tool) -> List[str]:
    lines = []
    for name, schema in tool.input_schema["properties"].items():
        kind = schema.get("type", "")
        if "enum" in schema:
            kind += ": " + " | ".join(map(str, schema["enum"]))
        elif schema.get("items", {}).get("enum"):
            kind += " of: " + ", ".join(schema["items"]["enum"])
        lines.append(f"- `{name}` ({kind}): {schema.get('description', '')}")
    return lines


def docs_page() -> str:
    """The mcp-tools docs page (lampwork docs --page mcp-tools): starting the server, and its tools with every
    argument, prompt and resources, from the code. docs/mcp.md (the mcp page) is the guide to setting it up."""
    words = new.mcp_server_command() or [*UVX, "mcp"]  # (through uvx, which writes none: its line, for a client)
    config = {"mcpServers": {"lampwork": {"command": words[0], "args": words[1:]}}}
    out = [
        "# The MCP server's tools, prompt and resources",
        "",
        "This page is made from the server's code. The mcp page (`lampwork docs --page mcp`, docs/mcp.md) says how to "
        "set the server up in each MCP client, with an example session and troubleshooting.",
        "",
        "`lampwork mcp` serves the commands as MCP tools on stdio, for MCP clients (coding agents and their hosts). "
        "Each tool calls the same code as its command and returns the same JSON (as structuredContent), a short "
        "summary that leads with what matters, and for lampwork_run and lampwork_check the contact sheet as an "
        "image. `lampwork new` writes a `.mcp.json` like this into each project it makes, except through uvx (whose "
        "folder in uv's cache can be emptied: `lampwork mcp --setup` prints a client's setup instead):",
        "",
        "```json",
        json.dumps(config, indent=2),
        "```",
        "",
        "`lampwork mcp --setup [CLIENT]` prints what each MCP client needs to start the server, ready to paste or run "
        "(`--uvx`: the line that needs no clone); it never changes a client's settings.",
        "",
        "Every tool takes `project`, the game's folder: by default the server's `--project DIR`, else "
        "`LAMPWORK_PROJECT`, else the server's working folder. A failure in the game (a build error, a crash, a "
        "failed expectation or check) comes back as a result with isError true: read it, fix the game, call again.",
        "",
        f"Protocol versions: {', '.join(MODERN)} (stateless: protocol version and client capabilities in each "
        f"request's _meta) and {', '.join(LEGACY)} (the initialize handshake). Notes go to stderr.",
        "",
        "Tool calls run one at a time, in the order they came. A cancelled call (notifications/cancelled) is "
        "dropped if it hasn't started, else stopped with the programs it started (the build, the runner), and isn't "
        "answered. Closing the server's input ends it the same way: calls not started are dropped, the running one "
        "is stopped, and the server exits; SIGTERM does too. Two builds never share a build folder: a second one "
        "waits (build/<kind>.lock says who holds it).",
        "",
        "## Tools",
    ]
    for tool in mcp_tools.TOOLS:
        out += ["", f"### {tool.name}: {tool.title}", "", tool.description, ""] + _arguments(tool)
    out += ["", "## Prompts", ""]
    for p in mcp_prompts.PROMPTS:
        args = ", ".join(a["name"] + ("" if a.get("required") else "?") for a in p["arguments"])
        out += [f"- `{p['name']}({args})`: {p['description']}"]
    out += [
        "",
        "## Resources",
        "",
        f"- `{mcp_resources.DOCS}<page>`: each docs page (markdown), as `lampwork docs --page` reads it.",
        f"- `{mcp_resources.HEADERS}<file>`: each public header (lampwork.h, lampwork_3d.h, ...).",
        "",
    ]
    return "\n".join(out)


def _protocol_streams() -> Tuple[BinaryIO, BinaryIO]:
    """The protocol's own stdin and stdout. Everything else in the process (a stray print, the compilers, the
    runner) gets /dev/null as its input and stderr as its output, so nothing but messages reaches the client."""
    sys.stdout.flush()
    in_fd, out_fd = os.dup(0), os.dup(1)
    null = os.open(os.devnull, os.O_RDONLY)
    os.dup2(null, 0)
    os.close(null)
    os.dup2(2, 1)
    return os.fdopen(in_fd, "rb"), os.fdopen(out_fd, "wb")


def main(project: Optional[str] = None) -> int:
    """Serves on stdin and stdout until the end of input. project: the default project (else LAMPWORK_PROJECT, else
    the working folder)."""
    given = project or os.environ.get("LAMPWORK_PROJECT") or os.getcwd()
    default = Path(given).expanduser()
    if not default.is_absolute():
        default = Path.cwd() / default
    stdin, stdout = _protocol_streams()
    log(f"lampwork {VERSION}, protocol {', '.join(SUPPORTED)} on stdio; default project {default}")
    _on_signals()
    server = Server(stdout, Place(default))
    try:
        server.serve(stdin)
    except KeyboardInterrupt:
        procs.stop(wait=True)
        return 130
    return 0


def _on_signals() -> None:
    """A client that stops the server with a signal (after closing its input, or instead) leaves nothing running: the
    programs a call started are stopped, then the server exits at once."""

    def handler(signum: int, frame: object) -> None:
        log(f"signal {signum}: stopping")
        procs.stop(wait=True)
        os._exit(128 + signum)  # (not SystemExit: the worker may be waiting on a program)

    for name in ("SIGTERM", "SIGHUP", "SIGBREAK"):
        if hasattr(signal, name):
            try:
                signal.signal(getattr(signal, name), handler)
            except (ValueError, OSError):
                pass
