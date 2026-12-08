# The runner's and the player's own tests: a small real game (fixture_game.cpp) built with lampwork_add_game() and
# played by scripts. test_runner.py checks the reports, the PNGs, determinism, saves and the script's errors.
lampwork_add_game(fixture SOURCES fixture_game.cpp TITLE "Fixture Field")

add_test(NAME runner_plays_fixture
         COMMAND fixture_run ${CMAKE_CURRENT_SOURCE_DIR}/smoke.script --out ${CMAKE_CURRENT_BINARY_DIR}/plays --quiet)

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME runner_reports
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_runner.py $<TARGET_FILE:fixture_run>
                     ${CMAKE_CURRENT_BINARY_DIR}/work)
else()
    message(STATUS "Lampwork: no Python 3, so the runner's report tests are skipped")
endif()

# The player opens a window, plays a few frames and closes (SDL's dummy video driver: no display needed).
if(TARGET fixture_play)
    add_test(NAME player_opens_and_closes
             COMMAND fixture_play --frames 20 --shot ${CMAKE_CURRENT_BINARY_DIR}/player-shot.png)
    set_tests_properties(player_opens_and_closes PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy")
endif()
