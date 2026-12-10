# SPDX-License-Identifier: Apache-2.0
"""The MCP server's prompt: new_game, which walks an agent from an idea to a finished game through the tools' loop
(new, read, edit, build, run and look, a scenario per feature, check, again)."""

from __future__ import annotations

from pathlib import Path
from typing import Any, Dict, List

from . import new, project


class PromptError(Exception):
    """A prompt asked for wrongly: a name or an argument (Invalid params)."""


NEW_GAME = {
    "name": "new_game",
    "title": "Make a new Lampwork game",
    "description": "Walks through making a game from an idea with the lampwork tools: make the project, read the "
    "template and the docs, change it, build, run and look at the contact sheet, a scenario for each feature, check, "
    "and again until the checks pass.",
    "arguments": [
        {
            "name": "idea",
            "title": "Idea",
            "description": "what the game is, e.g. a marble rolling down a hill collecting three stars",
            "required": True,
        },
        {
            "name": "name",
            "title": "Title",
            "description": "the title players see, at most 32 characters (default: one you choose)",
            "required": False,
        },
    ],
}
PROMPTS = (NEW_GAME,)

LOOP = """\
Make a game for the Lampwork 3D Engine. The idea: {idea}

{naming}

Lampwork games are plain C++17 that draw a 240 x 240 RGB565 frame in software, made to run on an ESP32 board, where \
a frame has 33 ms. Work with the lampwork tools, in this loop:

1. Make the project: lampwork_new with project set to the absolute path of a new, empty folder outside the Lampwork \
checkout (e.g. {folder}, with the person's home folder written out; a relative path is taken from the folder the \
server was started in, which for a desktop app may be /){name_arg}, and template set to the one nearest the idea: \
{templates}. It copies a small game that works (the template); you change it into this one.
2. Read what it made: game/<id>.cpp (the whole game: reset, step, render, hud), AGENTS.md (the rules a game \
follows, and what to change first in this template) and scenarios/smoke.json. Look the engine's API up with lampwork_docs (query: "draw_box", "Camera", \
"Hud", "Input", ...; page: "scenarios") or the lampwork://docs/ and lampwork://headers/ resources. Don't guess a \
signature.
3. Change the game toward the idea a step at a time. After each step: lampwork_build (fix the first error first; \
its hint often says how), then lampwork_run, and look at the contact sheet it returns. Is the scene what you meant? \
Does it move? Can you read the HUD?
4. For each feature, write a scenario, scenarios/<feature>.json: the input that uses it (held input such as \
{{"from": "0s", "to": "4s", "hold": {{"y": 1}}}} for steering; one-frame input such as {{"at": "5s", "action": true}} \
for actions, taps, buttons and menu choices) and "expect" entries that say what must happen (a HUD value at a time, \
an event such as EV_PICKUP, over or not). State the HUD doesn't show goes in the game's inspect() readout \
("x=12.5 speed=4.1 mode=climb", the keys that matter first), which an expectation reads ({{"at": "3s", "inspect": \
"speed", "op": ">", "value": 2}}); a debug() op that sets a mechanic up (the player at a gate, the fuel low) lets a \
scenario test it at once ({{"at": "0s", "debug": [1, 0]}}). Play it with lampwork_run (scenario: "<feature>"). Keep \
scenarios/smoke.json a short run that uses the controls, and scenarios/idle.json the same seed with no input.
5. lampwork_check runs the checks every finished game passes: the build with -Werror, the same frames from the same \
input, no allocation while playing, a title demo that never ends, the HUD's limits, save and load, and every \
scenario's expectations. Fix what fails (each failure says how, and how to see it again), and check again.
6. Finish with lampwork_check full: true (the sanitizers, odd frame times, the stack, a 320 x 240 frame).

The game is done when lampwork_check passes with full: true and the contact sheets show the game you meant. Then \
say what you made, how it plays, and which scenarios test it.

What the board asks of every game:
- No allocation in step() or render(): fixed arrays and members, sized up front.
- reset(seed, demo) sets every member: the same seed and input give the same frames. No clock, no rand().
- render() draws every pixel each frame; use lampwork::W and H, not 240.
- Little stack: the board's game task has 24 KB, so no big local arrays.
- Held input (x, y, left, ...) lasts while held; action, taps, button and choice last one frame.
- draw_box takes 0xRRGGBB colours, Camera::poly_world takes RGB565 (hex() converts).
- Hud::meter_name points at static text; meters stay in 0..1.
- The title demo (reset(seed, true)) plays itself and never ends.
"""


def _text_argument(arguments: Dict[str, Any], name: str) -> str:
    value = arguments.get(name, "")
    if not isinstance(value, str):
        raise PromptError(f'new_game: the argument "{name}" must be a string')
    return value.strip()


def get(name: str, arguments: Dict[str, Any]) -> Dict[str, Any]:
    """prompts/get's result for a prompt (without the protocol's own fields); PromptError when asked wrongly."""
    if name != NEW_GAME["name"]:
        raise PromptError(f'no prompt "{name}" (prompts: {", ".join(p["name"] for p in PROMPTS)})')
    if not isinstance(arguments, dict):
        raise PromptError("new_game: arguments must be an object of strings")
    idea = _text_argument(arguments, "idea")
    if not idea:
        raise PromptError('new_game needs the argument "idea": what the game is')
    title = _text_argument(arguments, "name")
    if title:
        why = project.check_title(title)
        if why:
            raise PromptError(f'new_game: the argument "name": {why}')
        game_id = new.default_id(Path(title)) or "game"
        naming = f'Its title is "{title}"; its id could be {game_id}.'
        folder, name_arg = f"<home>/games/{game_id}", f' and name "{title}"'
    else:
        naming = "Choose a short title for it (at most 32 characters) and give it as lampwork_new's name."
        folder, name_arg = "<home>/games/<short_name>", ""
    templates = "; ".join(f"{k} ({v.split(':')[0]})" for k, v in sorted(new.templates().items()))
    text = LOOP.format(idea=idea, naming=naming, folder=folder, name_arg=name_arg, templates=templates)
    messages: List[Dict[str, Any]] = [{"role": "user", "content": {"type": "text", "text": text}}]
    return {"description": f"Make a Lampwork game: {idea[:80]}", "messages": messages}
