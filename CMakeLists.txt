# Lampwork 3D Engine, built with plain CMake: the desktop development loop and any host that is not ESP-IDF.
#   cmake -S . -B build -G Ninja && cmake --build build
# ESP-IDF projects use components/lampwork as a component instead (see its CMakeLists.txt and Kconfig).
cmake_minimum_required(VERSION 3.16...3.31)
project(lampwork VERSION 0.1.0 LANGUAGES CXX)

option(LAMPWORK_BUILD_EXAMPLES "Build the examples and tools/play" ON)
option(LAMPWORK_BUILD_TESTS "Build the tests" ON)

# Built on its own, the repository is optimised unless a build type is given: tools/play times its frames.
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR AND NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "The build type: Debug, Release, RelWithDebInfo or MinSizeRel" FORCE)
endif()

# Strict C++17 for everything built here (-std=c++17, not gnu++17), as the engine's own target has it.
set(CMAKE_CXX_EXTENSIONS OFF)

# Our own code (the examples, tools and checks; not the engine, which sets its own flags) builds with warnings as
# errors. A project that copies an example leaves this unset, and gets its own compiler's defaults.
if(MSVC)
    set(LAMPWORK_WARNINGS /W4 /WX)
else()
    set(LAMPWORK_WARNINGS -Wall -Wextra -Wpedantic -Werror)
endif()

# The engine: target lampwork, alias lampwork::lampwork. LAMPWORK_FRAME_W and LAMPWORK_FRAME_H set the frame's size.
add_subdirectory(components/lampwork)

if(LAMPWORK_BUILD_EXAMPLES)
    add_subdirectory(examples)
    add_subdirectory(tools/play)
endif()

if(LAMPWORK_BUILD_TESTS AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt)
    enable_testing()
    add_subdirectory(tests)
endif()
