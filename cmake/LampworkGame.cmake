# lampwork_add_game(<id> SOURCES <file>... [TITLE <title>] [LIBRARIES <library>...])
#
# Builds a game made with Lampwork for the desktop tools:
#   <id>_run   the headless runner (tools/runner): plays a script, writes report.json, PNGs and frame hashes
#   <id>_play  an SDL2 window to play it in, made when SDL2 is found
# One of the game's sources names it with LAMPWORK_GAME(Class, "<id>", "Title") (tools/runner/lampwork_game.h), with
# the same id. TITLE, when given, is shown in place of the source's title. LIBRARIES are linked to both executables.
# The game's sources are compiled once for both, with the compiler's warnings on (-Wall -Wextra), and as errors when
# LAMPWORK_WERROR is on (Lampwork's own sources in them are warned about as errors only in Lampwork's own build).
#
# In Lampwork's own build this file is included by the top-level CMakeLists.txt. A game project elsewhere adds
# Lampwork and then its game:
#   add_subdirectory(path/to/lampwork lampwork)
#   lampwork_add_game(marble SOURCES marble.cpp TITLE "Marble Hill")
include_guard(GLOBAL)

# Where Lampwork is, for the runner's and player's mains (a cache entry: functions run in their caller's scope).
get_filename_component(_lampwork_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(LAMPWORK_ROOT_DIR "${_lampwork_root}" CACHE INTERNAL "Lampwork's source directory")

option(LAMPWORK_WERROR "Treat compiler warnings as errors in the sources of games added with lampwork_add_game()"
       ${LAMPWORK_BUILD_TOOLS})

# The warnings a target is built with (its own sources only: the engine has its own flags). A game's sources: errors
# when LAMPWORK_WERROR is on. TOOLS, Lampwork's own (the runner, the player, a game's mains): errors only in Lampwork's
# own build (LAMPWORK_BUILD_TOOLS), so another compiler's new warning in them never stops a game's build.
function(lampwork_warnings target)
    cmake_parse_arguments(PARSE_ARGV 1 WARN "TOOLS" "" "")
    if(WARN_TOOLS)
        set(werror ${LAMPWORK_BUILD_TOOLS})
    else()
        set(werror ${LAMPWORK_WERROR})
    endif()
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4)
        if(werror)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
        if(werror)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

function(lampwork_add_game id)
    cmake_parse_arguments(PARSE_ARGV 1 GAME "" "TITLE" "SOURCES;LIBRARIES")
    if(NOT id MATCHES "^[a-z][a-z0-9_]*$")
        message(FATAL_ERROR "lampwork_add_game: \"${id}\" isn't an id: lower-case letters, digits and '_', "
                            "starting with a letter (as in LAMPWORK_GAME)")
    endif()
    if(NOT GAME_SOURCES)
        message(FATAL_ERROR "lampwork_add_game(${id}): no SOURCES")
    endif()
    if(GAME_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "lampwork_add_game(${id}): unexpected arguments: ${GAME_UNPARSED_ARGUMENTS}")
    endif()
    if(NOT TARGET lampwork_runner)
        message(FATAL_ERROR "lampwork_add_game(${id}): the runner isn't built: add Lampwork's top-level directory "
                            "first (add_subdirectory(path/to/lampwork lampwork))")
    endif()

    # The target's id and title as C strings, in a source of their own (rewritten only when they change).
    string(REPLACE "\\" "\\\\" title "${GAME_TITLE}")
    string(REPLACE "\"" "\\\"" title "${title}")
    set(target_cpp "${CMAKE_CURRENT_BINARY_DIR}/lampwork_${id}_target.cpp")
    string(CONCAT content "// Made by lampwork_add_game(${id}).\n"
                          "extern const char lampwork_target_id[];\n"
                          "extern const char lampwork_target_title[];\n"
                          "const char lampwork_target_id[] = \"${id}\";\n"
                          "const char lampwork_target_title[] = \"${title}\";\n")
    set(old "")
    if(EXISTS "${target_cpp}")
        file(READ "${target_cpp}" old)
    endif()
    if(NOT old STREQUAL content)
        file(WRITE "${target_cpp}" "${content}")
    endif()

    # The game's own sources, compiled once for both executables.
    add_library(lampwork_game_${id} OBJECT ${GAME_SOURCES})
    target_link_libraries(lampwork_game_${id} PUBLIC lampwork_runner lampwork::lampwork ${GAME_LIBRARIES})
    lampwork_warnings(lampwork_game_${id})

    add_executable(${id}_run "${LAMPWORK_ROOT_DIR}/tools/runner/run_main.cpp" "${target_cpp}")
    target_link_libraries(${id}_run PRIVATE lampwork_game_${id})
    lampwork_warnings(${id}_run TOOLS)
    set(targets lampwork_game_${id} ${id}_run)

    if(TARGET lampwork_player)
        add_executable(${id}_play "${LAMPWORK_ROOT_DIR}/tools/runner/play_main.cpp" "${target_cpp}")
        target_link_libraries(${id}_play PRIVATE lampwork_game_${id} lampwork_player)
        lampwork_warnings(${id}_play TOOLS)
        list(APPEND targets ${id}_play)
    endif()
    set_target_properties(${targets} PROPERTIES CXX_EXTENSIONS OFF)
endfunction()
