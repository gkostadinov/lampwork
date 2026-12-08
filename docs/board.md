<!-- SPDX-License-Identifier: Apache-2.0 -->
# A game on a board

The `lampwork` command line builds and runs a game on the desktop only: `lampwork build --board` isn't in this
version. To put a game made with `lampwork new` on an ESP32 board, give it an ESP-IDF app of its own, made from
`examples/esp32/games` (the app that runs the desktop examples on a board, with the ESP32 runtime and the board's
glue). Five steps, in the game's project:

1. Copy `examples/esp32/games` into the project as `esp32/`.

2. Point its paths at the Lampwork checkout: the folder `lampwork.json`'s `lampwork_dir` names, which from `esp32/`
   is one `../` further (`../../lampwork` for `"lampwork_dir": "../lampwork"`), and from `esp32/main/` two.
   - `CMakeLists.txt`: the two `lampwork_board` paths, `${CMAKE_CURRENT_LIST_DIR}/<checkout>/boards/...`.
   - `sdkconfig.defaults.esp32s31`: the partition table, `"<checkout>/boards/lampwork_board_esp_mosaico/partitions.csv"`.
   - `main/idf_component.yml`: each `override_path` (`lampwork`, `lampwork_esp32` and the two boards' glue), as
     `"<checkout from main>/components/lampwork"` and so on; and take out `lampwork_examples`, the examples.

3. Build the game's sources into `main`, in place of the examples. `main/CMakeLists.txt`:

   ```cmake
   idf_component_register(SRCS main.cpp "../../game/<id>.cpp"
                          PRIV_INCLUDE_DIRS "<checkout from main>/tools/runner")
   target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
   ```

   Every file in `lampwork.json`'s `sources` goes in `SRCS`. `tools/runner` holds `lampwork_game.h`, for the game's
   `LAMPWORK_GAME(...)` line.

4. Make the game in `main/main.cpp` with the function that line defines, where the example was made:

   ```cpp
   #include "lampwork_game.h"  // in place of examples.h
   ...
       // the runtime's from start() on, for good: never freed
       lampwork::Game *game = lampwork_new_game();
       game->reset(1, DEMO);
       config.nvs_namespace = "<id>";  // where its saves go: 1 to 15 characters
       ESP_LOGI(TAG, "%s on %s", lampwork_game_title(), board.name);
   ```

   The examples' choice in `idf.py menuconfig` ("Lampwork games") is then unused; its demo switch ("The example
   plays itself") and the volume still work.

5. Build it:

   ```sh
   cd esp32
   idf.py --preview set-target esp32s31   # the ESP-Mosaico (ESP-IDF 6.2 or later: a preview target there)
   idf.py build
   ```

   Its `build/`, `managed_components/`, `dependencies.lock` and `sdkconfig` are made there: leave them out of git
   (the project's `.gitignore` already has `build/`).

`examples/esp32/games/README.md` says where the app goes on the ESP-Mosaico (`main_app`) and what to check first,
and `boards/README.md` what each board's glue brings up. The `roll` template, built this way for the ESP-Mosaico,
builds with no warnings (an image of about 590 KB); no game made this way has been run on a board yet.

On the desktop, `lampwork check`'s `board_budget` estimates each frame's time on a board from what it drew, a rough
guide only; `examples/esp32/bench` measures a chip.
