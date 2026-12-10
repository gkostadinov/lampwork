<!-- SPDX-License-Identifier: Apache-2.0 -->
# The MCP server: Lampwork's tools in a coding agent

`lampwork mcp` is a [Model Context Protocol](https://modelcontextprotocol.io) server. A coding agent's app or command
line (the MCP client) starts it and gets Lampwork's command line as tools: make a game project, build it, play a
scenario headless and look at its contact sheet, run the checks a finished game passes, and read the engine's docs
and headers. This page is for whoever sets the server up, a person or an agent: what it offers, how each client
starts it, an example session, and what to do when it doesn't start.

The loop the tools serve, and what a game must keep to, are in [agents.md](agents.md). Every argument of every tool,
generated from the code, is `lampwork docs --page mcp-tools`.

- [Quick start](#quick-start)
- [What the server offers](#what-the-server-offers)
- [The command that starts it](#the-command-that-starts-it)
- [Setup for each client](#setup-for-each-client)
- [Which project the tools work on](#which-project-the-tools-work-on)
- [Working on Lampwork itself](#working-on-lampwork-itself)
- [An example session](#an-example-session)
- [Troubleshooting](#troubleshooting)

## Quick start

With a clone of this repository, let the command line print your client's setup with this checkout's path filled in:

```sh
bin/lampwork mcp --setup              # every client's setup
bin/lampwork mcp --setup antigravity  # one client: see below
bin/lampwork mcp --setup --uvx        # the setup that needs no clone
```

It prints commands to run and blocks to paste, and changes nothing itself. The clients are `claude-code`,
`claude-desktop`, `cursor` (or `grok`), `vscode` (or `copilot`), `codex`, `antigravity` (or `agy`), `gemini`,
`windsurf` (or `devin`), `zed` and `generic`. With no clone, the server is one line for
[uv](https://docs.astral.sh/uv/)'s `uvx`, which fetches Lampwork from GitHub into uv's cache and runs it:

```sh
uvx --from git+https://github.com/gkostadinov/lampwork@v0.1.0 lampwork mcp
```

<p>
<a href="https://cursor.com/install-mcp?name=lampwork&config=eyJjb21tYW5kIjoidXZ4IiwiYXJncyI6WyItLWZyb20iLCJnaXQraHR0cHM6Ly9naXRodWIuY29tL2drb3N0YWRpbm92L2xhbXB3b3JrQHYwLjEuMCIsImxhbXB3b3JrIiwibWNwIl19"><img src="https://img.shields.io/badge/Cursor-Add_the_lampwork_server-000000" alt="Add the lampwork MCP server to Cursor"></a>
<a href="https://vscode.dev/redirect?url=vscode%3Amcp%2Finstall%3F%257B%2522name%2522%253A%2522lampwork%2522%252C%2522type%2522%253A%2522stdio%2522%252C%2522command%2522%253A%2522uvx%2522%252C%2522args%2522%253A%255B%2522--from%2522%252C%2522git%252Bhttps%253A%252F%252Fgithub.com%252Fgkostadinov%252Flampwork%2540v0.1.0%2522%252C%2522lampwork%2522%252C%2522mcp%2522%255D%257D"><img src="https://img.shields.io/badge/VS_Code-Install_the_lampwork_server-0098FF" alt="Install the lampwork MCP server in VS Code"></a>
</p>

The two buttons open Cursor or VS Code with that uvx line filled in, for you to confirm. Building a game still needs
CMake and a C++17 compiler on the machine (and SDL2 for a window, ESP-IDF for a board): see
[getting-started.md](getting-started.md#what-you-need).

## What the server offers

### Tools

| Tool | What it does | What it answers with |
|---|---|---|
| `lampwork_new` | makes a game project from a template in a new folder (`project`, `name`, `id`, `template`) | the files it made, and what to do next |
| `lampwork_build` | builds the game for the desktop (`sanitize`, `clean`), or as an ESP-IDF app for a board (`board`, `target`, `installer`) | ok or the first compiler error as `file:line: message` with a hint; for a board, the image's size and share of its partition |
| `lampwork_run` | plays a scenario headless (`scenario`, `input`, `seconds`, `seed`, `capture`, ...) | the score, the HUD, the game's readout, the events, each expectation held or not, a board estimate, and the contact sheet as an image |
| `lampwork_check` | runs the checks a finished game passes (`full`, `only`) | each check passed or failed and why, and a contact sheet |
| `lampwork_docs` | reads a page or a header, or searches the headers' declarations and comments (`page`, `query`, `limit`) | the page, or the matching declarations with their comments; read-only |

Every tool takes `project`, the game's folder ([below](#which-project-the-tools-work-on)). Each answers with the
command's `--json` result as `structuredContent` (each tool has an `outputSchema`), a short text that leads with what
matters (the first compiler error, the failed expectations), and the same JSON as text for clients that don't read
`structuredContent`. A failure in the game (a build error, a crash, a failed expectation or check) is a result with
`isError: true`, so the agent reads it and fixes the game. So is a wrong argument (a wrong type, an unknown name, a
value not in its list), with what the tool takes. Only an unknown tool or a malformed JSON-RPC message is a protocol
error.

### The contact sheet

`lampwork_run` and `lampwork_check` send the run's contact sheet as a PNG image with their result (`image: false`
leaves it out): the captures side by side, each with its time and the game's own readout under it, with the HUD as a
board shows it. A client that passes images to its model lets the agent see the game it is making; it is how an
agent finds a scene that is all sky, a HUD it can't read, or a marble that never moved while every expectation held.

<img src="media/contact-sheet.png" width="736" alt="A contact sheet: six captures from 0 to 8.3 seconds of a blue marble rolling on a green chequered island, each labelled with its time and frame, with the game's readout such as x=0.0 y=1.1 z=0.0 speed=0.2 under each">

<sub>The contact sheet `lampwork_run` returns for the `roll` template's smoke scenario.</sub>

### The `new_game` prompt

`new_game` takes an `idea` and an optional `name`, and gives the agent the whole loop for that idea: pick the
nearest template, make the project, read the game, change it a step at a time, a scenario with expectations for each
feature, and `lampwork_check` with `full: true` before calling it done. Clients show prompts as slash commands or in a
prompt menu (in Claude Code, `/mcp__lampwork__new_game`).

### Resources

The docs pages (`lampwork://docs/<page>`: this page, [agents.md](agents.md), [game-contract.md](game-contract.md),
the scenario format, the checks, ...) and every public header of the engine (`lampwork://headers/lampwork_3d.h`, ...),
for clients that let a person or an agent attach them. `lampwork_docs` reads the same pages.

The server answers MCP `2026-07-28` (stateless) and the older `2025-11-25`, `2025-06-18` and `2025-03-26`
(with `initialize`), on stdio only. The protocol's details are in
[tools/lampwork/README.md](../tools/lampwork/README.md#protocol).

## The command that starts it

A client starts the server as a program on stdio. There are three ways to have that program:

| You have | The command | Notes |
|---|---|---|
| a clone | `/path/to/lampwork/bin/lampwork mcp` | POSIX shells. On Windows: `py -3 C:/path/to/lampwork/tools/lampwork mcp`. Nothing to install but Python 3.9 or later |
| an install | `lampwork mcp` | `uv tool install git+https://github.com/gkostadinov/lampwork@v0.1.0`, or `pipx install` (or `pip install`) the same URL. Give a client the absolute path `which lampwork` prints |
| neither | `uvx --from git+https://github.com/gkostadinov/lampwork@v0.1.0 lampwork mcp` | needs uv and git. The first start fetches and builds it (seconds to a minute). Pinned to the v0.1.0 release, so it stays on that version |

The installed package carries the engine's sources, the templates and the docs, so an install or uvx works with no
clone. A project made by an installed lampwork builds against the sources of whichever lampwork runs it, so it still
builds after an upgrade, or after uv empties its cache. The uvx line as written stays on the v0.1.0 release, the
newest, so a game builds against the same engine every day. To follow `main` instead, drop `@v0.1.0` from the
URL: at each start uvx then asks GitHub for the newest commit and builds again when it has changed. Each newer
release moves the tag in these lines.

## Setup for each client

The blocks below use the uvx line, since it names no folder of yours. With a clone, put
`/path/to/lampwork/bin/lampwork` as the command and `["mcp"]` as the arguments instead, or let
`bin/lampwork mcp --setup <client>` print the block with your path in it. After a change, restart the client (or
reload its MCP servers) and look for `lampwork` with five tools in its server list.

### Claude Code

```sh
claude mcp add --scope user lampwork -- uvx --from git+https://github.com/gkostadinov/lampwork@v0.1.0 lampwork mcp
```

`--scope user` adds it to every project; leave it out for the folder you run it in only. `/mcp` in a session lists
the servers and their state. Claude Code also reads a project's `.mcp.json`, which `lampwork new` writes into a
project made from a checkout or by an installed `lampwork` command ([below](#which-project-the-tools-work-on)).

### Claude Desktop

Settings, Developer, Edit Config opens `claude_desktop_config.json` (macOS:
`~/Library/Application Support/Claude/claude_desktop_config.json`; Windows:
`%APPDATA%\Claude\claude_desktop_config.json`). Merge this into its `mcpServers`, then quit the app completely and
open it again:

```json
{
  "mcpServers": {
    "lampwork": {
      "command": "/absolute/path/to/uvx",
      "args": ["--from", "git+https://github.com/gkostadinov/lampwork@v0.1.0", "lampwork", "mcp"],
      "env": {"PATH": "the PATH your shell has: echo $PATH"}
    }
  }
}
```

An app started from the dock or the Start menu may not have your shell's `PATH`, so give the command as an absolute
path (`which uvx`) and pass `PATH` on: the server then finds CMake, the compiler and Python as your shell does. Such
an app may start the server in `/` or a folder of its own, where a relative `project` leads nowhere useful: give the
tools absolute paths, or set `LAMPWORK_PROJECT` under the block's `"env"`.
`lampwork mcp --setup claude-desktop` prints this block with both filled in.

### Cursor

`~/.cursor/mcp.json` for every project, or a project's `.cursor/mcp.json` (Cursor's releases as Grok Build keep those
names), or the [Cursor button above](#quick-start):

```json
{
  "mcpServers": {
    "lampwork": {
      "command": "uvx",
      "args": ["--from", "git+https://github.com/gkostadinov/lampwork@v0.1.0", "lampwork", "mcp"]
    }
  }
}
```

### VS Code and the Copilot CLI

GitHub Copilot's command line adds it to `~/.copilot/mcp-config.json`, which Copilot in VS Code reads too:

```sh
copilot mcp add lampwork -- uvx --from git+https://github.com/gkostadinov/lampwork@v0.1.0 lampwork mcp
```

or put this in `~/.copilot/mcp-config.json` (in `$COPILOT_HOME` when that is set), or for one workspace in a
`.mcp.json` at its root:

```json
{
  "mcpServers": {
    "lampwork": {
      "type": "local",
      "command": "uvx",
      "args": ["--from", "git+https://github.com/gkostadinov/lampwork@v0.1.0", "lampwork", "mcp"],
      "tools": ["*"]
    }
  }
}
```

Both read a project's `.mcp.json`, so a project that `lampwork new` made from a checkout starts the server with no
setup ([below](#which-project-the-tools-work-on)). The [VS Code button above](#quick-start) opens VS Code with the
server filled in, for you to review. VS Code's older format, a `servers` block in a workspace's `.vscode/mcp.json` or
`code --add-mcp`, still loads but is deprecated for new setups.

### Codex CLI

```sh
codex mcp add lampwork -- uvx --from git+https://github.com/gkostadinov/lampwork@v0.1.0 lampwork mcp
```

or in `~/.codex/config.toml` (the ChatGPT desktop app and the Codex IDE extension read the same file):

```toml
[mcp_servers.lampwork]
command = "uvx"
args = ["--from", "git+https://github.com/gkostadinov/lampwork@v0.1.0", "lampwork", "mcp"]
startup_timeout_sec = 120
```

Codex waits 10 s for a server to start by default, and uvx's first start can take longer: keep
`startup_timeout_sec`, or run the uvx line once by hand first.

### Antigravity CLI

```sh
agy mcp add lampwork -- uvx --from git+https://github.com/gkostadinov/lampwork@v0.1.0 lampwork mcp
```

That writes `~/.gemini/config/mcp_config.json`; for one workspace, put this in its `.agents/mcp_config.json`:

```json
{
  "mcpServers": {
    "lampwork": {
      "command": "uvx",
      "args": ["--from", "git+https://github.com/gkostadinov/lampwork@v0.1.0", "lampwork", "mcp"]
    }
  }
}
```

Antigravity waits up to five minutes for a server to start, which covers uvx's first start.

### Gemini CLI

Antigravity CLI replaced Gemini CLI in June 2026. Where Gemini CLI is still in use:

```sh
gemini mcp add --scope user lampwork uvx -- --from git+https://github.com/gkostadinov/lampwork@v0.1.0 lampwork mcp
```

or the block above in `~/.gemini/settings.json` (a project's `.gemini/settings.json` for one project). The `--` keeps
uvx's `--from` from being read as an option of `gemini`. `/mcp` in a session lists the servers.

### Windsurf

Windsurf is now Devin Desktop. Its command line:

```sh
devin mcp add -s user lampwork -- uvx --from git+https://github.com/gkostadinov/lampwork@v0.1.0 lampwork mcp
```

or in `~/.config/devin/mcp_config.json` (a project's `.devin/mcp_config.json` for one project):

```json
{
  "mcpServers": {
    "lampwork": {
      "command": "uvx",
      "args": ["--from", "git+https://github.com/gkostadinov/lampwork@v0.1.0", "lampwork", "mcp"],
      "env": {}
    }
  }
}
```

Windsurf releases before the rename read `~/.codeium/windsurf/mcp_config.json`, in the same format.

### Zed

In `~/.config/zed/settings.json` (zed: open settings file), or Settings, AI, MCP Servers, Add Server, Add Local
Server; the key is `context_servers`:

```json
{
  "context_servers": {
    "lampwork": {
      "command": "uvx",
      "args": ["--from", "git+https://github.com/gkostadinov/lampwork@v0.1.0", "lampwork", "mcp"],
      "env": {}
    }
  }
}
```

### Any other client

A local server on stdio, in the form most clients take:

```json
{
  "mcpServers": {
    "lampwork": {
      "command": "uvx",
      "args": ["--from", "git+https://github.com/gkostadinov/lampwork@v0.1.0", "lampwork", "mcp"]
    }
  }
}
```

## Which project the tools work on

Every tool takes `project`, the game's folder. Without it, a tool uses the server's `--project DIR`, else the
`LAMPWORK_PROJECT` environment variable (set it under `"env"` in the client's block), else the folder the client
started the server in. An agent making several games passes `project` each time; `lampwork_new` says which folder to
pass.

`lampwork new` writes `.mcp.json` into each project it makes from a checkout, with `python3` and the checkout's
`tools/lampwork` as the command, and into each one an installed lampwork makes, with the `lampwork` command on `PATH`.
A client that reads a project's `.mcp.json` then starts the server in that project's folder: Claude Code does, and
asks before it starts a server it hasn't seen, and GitHub Copilot does once you trust the folder. The file holds an
absolute path, so the project's `.gitignore` keeps it out of git. A project made through uvx gets none, since uv may
empty the cache that command runs from: set up the client as above instead.

## Working on Lampwork itself

This repository has `.cursor/mcp.json` and `.vscode/mcp.json`, which start the checkout's own `bin/lampwork mcp`
through the editor's `${workspaceFolder}`, so an agent working on Lampwork in Cursor or VS Code has the tools with no
setup (`.vscode/mcp.json` is VS Code's older format, which it still loads). They work on POSIX systems; on Windows,
use `bin\lampwork.cmd mcp --setup` instead. There is no `.mcp.json`
at the root: Claude Code has no documented variable for the folder it has open, and a relative command depends on the
folder it starts servers in. `bin/lampwork mcp --setup claude-code` prints the line to add.

## An example session

Asked to "make a lighthouse game", an agent with the server works like this. The replies are the server's own text,
cut short, from a run of these calls; the agent's edits between them are its own.

1. **The prompt** (optional): the person picks `new_game` with the idea "a lighthouse keeper lighting the lamp before
   ships reach the rocks" and the name "Lighthouse". The agent gets the loop, and the four templates to choose from.
2. **Make the project**, from the template nearest the idea (a boat on a lake at dusk, gathering lanterns):

   ```json
   {"name": "lampwork_new", "arguments": {"project": "/home/you/games/lighthouse", "name": "Lighthouse", "template": "minimal"}}
   ```

   ```text
   Made "Lighthouse" (lighthouse, class LighthouseGame) in /home/you/games/lighthouse from the minimal template.
   Files: .gitignore, .mcp.json, AGENTS.md, CMakeLists.txt, README.md, game/lighthouse.cpp, lampwork.json, scenarios/idle.json, scenarios/smoke.json.
   Next: read game/lighthouse.cpp and AGENTS.md there, then call lampwork_build, lampwork_run and lampwork_check with project "/home/you/games/lighthouse".
   ```

3. **Read** `game/lighthouse.cpp` and the project's `AGENTS.md` with its own file tools, and **look the engine up**
   rather than guess, here for the lamp's light:

   ```json
   {"name": "lampwork_docs", "arguments": {"query": "glow", "limit": 3}}
   ```

   ```text
   components/lampwork/lampwork_common.h: what it holds:
       Helpers the engine and its games share: RGB565 colour maths, a small random
       number generator, value noise and a flat polygon and line rasterizer.
   components/lampwork/lampwork_common.h:247: function lampwork::glow
       // A glowing dot: colour added with a soft falloff over radius r, solid core.
       void glow(uint16_t *fb, float cx, float cy, float r, uint16_t color, float core = 0.35f, bool transposed = false);
   components/lampwork/lampwork_light.h: what it holds:
       Light for 3D scenes: a colour in floats, a light model (sky light from
       ...
   components/lampwork/lampwork_light.h:86: struct lampwork::Light::Glow
           // Point lights at night (a camp's lanterns, a lit cabin, a vehicle's tail lamps): each lights what is within its
           // reach as the lamp does, falling off with distance; none by day.
   ...
   (33 matches; --limit shows more)
   ```

4. **Change the game a step at a time** (the tower on the headland, the beam, the ships), and after each step build:

   ```json
   {"name": "lampwork_build", "arguments": {"project": "/home/you/games/lighthouse"}}
   ```

   ```text
   Built (desktop) in 2.7 s, no warnings.
   Runner: build/desktop/lighthouse_run. Next: lampwork_run, and look at its contact sheet.
   ```

5. **Play it and look**: the smoke scenario, with the contact sheet as an image the agent looks at:

   ```json
   {"name": "lampwork_run", "arguments": {"project": "/home/you/games/lighthouse", "scenario": "smoke"}}
   ```

   ```text
   smoke: 360 frames (12 s), score 1, not over.
   Events: EV_PICKUP x1, EV_POWER x1, EV_SAVE x1.
   Board estimate (a rough guide, about 9 ms off on scenes it wasn't fitted to; not a measurement): p95 3.3 ms of the 33 ms budget, most from sky.
   Expectations: all 5 held.
   Contact sheet (shown below): runs/smoke/sheet.png, captures at 0s, 2s, 4s, 6s, 8s, 10s. Report: runs/smoke/report.json.
   [the contact sheet, a PNG image]
   ```

6. **A scenario for each feature**: the agent writes `scenarios/lamp_lit.json` (steer to the tower, light the lamp,
   expect the event by a time) and runs it with `"scenario": "lamp_lit"`, until its expectations hold and its sheet
   shows the lit lamp.
7. **Check**, and with `full: true` before calling the game done:

   ```json
   {"name": "lampwork_check", "arguments": {"project": "/home/you/games/lighthouse", "full": true}}
   ```

   ```text
   Check passed: all 16 checks (full) in 8.9 s: build_strict, deterministic, not_blank, input_matters, moves, demo_never_ends, reset_after_demo, no_play_alloc, hud_limits, save_roundtrip, expectations, board_budget, sanitize, dt_robust, stack_24k, frame_320x240.
   Contact sheet shown below: runs/check/smoke/sheet.png.
   [the contact sheet, a PNG image]
   ```

   The replies here are from the template as `lampwork_new` made it, before any change: it already passes, and the
   agent keeps it passing as the game becomes a lighthouse.
8. When the person wants it on a board: `lampwork_build` with `board: true` makes the ESP-IDF app and builds it if
   ESP-IDF is set up where the server runs. Nothing flashes a board: that stays the person's step
   ([board.md](board.md)).

## Troubleshooting

**The client says the server failed to start, or shows no tools.** Run the client's command in a terminal: it should
print a line like `lampwork mcp: lampwork 0.1.0, protocol 2026-07-28, ... on stdio; default project <folder>` and
wait (Ctrl-D ends it). The server writes its notes to stderr and only protocol messages to stdout, so a client's MCP
log or output panel has what it said: Claude Desktop's logs are `~/Library/Logs/Claude/mcp*.log` on macOS; in VS
Code, MCP: List Servers, then the server, then Show Output.

**`python3: command not found`, or a Python older than 3.9.** The server is Python 3.9 or later, with nothing beyond
the standard library. `bin/lampwork` runs `python3`; set `PYTHON` to another interpreter, as
`"env": {"PYTHON": "/usr/bin/python3.12"}` in the client's block. On Windows, use
`py -3 C:/path/to/lampwork/tools/lampwork mcp`, or `bin\lampwork.cmd`. uvx brings its own Python when it has to. A
project's `.mcp.json` starts `python3` itself, not `bin/lampwork`, so `PYTHON` doesn't reach it: put the interpreter
you want as its `"command"`.

**`uvx: command not found`, or the first start times out.** uvx comes with uv, and fetching from GitHub needs git.
The first start fetches and builds the package, which can outlast a client's start-up wait (Codex's is 10 s): run
`uvx --from git+https://github.com/gkostadinov/lampwork@v0.1.0 lampwork --version` once in a terminal, then start
the client. Each later start asks GitHub which commit the tag names, so it needs the network too, and builds nothing
new while the tag stays where it is.

**`cmake isn't installed (or not on PATH): install CMake 3.19 or later`.** `lampwork_build` needs CMake, a C++17
compiler and, for speed, Ninja ([getting-started.md](getting-started.md#what-you-need) has the package names). If a
terminal finds `cmake` but the client doesn't, the client was started without your shell's `PATH` (an app started
from the dock does that): pass `PATH` in the block's `"env"`, as `lampwork mcp --setup claude-desktop` does.

**`no player was built: it needs SDL2`.** Only `lampwork play`, the window, needs SDL2; the tools never open one.
Install it (`brew install sdl2`, `apt install libsdl2-dev`, `dnf install SDL2-devel`), then build with `clean: true`.

**`linker notes about this machine's set-up, not the game`.** A build reports linker notes about `-L` folders in
`LDFLAGS` that don't exist (left by a package manager's set-up) apart from the game's warnings, and builds anyway.
To be rid of them, start the client (or the server) with `LDFLAGS` and `CPPFLAGS` unset, or drop the stale folders
from them.

**A board build says ESP-IDF isn't set up.** `lampwork_build` with `board: true` builds only when `idf.py` is on the
server's `PATH`: start the client from a shell where ESP-IDF's `export.sh` has run, or build the app from such a
shell with `lampwork build --board`. Without ESP-IDF it still makes the app and says how to build it. A lampwork
started by uvx (or installed in an environment of its own) starts `idf.py` with its own environment's folder taken off
`PATH`, since uvx puts that folder first there, so ESP-IDF's Python runs `idf.py` and not uvx's.

**A project made through uvx has no `.mcp.json`.** That is on purpose ([above](#which-project-the-tools-work-on)): set
the client up once, as on this page, and pass `project` to the tools.
