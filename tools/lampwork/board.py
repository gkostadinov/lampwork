# SPDX-License-Identifier: Apache-2.0
"""lampwork build --board: the game as an ESP-IDF app for a chip, in build/board/<target>[-installer]/, built with
ESP-IDF when it is set up in the shell (idf.py on PATH, IDF_PATH set).

The app is examples/esp32/games with the game in place of the examples (docs/board.md): the engine, the ESP32 runtime
and the board's glue from the project's Lampwork checkout through override_path, the game's sources (lampwork.json's)
in its main component with -Wall -Wextra -Werror, and a main.cpp that brings the board up, makes the game its
LAMPWORK_GAME line names, goes on from its save and starts the runtime. Its paths are relative, so it names no folder
of this machine's. It is made afresh on each run from lampwork.json and the checkout, and a file is written only when
it changes, so the next build stays short: change the game, not the app.

ESP-IDF is run to configure and build only (idf.py set-target and build), never to flash, monitor or erase. Putting
the build on a board is left to the person, with the board's own installer where it has one (the ESP-Mosaico's).
"""

from __future__ import annotations

import hashlib
import json
import os
import re
import shutil
import sys
import textwrap
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

from . import diagnostics, procs
from .project import Project
from .util import UsageError, child_path, command_line, rel

TIMEOUT = 1800  # seconds each idf.py step may take (a first build fetches and compiles all of ESP-IDF's parts)
LOG = "lampwork-build.log"
STAMP = "lampwork-configured"  # (in the app's build/: the settings its sdkconfig was made from)
IDF_STEPS = ("set-target", "build")  # all the board build ever asks of idf.py
IRIS = "lampwork_mosaico_iris"  # the ESP-Mosaico's installer's component, under boards/
SAVE_KEY = "save"
SAVE_CAPACITY = 8192  # bytes: the runtime's default Config::save_capacity
WORKSPACE = "esp-mosaico-vibe (https://github.com/esp-mosaico/esp-mosaico-vibe)"
NEVER_FLASH = (
    "Never run idf.py flash on the ESP-Mosaico (the command ESP-IDF's build prints): it writes over the board's own "
    "bootloader and partition table, and the bootloader is what takes the board back to Vibe Mode when the AI button "
    "is held."
)


@dataclass(frozen=True)
class Target:
    """A chip the board build knows, and the board it is built for."""

    chip: str  # the ESP-IDF target
    board: str  # the board's name; "" for none: headless, on a null board
    glue: str  # the board's glue component, a folder in the checkout's boards/ ("" for none)
    space: str  # the glue's namespace in lampwork::esp32
    corner: str  # Config::hud_style.corner's value and its comment, in C++ ("" leaves the runtime's default)
    preview: bool  # a preview target in ESP-IDF 6.2 (idf.py --preview)
    idf: str  # the ESP-IDF versions its parts declare
    # The app's own sdkconfig.defaults: (why, the settings) each ("{checkout}": the checkout, from the app's folder).
    settings: Tuple[Tuple[str, Tuple[str, ...]], ...]
    partition: str  # the app's partition, for the image's share of it ("": ESP-IDF's single-app table)
    note: str  # said with every result for this target ("" for none)


TARGETS: Dict[str, Target] = {
    "esp32s31": Target(
        chip="esp32s31",
        board="ESP-Mosaico",
        glue="lampwork_board_esp_mosaico",
        space="esp_mosaico",
        corner="lampwork::esp32::esp_mosaico::CORNER_RADIUS / 2;  // (frame pixels: the frame is doubled)",
        preview=True,
        idf=">=6.2",
        settings=(
            (
                "The ESP-Mosaico's partition table, from its glue: the app goes in main_app (0xdf0000 bytes at "
                "0x210000) and keeps its saves in the board's nvs partition. The other partitions are the board's own "
                "firmware's.",
                (
                    "CONFIG_PARTITION_TABLE_CUSTOM=y",
                    'CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="{checkout}/boards/lampwork_board_esp_mosaico/partitions.csv"',
                ),
            ),
        ),
        partition="main_app",
        note="",
    ),
    "esp32p4": Target(
        chip="esp32p4",
        board="",
        glue="",
        space="",
        corner="",
        preview=False,
        idf=">=5.4",
        settings=(
            (
                "No board here, so these are all the settings there are: what a Lampwork game wants on any chip, as "
                "the bench has them. PSRAM (the frames, the game task's stack), malloc() trying it first, the app's "
                "code run from it (XIP), and speed over size (-O2).",
                (
                    "CONFIG_SPIRAM=y",
                    "CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=0",
                    "CONFIG_SPIRAM_XIP_FROM_PSRAM=y",
                    "CONFIG_COMPILER_OPTIMIZATION_PERF=y",
                ),
            ),
            (
                "The profile line's per-core idle share and busiest tasks.",
                ("CONFIG_FREERTOS_USE_TRACE_FACILITY=y", "CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS=y"),
            ),
        ),
        partition="",
        note="Headless: no board here, so the runtime runs on a null board. Frames are drawn, with the HUD over them, "
        "but not sent, and nothing is heard or read: the game plays its title demo, and the log's profile line (every "
        "10 s) says how fast. ESP-IDF 6.2 builds Lampwork for the ESP32-P4, but it hasn't run on one yet. The build "
        "is for chip revision 3.1 and later; for an earlier P4, turn on CONFIG_ESP32P4_SELECTS_REV_LESS_V3.",
    ),
    "esp32s3": Target(
        chip="esp32s3",
        board="ESP32-S3-BOX-3",
        glue="lampwork_board_esp_box_3",
        space="esp_box_3",
        corner="0;  // (a square display)",
        preview=False,
        idf=">=5.4",
        settings=(
            (
                "The ESP32-S3-BOX-3 (16 MB of flash): one app partition of 1.5 MB, ESP-IDF's larger single-app table.",
                ("CONFIG_PARTITION_TABLE_SINGLE_APP_LARGE=y",),
            ),
        ),
        partition="",
        note="The ESP32-S3-BOX-3's glue (boards/lampwork_board_esp_box_3) has never been compiled, so this build may "
        "fail in it, and nothing has run on the board. Its calls marked unverified are the first to check.",
    ),
}
DEFAULT_TARGET = "esp32s31"
INSTALLER_TARGET = "esp32s31"  # the board with an installer of its own (the ESP-Mosaico's ESP-Iris)


def choose(target: Optional[str], installer: bool) -> Target:
    """The target asked for (default: the ESP-Mosaico); UsageError for one there is no board build for."""
    chip = (target or DEFAULT_TARGET).strip().lower()
    t = TARGETS.get(chip)
    if t is None:
        raise UsageError(
            f"--target {target}: no board build for that chip. The targets are esp32s31 (the ESP-Mosaico, the "
            "default), esp32p4 (headless, with no board) and esp32s3 (the ESP32-S3-BOX-3, whose glue has never been "
            "compiled). Other chips aren't supported here: the ESP32-S2 and the C-series have no floating-point unit "
            "(and most of them no PSRAM), and the original ESP32 is untested."
        )
    if installer and t.chip != INSTALLER_TARGET:
        raise UsageError(
            f"--installer: the ESP-Mosaico's own installer (ESP-Iris), so --target {INSTALLER_TARGET} only, not "
            f"{t.chip}"
        )
    return t


def app_dir(project: Project, t: Target, installer: bool) -> Path:
    """Where the app is made: build/board/<target>, or <target>-installer for the board's installer."""
    return project.root / "build" / "board" / (t.chip + ("-installer" if installer else ""))


def nvs_namespace(game_id: str) -> str:
    """The app's NVS namespace, where its saves go, in NVS's 15 characters: lw_ and the id; for an id over 12
    characters, lw_, its first 7, _ and 4 hex digits of its SHA-256, so two long ids that start alike keep their saves
    apart (NVS stays on the board from one install to the next)."""
    name = "lw_" + game_id
    if len(name) <= 15:
        return name
    return f"lw_{game_id[:7]}_{hashlib.sha256(game_id.encode('utf-8')).hexdigest()[:4]}"


def _rel(path: Path, start: Path) -> str:
    """path from start (forward slashes), or absolute where no relative path leads there (another drive). Both are
    resolved first, so a symlinked folder on the way (macOS's /tmp) can't send the path somewhere else."""
    try:
        return Path(os.path.relpath(str(path.resolve()), str(start.resolve()))).as_posix()
    except ValueError:
        return path.as_posix()


def _cmake_quoted(text: str) -> str:
    """text as one quoted CMake argument, taken as it is (no variables in it)."""
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"').replace("$", "\\$") + '"'


def _from_list_dir(path: str) -> str:
    """A path in the app's CMakeLists.txt, quoted: from the file's own folder unless absolute."""
    if Path(path).is_absolute():
        return _cmake_quoted(path)
    return '"${CMAKE_CURRENT_LIST_DIR}/' + _cmake_quoted(path)[1:]


def _version(checkout: Path, component: str) -> str:
    """The version range a dependency names: the component's own major.minor in the checkout (override_path takes
    the checkout's whatever it is, but the range must still hold it)."""
    try:
        text = (checkout / component / "idf_component.yml").read_text(encoding="utf-8")
    except OSError:
        return "*"
    m = re.search(r'^version:\s*"?(\d+)\.(\d+)\.', text, re.M)
    return f"{m.group(1)}.{m.group(2)}.*" if m else "*"


def _what(t: Target, installer: bool) -> str:
    """The board and the build, in words: "the ESP-Mosaico (esp32s31), for the board's own installer"."""
    where = f"the {t.board} ({t.chip})" if t.board else f"the {t.chip.upper().replace('ESP32', 'ESP32-')}, headless"
    return where + (", for the board's own installer" if installer else "")


def describe(chip: str, installer: bool) -> str:
    """A target's board and build in words, for a result's summary."""
    return _what(TARGETS[chip], installer)


# ---- the app's files ----------------------------------------------------------------------------------------------

WIDTH = 120  # the app's lines, as Lampwork's sources have them


def _wrap(text: str, prefix: str) -> List[str]:
    """A comment's text as lines of at most WIDTH, each starting with prefix ("# ", "    // ")."""
    lines = textwrap.wrap(text, WIDTH - len(prefix), break_on_hyphens=False, break_long_words=False)
    return [prefix + line for line in lines]


def _message(text: str) -> List[str]:
    """CMake's message(FATAL_ERROR ...) with text (no quotes in it), in quoted pieces of at most WIDTH a line."""
    lead = "    message(FATAL_ERROR "
    pieces = textwrap.wrap(text, WIDTH - len(lead) - 3, break_on_hyphens=False, break_long_words=False)
    quoted = [f'"{p} "' for p in pieces[:-1]] + [f'"{pieces[-1]}")']
    return [lead + quoted[0]] + [" " * (len(lead) - 8) + q for q in quoted[1:]]


def files(project: Project, t: Target, installer: bool) -> Dict[str, str]:
    """The app's files (path in the app: text)."""
    app = app_dir(project, t, installer)
    lw = project.lampwork_dir
    top, main = _rel(lw, app), _rel(lw, app / "main")
    return {
        "CMakeLists.txt": _cmakelists(project, t, installer, top),
        "sdkconfig.defaults": _settings(project, t, installer, top),
        "main/CMakeLists.txt": _main_cmakelists(project, app, main),
        "main/idf_component.yml": _manifest(lw, t, installer, main),
        "main/main.cpp": _main_cpp(project, t, installer),
        "README.md": _readme(project, t, installer),
    }


# The files whose change needs ESP-IDF's settings made afresh (set-target): the rest a build takes in by itself.
CONFIGURES = ("CMakeLists.txt", "sdkconfig.defaults", "main/idf_component.yml")


def _cmakelists(project: Project, t: Target, installer: bool, top: str) -> str:
    defaults, order = [], []
    if t.glue:
        defaults.append(_from_list_dir(f"{top}/boards/{t.glue}/sdkconfig.defaults"))
        order.append("the board's (its glue's sdkconfig.defaults)")
    if installer:
        defaults.append(_from_list_dir(f"{top}/boards/{IRIS}/sdkconfig.defaults"))
        order.append("the installer's (boards/lampwork_mosaico_iris)")
    defaults.append(_cmake_quoted("sdkconfig.defaults"))
    order.append("this app's own (sdkconfig.defaults)")
    preview = "--preview " if t.preview else ""
    settings = (
        "Its settings, in this order: " + ", then ".join(order)
        if len(order) > 1
        else "Its settings are this app's own (sdkconfig.defaults): there is no board's"
    )
    lines = [
        *_wrap(
            f"{project.title} ({project.id}) on {_what(t, installer)}: an ESP-IDF app made by lampwork build --board "
            f"from the game's lampwork.json, afresh on each run (README.md). {settings}.",
            "# ",
        ),
        "cmake_minimum_required(VERSION 3.22)",
        "set(COMPONENTS main)",
        "include($ENV{IDF_PATH}/tools/cmake/project.cmake)",
        "",
        f'if(NOT IDF_TARGET STREQUAL "{t.chip}")',
        *_message(
            f"This app is for {t.chip}, and the build's target is ${{IDF_TARGET}}: run idf.py {preview}set-target "
            f"{t.chip} here first. For another chip, lampwork build --board --target <chip> makes an app of its own."
        ),
        "endif()",
        "set(SDKCONFIG_DEFAULTS",
        *(f"    {d}" for d in defaults),
        ")",
        f"project({project.id})",
    ]
    return "\n".join(lines) + "\n"


def _settings(project: Project, t: Target, installer: bool, top: str) -> str:
    lines = [
        *_wrap(
            f"{project.title}'s own settings, after the board's (CMakeLists.txt lists them): made by lampwork build "
            "--board.",
            "# ",
        ),
        "",
    ]
    for comment, setting in t.settings:
        lines += [*_wrap(comment, "# "), *(s.replace("{checkout}", top) for s in setting)]
    if installer:
        lines += [
            *_wrap(
                'The app\'s name on USB, as the installer lists it ("ESP-Iris" in it is how it knows the board).', "# "
            ),
            f'CONFIG_ESP_IRIS_USB_PRODUCT="ESP-Iris Mosaico {project.id}"',
        ]
    return "\n".join(lines) + "\n"


def _main_cmakelists(project: Project, app: Path, main: str) -> str:
    sources = ["main.cpp"] + [_rel(project.root / s, app / "main") for s in project.sources]
    pad = " " * len("idf_component_register(SRCS ")
    srcs = ("\n" + pad).join(_cmake_quoted(s) for s in sources)
    return (
        "\n".join(
            [
                *_wrap(
                    "The game's sources (lampwork.json's) and main.cpp, which starts the game on the board, built as "
                    "strictly as on the desktop. tools/runner in the Lampwork checkout holds lampwork_game.h, for the "
                    "game's LAMPWORK_GAME line.",
                    "# ",
                ),
                f"idf_component_register(SRCS {srcs}",
                f"                       PRIV_INCLUDE_DIRS {_cmake_quoted(main + '/tools/runner')})",
                "target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)",
            ]
        )
        + "\n"
    )


def _manifest(lw: Path, t: Target, installer: bool, main: str) -> str:
    parts = [
        ("gkostadinov/lampwork", "components/lampwork"),
        ("gkostadinov/lampwork_esp32", "components/lampwork_esp32"),
    ]
    what = ["the engine", "the ESP32 runtime"]
    if t.glue:
        parts.append((f"gkostadinov/{t.glue}", f"boards/{t.glue}"))
        what.append("the board's glue")
    if installer:
        parts.append((f"gkostadinov/{IRIS}", f"boards/{IRIS}"))
        what.append("the installer's component")
    text = (
        ", ".join(what[:-1])[:1].upper()
        + ", ".join(what[:-1])[1:]
        + f" and {what[-1]} from the Lampwork checkout the game builds against, through override_path, as Lampwork's "
        "examples take them. Made by lampwork build --board."
    )
    if t.chip == "esp32s31":
        text += " The ESP-Mosaico's glue brings the board's BSP from its public repository, at the commit it pins"
        text += ", and the installer's brings ESP-Iris from the board's utilities repository." if installer else "."
    lines = [*_wrap(text, "# "), "dependencies:", f'  idf: "{t.idf}"']
    for name, folder in parts:
        lines += [
            f"  {name}:",
            f'    version: "{_version(lw, folder)}"',
            f"    override_path: {json.dumps(main + '/' + folder, ensure_ascii=False)}",
        ]
    return "\n".join(lines) + "\n"


def _main_cpp(project: Project, t: Target, installer: bool) -> str:
    about = (
        f"{project.title} ({project.id}) on {_what(t, installer)}, made by lampwork build --board from the game's "
        "lampwork.json, afresh on each run: change the game, not this file. "
    )
    if t.board:
        about += (
            "It brings the board up, makes the game its LAMPWORK_GAME line names, goes on from its save and starts the "
            "ESP32 runtime, as examples/esp32/games does. The runtime steers the game by the board's tilt or a "
            "finger's drag, draws its HUD and plays its sounds."
        )
    else:
        about += (
            "It makes the game its LAMPWORK_GAME line names and starts the ESP32 runtime on a null board, as the bench "
            "does headless: frames are drawn, with the HUD over them, but not sent, and nothing is heard or read. The "
            "game plays its title demo; the log's profile line says how fast."
        )
    out = _wrap(about, "// ")
    out += ["#include <stdint.h>", "#include <stdlib.h>", "", '#include "esp_err.h"', '#include "esp_log.h"']
    if t.glue:
        out.append(f'#include "{t.glue}.h"')
    out += ['#include "lampwork_esp32.h"', '#include "lampwork_game.h"']
    if installer:
        out.append(f'#include "{IRIS}.h"')
    out += [
        "",
        "namespace {",
        f'const char *TAG = "{project.id}";',
        f"constexpr bool DEMO = {'false' if t.board else 'true'};  // true: the game plays its title demo, no one "
        "steering it",
        "constexpr uint32_t SEED = 1;  // reset()'s seed, as the desktop's player has it",
        "constexpr int VOLUME = 30;    // 0..100 (0: silent)",
        "// Where its saves go (Game::save(), on EV_SAVE): NVS, in this namespace (1 to 15 characters) under this key.",
        f'const char *NVS_NAMESPACE = "{nvs_namespace(project.id)}";',
        f'const char *SAVE_KEY = "{SAVE_KEY}";',
        f"constexpr size_t SAVE_CAPACITY = {SAVE_CAPACITY};",
        "}  // namespace",
        "",
        'extern "C" void app_main(void)',
        "{",
    ]
    if installer:
        out += _wrap(
            "The board's installer before all else: a build that fails further on stays reachable to it. (Its "
            "failure is logged; the game runs all the same.)",
            "    // ",
        )
        out += ["    namespace iris = lampwork::esp32::mosaico_iris;", "    iris::start();"]
    if t.board:
        out.append(
            "    // The board first, its speaker before anything else takes internal RAM, and the HUD off its corners."
        )
    else:
        out.append("    // The null board (a Board left as constructed): no panel, speaker or input.")
    out += ["    lampwork::esp32::Board board;", "    lampwork::esp32::Config config;"]
    if t.glue:
        out.append(f"    lampwork::esp32::{t.space}::init(&board);")
    if t.corner:
        out.append(f"    config.hud_style.corner = {t.corner}")
    out.append(
        "    lampwork::esp32::start_audio(board, VOLUME);"
        + ("" if t.board else "  // (a null board has no speaker: as on a board, first)")
    )
    if installer:
        out.append(
            "    iris::join_wifi();  // (Vibe Mode's network, after the speaker: none named, the installer comes over USB)"
        )
    out += [
        "",
        "    // The game is the runtime's from start() on, for good: never freed. A played run goes on from its save.",
        "    lampwork::Game *game = lampwork_new_game();",
        "    bool resumed = false;",
        "    if (!DEMO && lampwork::esp32::store_start(NVS_NAMESPACE) == ESP_OK) {",
        "        uint8_t *blob = static_cast<uint8_t *>(malloc(SAVE_CAPACITY));  // (in PSRAM: malloc() tries it first)",
        "        size_t len = 0;",
        "        resumed = blob && lampwork::esp32::load(SAVE_KEY, blob, SAVE_CAPACITY, &len) == ESP_OK &&",
        "                  game->resume(SEED, blob, int(len));",
        "        free(blob);",
        "    }",
        "    if (!resumed) {",
        "        game->reset(SEED, DEMO);",
        "    }",
        "    config.volume = VOLUME;",
        "    config.nvs_namespace = NVS_NAMESPACE;",
        "    config.save_key = SAVE_KEY;",
        "    config.save_capacity = SAVE_CAPACITY;",
        '    ESP_LOGI(TAG, "%s on %s: %s", lampwork_game_title(), board.name, resumed ? "goes on from its save" : '
        '"a new run");',
        "    ESP_ERROR_CHECK(lampwork::esp32::start(*game, board, config));",
    ]
    if installer:
        out.append(
            "    ESP_ERROR_CHECK_WITHOUT_ABORT(iris::confirm());  // the install accepted once the game is drawing"
        )
    out.append("}")
    return "\n".join(out) + "\n"


def _readme(project: Project, t: Target, installer: bool) -> str:
    flags = (
        "--board" + (f" --target {t.chip}" if t.chip != DEFAULT_TARGET else "") + (" --installer" if installer else "")
    )
    preview = "--preview " if t.preview else ""
    lines = [
        f"# {project.title} on {_what(t, installer)}",
        "",
        *textwrap.wrap(
            f"Made by `lampwork build {flags}` from the game's `lampwork.json` and the Lampwork checkout it names, "
            "afresh on each run: change the game, not these files. In the checkout, `docs/board.md` (`lampwork docs "
            "--page board`) says what each file is.",
            WIDTH,
            break_on_hyphens=False,
        ),
        "",
    ]
    if t.note:
        lines += [*textwrap.wrap(t.note, WIDTH, break_on_hyphens=False), ""]
    lines += [
        *textwrap.wrap(
            f"`lampwork build {flags}` builds it when {idf_needed(t)} is set up in the shell. By hand, in this folder:",
            WIDTH,
            break_on_hyphens=False,
        ),
        "",
        "```sh",
        f"idf.py {preview}set-target {t.chip}",
        f"idf.py {preview}build",
        "```",
        "",
    ]
    install = _install(t, installer, "<this folder>")
    lines += [*textwrap.wrap(install["how"], WIDTH, break_on_hyphens=False), "", "```sh", *install["commands"], "```"]
    if install["warning"]:
        lines += ["", *textwrap.wrap(install["warning"], WIDTH, break_on_hyphens=False)]
    return "\n".join(lines) + "\n"


# ---- ESP-IDF ------------------------------------------------------------------------------------------------------


def idf_needed(t: Target) -> str:
    """The ESP-IDF a target's build wants, in words."""
    return "ESP-IDF 6.2 or later" if t.idf == ">=6.2" else "ESP-IDF (Lampwork is built with 6.2)"


def find_idf() -> Tuple[Optional[str], str]:
    """idf.py to run, or None and why ESP-IDF isn't there to run."""
    exe = shutil.which("idf.py")
    home = os.environ.get("IDF_PATH")
    if exe and home:
        return exe, ""
    if exe:
        return None, "idf.py is on PATH but IDF_PATH isn't set: export ESP-IDF in this shell (. <esp-idf>/export.sh)"
    if home:
        return None, "IDF_PATH is set but idf.py isn't on PATH: export ESP-IDF in this shell (. $IDF_PATH/export.sh)"
    return None, "ESP-IDF isn't set up in this shell (no idf.py on PATH)"


def idf_words(t: Target, step: str) -> List[str]:
    """An idf.py step's words after idf.py: set-target or build, nothing else."""
    if step not in IDF_STEPS:
        raise ValueError(f"the board build runs idf.py {' and '.join(IDF_STEPS)} only, not {step}")
    return (["--preview"] if t.preview else []) + ([step, t.chip] if step == "set-target" else [step])


def idf_env() -> Dict[str, str]:
    """The environment idf.py runs in: this one, less an installed lampwork's own folder on PATH (util.child_path), so
    that idf.py, which starts with #!/usr/bin/env python, runs under ESP-IDF's Python and not uvx's."""
    env = dict(os.environ)
    env["PATH"] = child_path(env.get("PATH", ""))
    return env


def _idf_command(exe: str, t: Target, step: str) -> List[str]:
    lead = [exe]
    if os.name == "nt" and exe.lower().endswith(".py"):
        lead = ["python", exe]
    return lead + idf_words(t, step)


def _install(t: Target, installer: bool, app: str) -> Dict[str, Any]:
    """How to put the build on the board: the words, the commands and what never to run."""
    out: Dict[str, Any] = {"commands": [], "warning": ""}
    if t.chip == INSTALLER_TARGET and installer:
        out["how"] = f"Install it with the board's own installer, from the board's workspace, {WORKSPACE}:"
        out["commands"] = [
            f"python3 mosaico.py iris app-update --project {app} --skip-build --timeout 300",
            "python3 mosaico.py iris logs   # its log, over USB or Wi-Fi",
        ]
    elif t.chip == INSTALLER_TARGET:
        out["how"] = (
            "To install it with the board's own installer, build it for that: lampwork build --board --installer. This "
            "build goes on through the native flashing of the board's workspace, which writes only main_app (untried "
            f"with an app made this way), from {WORKSPACE}:"
        )
        out["commands"] = [f"python3 mosaico.py iris app-flash --project {app} --monitor"]
    else:
        board = f"an {t.board}" if t.board else f"a board with an {t.chip.upper().replace('ESP32', 'ESP32-')}"
        out["how"] = f"On {board}, ESP-IDF's own flashing, in the app's folder (lampwork build --board never flashes):"
        out["commands"] = ["idf.py -p <port> flash monitor"]
    if t.chip == INSTALLER_TARGET:
        out["warning"] = NEVER_FLASH
    return out


def _stamp(written: Dict[str, str], project: Project, t: Target, installer: bool) -> str:
    """What the app's settings were made from: its configuring files (comments left out), the board's and the
    installer's settings in the checkout, and the ESP-IDF in use."""
    h = hashlib.sha256()
    for name in CONFIGURES:
        text = "".join(line for line in written[name].splitlines(True) if not line.lstrip().startswith("#"))
        h.update(f"{name}\n{text}\n".encode("utf-8"))
    for comp in [c for c in (t.glue, IRIS if installer else "") if c]:
        try:
            h.update((project.lampwork_dir / "boards" / comp / "sdkconfig.defaults").read_bytes())
        except OSError:
            pass
    h.update(os.environ.get("IDF_PATH", "").encode("utf-8"))
    return h.hexdigest()


# ---- after the build: the image and the engine's hot code ----------------------------------------------------------

_ANSI = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")
_SMALLEST = re.compile(r"Smallest app partition is (0x[0-9a-fA-F]+) bytes")


def _partition(project: Project, t: Target, log: str) -> Optional[Tuple[str, int]]:
    """The app's partition and its size: the board's (from its glue's partitions.csv), else ESP-IDF's single app's (as
    its build says)."""
    if t.partition:
        try:
            for line in (project.lampwork_dir / "boards" / t.glue / "partitions.csv").read_text("utf-8").splitlines():
                cells = [c.strip() for c in line.split(",")]
                if cells and cells[0] == t.partition and len(cells) >= 5:
                    return t.partition, int(cells[4], 0)
        except (OSError, ValueError):
            return None
        return None
    m = _SMALLEST.search(log)
    return ("the app partition", int(m.group(1), 16)) if m else None


def _image(project: Project, build_dir: Path, t: Target, log: str) -> Optional[Dict[str, Any]]:
    name = f"{project.id}.bin"
    try:
        name = json.loads((build_dir / "project_description.json").read_text("utf-8")).get("app_bin") or name
    except (OSError, ValueError):
        pass
    path = build_dir / name
    if not path.is_file():
        return None
    out: Dict[str, Any] = {"path": rel(path, project.root), "bytes": path.stat().st_size}
    part = _partition(project, t, log)
    if part:
        out["partition"], out["partition_bytes"] = part
        out["share"] = round(out["bytes"] / part[1], 4)
    return out


def hot_objects(checkout: Path) -> List[str]:
    """The engine's objects its IRAM fragment keeps in internal RAM (components/lampwork/iram.lf.in)."""
    try:
        text = (checkout / "components" / "lampwork" / "iram.lf.in").read_text(encoding="utf-8")
    except OSError:
        return []
    return re.findall(r"^\s+(lampwork_\w+) \(noflash\)\s*$", text, re.M)


_MAP_OUT = re.compile(r"^(\.\S+)(?:\s+0x[0-9a-fA-F]+\s+0x[0-9a-fA-F]+.*)?\s*$")
_MAP_IN = re.compile(r"^ (\S+)\s+0x[0-9a-fA-F]+\s+0x([0-9a-fA-F]+)\s+(\S+)$")
_MAP_TAIL = re.compile(r"^\s+0x[0-9a-fA-F]+\s+0x([0-9a-fA-F]+)\s+(\S+)$")
_MAP_ALONE = re.compile(r"^ (\S+)$")
_ENGINE_OBJ = re.compile(r"[/\\]lib[^/\\]*lampwork\.a\((lampwork_\w+)\.cpp\.obj\)$")


def iram(map_text: str, hot: List[str]) -> Optional[Dict[str, Any]]:
    """Where the linker put the engine's hot code (a GNU ld map): ok when each hot object that is linked has its code
    in .iram0.text and none in flash; bytes, the engine's code in .iram0.text. None: no map's memory map in it."""
    lines = map_text.splitlines()
    try:
        start = next(i for i, line in enumerate(lines) if line.startswith("Linker script and memory map"))
    except StopIteration:
        return None
    code: Dict[str, Dict[str, int]] = {}  # object: {"iram": bytes, "flash": bytes}
    out_section = ""
    pending = ""
    for line in lines[start:]:
        m = _MAP_OUT.match(line)
        if m:
            out_section, pending = m.group(1), ""
            continue
        size, obj = 0, ""
        m = _MAP_IN.match(line)
        if m:
            size, obj = int(m.group(2), 16), m.group(3)
        else:
            m = _MAP_TAIL.match(line)
            if m and pending:
                size, obj = int(m.group(1), 16), m.group(2)
            elif _MAP_ALONE.match(line):
                pending = line.strip()
                continue
        pending = ""
        e = _ENGINE_OBJ.search(obj) if size else None
        if not e:
            continue
        where = "iram" if out_section == ".iram0.text" else "flash" if out_section.startswith(".flash.text") else ""
        if where:
            d = code.setdefault(e.group(1), {"iram": 0, "flash": 0})
            d[where] += size
    linked = [h for h in hot if h in code]
    in_flash = [h for h in linked if code[h]["flash"]]
    return {
        "ok": bool(linked) and not in_flash and all(code[h]["iram"] for h in linked),
        "bytes": sum(d["iram"] for d in code.values()),
        "in_flash": in_flash,
        "not_linked": [h for h in hot if h not in code],
    }


def _inside(path: Path, folder: Path) -> bool:
    try:
        path.relative_to(folder)
        return True
    except ValueError:
        return False


def _ours(d: Dict[str, Any], project: Project, app: Path) -> bool:
    """Whether a diagnostic is in the game's or Lampwork's sources, the app's main.cpp among them: the rest are ESP-IDF's
    and its components' (those the app fetched too, in its managed_components)."""
    f = d.get("file")
    if not f:
        return False  # (CMake's and the component manager's words with no file: the link's errors are kept anyway)
    p = Path(f) if Path(f).is_absolute() else project.root / f  # (relative: in the project)
    if _inside(p, app / "managed_components") or _inside(p, app / "build"):
        return False
    return _inside(p, project.root) or _inside(p, project.lampwork_dir)


# ---- the build ----------------------------------------------------------------------------------------------------


def build(
    project: Project, target: Optional[str] = None, installer: bool = False, clean: bool = False
) -> Dict[str, Any]:
    """Makes the app and builds it with ESP-IDF when it is set up; the result says where it is, how it went, and how
    to build it by hand and put it on the board."""
    t = choose(target, installer)
    app = app_dir(project, t, installer)
    lock = app.parent / f"{app.name}.lock"
    with procs.locked(lock, rel(app, project.root), TIMEOUT):
        return _build(project, t, installer, clean, app, lock)


def _write(app: Path, wanted: Dict[str, str]) -> List[str]:
    """Writes the files that differ from what is there (so an unchanged one keeps its time); the ones written."""
    written = []
    for name, text in wanted.items():
        path = app / name
        try:
            if path.read_text(encoding="utf-8") == text:
                continue
        except (OSError, UnicodeDecodeError):
            pass
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        written.append(name)
    return written


def _build(project: Project, t: Target, installer: bool, clean: bool, app: Path, lock: Path) -> Dict[str, Any]:
    started = time.monotonic()
    if clean and app.exists():
        shutil.rmtree(app)
    wanted = files(project, t, installer)
    written = _write(app, wanted)
    by_hand = [
        command_line(["cd", str(app)]),
        *(command_line(["idf.py", *idf_words(t, step)]) for step in IDF_STEPS),
    ]
    install = _install(t, installer, command_line([str(app)]))
    result: Dict[str, Any] = {
        "ok": True,
        "kind": "board",
        "target": t.chip,
        "board": t.board or None,
        "installer": installer,
        "app_dir": rel(app, project.root),
        "files": sorted(wanted),
        "written": sorted(written),
        "notes": [t.note] if t.note else [],
        "commands": by_hand,
        "install": install,
    }
    exe, why = find_idf()
    if exe is None:
        result.update({"built": False, "not_built": why, "seconds": round(time.monotonic() - started, 2)})
        return result

    build_dir = app / "build"
    stamp = _stamp(wanted, project, t, installer)
    stamp_file = build_dir / STAMP
    try:
        fresh = stamp_file.read_text(encoding="utf-8").strip() != stamp or not (app / "sdkconfig").is_file()
    except OSError:
        fresh = True
    log: List[str] = []

    def step(name: str) -> int:
        cmd = _idf_command(exe, t, name)
        log.append("$ " + command_line(["idf.py", *cmd[1:]] if cmd[0] == exe else cmd))
        code, out, _ = procs.run(
            cmd, TIMEOUT, cwd=app, env=idf_env(), merge=True, started=lambda pid: procs.note_group(lock, pid)
        )
        log.append(_ANSI.sub("", out))
        return code

    sys.stderr.write(
        f"lampwork: building {rel(app, project.root)} with ESP-IDF"
        + (" from fresh settings (a first build takes minutes)" if fresh else "")
        + "\n"
    )
    status = 0
    if fresh:
        for leftover in (build_dir, app / "sdkconfig", app / "sdkconfig.old"):
            if leftover.is_dir():
                shutil.rmtree(leftover)
            elif leftover.exists():
                leftover.unlink()
        status = step("set-target")
        if status == 0:
            stamp_file.parent.mkdir(parents=True, exist_ok=True)
            stamp_file.write_text(stamp + "\n", encoding="utf-8")
    if status == 0:
        status = step("build")
    text = "\n".join(log)
    (app / LOG).write_text(text, encoding="utf-8")

    found = diagnostics.parse(text, build_dir=build_dir, project=project.root)
    ours = [d for d in found if d["severity"] == "error" or _ours(d, project, app)]
    result.update(
        {
            "ok": status == 0,
            "built": status == 0,
            "configured": fresh,
            "seconds": round(time.monotonic() - started, 2),
            "log": rel(app / LOG, project.root),
        }
    )
    result.update(diagnostics.summarize(ours))
    result["other_warnings"] = sum(1 for d in found if d not in ours and d["severity"] == "warning")
    if status != 0:
        if not result["errors"]:
            result["tail"] = [line for line in text.splitlines() if line.strip()][-30:]
        return result
    result["image"] = _image(project, build_dir, t, text)
    result["iram"] = None
    maps = sorted(build_dir.glob("*.map"))
    hot = hot_objects(project.lampwork_dir)
    if maps and hot:
        try:
            result["iram"] = iram(maps[0].read_text(encoding="utf-8", errors="replace"), hot)
        except OSError:
            pass
    return result


# ---- for people ---------------------------------------------------------------------------------------------------


def format_result(r: Dict[str, Any]) -> str:
    """A board build's result for people."""
    t = TARGETS[r["target"]]
    what = _what(t, r["installer"])
    lines = []
    if not r.get("built") and "not_built" in r:
        lines.append(f"board app for {what}: made in {r['app_dir']}, not built: {r['not_built']}")
        lines.append(f"  to build it, with {idf_needed(t)} exported in the shell (. <esp-idf>/export.sh):")
        lines += [f"    {c}" for c in r["commands"]]
        lines.append("  (or run this again once ESP-IDF is set up)")
    else:
        head = f"board build for {what}: {'ok' if r['ok'] else 'FAILED'} in {r['seconds']:.1f} s"
        head += f", {r.get('errors', 0)} errors, {r.get('warnings', 0)} warnings in the game's and Lampwork's sources"
        lines.append(head)
        for d in r.get("diagnostics", []):
            lines.append("  " + diagnostics.format_one(d).replace("\n", "\n  "))
        if r.get("truncated"):
            lines.append(f"  ... more in {r['log']}")
        for line in r.get("tail", []):
            lines.append("  | " + line)
        lines.append(f"  app: {r['app_dir']} (made from lampwork.json: change the game, not the app)")
        image = r.get("image")
        if image:
            size = f"{image['bytes']:,} bytes"
            if image.get("partition_bytes"):
                size += f", {100 * image['share']:.1f}% of {image['partition']} ({image['partition_bytes']:#x})"
            lines.append(f"  image: {image['path']}, {size}")
        hot = r.get("iram")
        if hot:
            if hot["ok"]:
                lines.append(f"  the engine's hot code is in IRAM ({hot['bytes']:,} bytes)")
            else:
                where = f"in flash, {', '.join(hot['in_flash'])}" if hot["in_flash"] else "none of it found there"
                lines.append(f"  the engine's hot code isn't all in IRAM: {where} (LAMPWORK_HOT_IN_IRAM off?)")
            if hot.get("not_linked"):
                lines.append(f"  not linked (the game uses none of their code): {', '.join(hot['not_linked'])}")
        if r.get("other_warnings"):
            lines.append(f"  ({r['other_warnings']} warnings elsewhere: ESP-IDF's and its components')")
        lines.append(f"  full log: {r['log']}")
    for note in r.get("notes", []):
        lines.append("note: " + note)
    if r["ok"]:
        lines.append(r["install"]["how"])
        lines += [f"  {c}" for c in r["install"]["commands"]]
    if r["install"].get("warning"):
        lines.append(r["install"]["warning"])
    return "\n".join(lines)
