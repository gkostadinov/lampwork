# Template Title, a game made with the Lampwork 3D Engine. `lampwork build` builds it; by hand:
#   cmake -S . -B build/desktop -G Ninja && cmake --build build/desktop
# The game's id, title and sources are read from lampwork.json (add a new source file there). Lampwork is found
# through LAMPWORK_DIR (a CMake or environment variable), else the checkout lampwork.json names (relative to here).
# A project made by an installed lampwork names none: lampwork build passes the sources it carries as LAMPWORK_DIR.
cmake_minimum_required(VERSION 3.19)
project(template_id LANGUAGES CXX)

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/lampwork.json" project_json)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS lampwork.json)
string(JSON game_id GET "${project_json}" id)
string(JSON game_title GET "${project_json}" title)
string(JSON source_count LENGTH "${project_json}" sources)
set(game_sources "")
math(EXPR last "${source_count} - 1")
foreach(i RANGE ${last})
    string(JSON source GET "${project_json}" sources ${i})
    list(APPEND game_sources "${CMAKE_CURRENT_SOURCE_DIR}/${source}")
endforeach()

if(NOT LAMPWORK_DIR)
    if(DEFINED ENV{LAMPWORK_DIR})
        set(LAMPWORK_DIR "$ENV{LAMPWORK_DIR}")
    else()
        string(JSON LAMPWORK_DIR ERROR_VARIABLE no_checkout GET "${project_json}" lampwork_dir)
        if(no_checkout)
            message(FATAL_ERROR "lampwork.json names no Lampwork checkout: build with lampwork build, or set "
                                "LAMPWORK_DIR to a Lampwork checkout")
        endif()
        # (written relative to this folder, so the project moves with its checkout)
        get_filename_component(LAMPWORK_DIR "${LAMPWORK_DIR}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()
endif()
if(NOT EXISTS "${LAMPWORK_DIR}/cmake/LampworkGame.cmake")
    message(FATAL_ERROR "Lampwork isn't at \"${LAMPWORK_DIR}\": set LAMPWORK_DIR to a Lampwork checkout")
endif()
set(LAMPWORK_DIR "${LAMPWORK_DIR}" CACHE PATH "The Lampwork checkout this game builds against")

# The game's own sources build with -Wall -Wextra -Werror; Lampwork's examples and tests aren't built here.
set(LAMPWORK_WERROR ON CACHE BOOL "Compiler warnings are errors in the game's sources")
set(LAMPWORK_BUILD_EXAMPLES OFF CACHE BOOL "")
set(LAMPWORK_BUILD_TESTS OFF CACHE BOOL "")
add_subdirectory("${LAMPWORK_DIR}" lampwork)

# template_id_run (headless: lampwork run and check) and, with SDL2, template_id_play (a window: lampwork play).
lampwork_add_game(${game_id} SOURCES ${game_sources} TITLE "${game_title}")
