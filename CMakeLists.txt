# Lampwork 3D Engine, built with plain CMake: the desktop development loop and any host that is not ESP-IDF.
#   cmake -S . -B build -G Ninja && cmake --build build
# ESP-IDF projects use components/lampwork as a component instead (see its CMakeLists.txt and Kconfig).
cmake_minimum_required(VERSION 3.16...3.31)
project(lampwork VERSION 0.1.0 LANGUAGES CXX)

option(LAMPWORK_BUILD_EXAMPLES "Build the examples" ON)
option(LAMPWORK_BUILD_TESTS "Build the tests" ON)

# The engine: target lampwork, alias lampwork::lampwork. LAMPWORK_FRAME_W and LAMPWORK_FRAME_H set the frame's size.
add_subdirectory(components/lampwork)

# The desktop tools for games: lampwork_add_game() (cmake/LampworkGame.cmake), the headless runner and the SDL2 player
# (tools/runner). lampwork_add_game() works in any build; LAMPWORK_BUILD_TOOLS builds the tools and their tests too.
string(COMPARE EQUAL "${CMAKE_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}" LAMPWORK_TOP_LEVEL)
option(LAMPWORK_BUILD_TOOLS "Build the runner and the player, and their tests" ${LAMPWORK_TOP_LEVEL})
if(LAMPWORK_BUILD_TOOLS)
    enable_testing()
    add_subdirectory(tools/lampwork/tests)  # the lampwork command line's (Python: nothing to build)
endif()
include(cmake/LampworkGame.cmake)
add_subdirectory(tools/runner)

if(LAMPWORK_BUILD_EXAMPLES AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/examples/CMakeLists.txt)
    add_subdirectory(examples)
endif()

if(LAMPWORK_BUILD_TESTS AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt)
    enable_testing()
    add_subdirectory(tests)
endif()
