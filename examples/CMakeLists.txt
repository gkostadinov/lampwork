# The examples: each a lampwork::Game in a library of its own (lampwork_hello, lampwork_model, lampwork_drive), and
# lampwork_examples, which lists them by name for the checks, the ESP32 apps and the desktop tools (examples.h).
add_subdirectory(hello)
add_subdirectory(model)
add_subdirectory(drive)

add_library(lampwork_examples STATIC examples.cpp)
target_include_directories(lampwork_examples PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(lampwork_examples PUBLIC lampwork_hello lampwork_model lampwork_drive)
target_compile_options(lampwork_examples PRIVATE ${LAMPWORK_WARNINGS})

# Each example as a game for the desktop tools (lampwork_add_game, cmake/LampworkGame.cmake): <name>_run, the headless
# runner, which plays a script, and <name>_play, a window to play it in (when SDL2 is found). example_game.cpp names
# the example to them by LAMPWORK_EXAMPLE. Each example's bench.script plays the bench's scene of it, and CTest plays
# each one.
if(LAMPWORK_BUILD_EXAMPLES)
    foreach(example hello model drive)
        add_library(lampwork_example_${example} INTERFACE)
        target_compile_definitions(lampwork_example_${example} INTERFACE LAMPWORK_EXAMPLE="${example}")
        target_link_libraries(lampwork_example_${example} INTERFACE lampwork_examples)
        lampwork_add_game(${example} SOURCES example_game.cpp TITLE "Lampwork ${example}"
                          LIBRARIES lampwork_example_${example})
        if(LAMPWORK_BUILD_TESTS)
            add_test(NAME example_${example}_bench_script
                     COMMAND ${example}_run ${CMAKE_CURRENT_SOURCE_DIR}/${example}/bench.script
                             --out ${CMAKE_CURRENT_BINARY_DIR}/runs/${example} --quiet)
        endif()
    endforeach()
endif()
