# Lampwork 3D Engine, built with plain CMake: the desktop development loop and any host that is not ESP-IDF.
#   cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build
# ESP-IDF projects use components/lampwork as a component instead (see its CMakeLists.txt and Kconfig).
cmake_minimum_required(VERSION 3.16...3.31)

# ESP-IDF reads this file only when it was given the repository's root as a component (a git dependency with no path,
# or the whole repository under a project's components/ folder). Say what to do, rather than fail on project().
if(ESP_PLATFORM)
    message(FATAL_ERROR "Lampwork: ESP-IDF took the repository's root as a component. The component is the "
            "repository's components/lampwork folder. For a git dependency, add 'path: components/lampwork' under it "
            "in idf_component.yml, or add it with: idf.py add-dependency --git <the repository's URL> "
            "--git-path components/lampwork gkostadinov/lampwork. For a copy or a submodule, put only "
            "components/lampwork in your project's components/ folder.")
endif()

project(lampwork VERSION 0.1.0 LANGUAGES CXX)

# Built on its own, the repository builds its examples, tools/play and checks too. Added to another project
# (add_subdirectory or FetchContent), it builds only the engine unless asked. (PROJECT_IS_TOP_LEVEL needs CMake 3.21.)
set(lampwork_top OFF)
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    set(lampwork_top ON)
endif()
option(LAMPWORK_BUILD_EXAMPLES "Build the examples and tools/play" ${lampwork_top})
option(LAMPWORK_BUILD_TESTS "Build the checks, and the examples they run" ${lampwork_top})
option(LAMPWORK_SANITIZE "Build everything with AddressSanitizer and UndefinedBehaviorSanitizer (GCC or Clang)" OFF)

# Built on its own, the repository is optimised unless a build type is given: tools/play times its frames.
if(lampwork_top AND NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "The build type: Debug, Release, RelWithDebInfo or MinSizeRel" FORCE)
endif()

# With LAMPWORK_SANITIZE, a stray read or write, undefined behaviour or a misaligned access stops the run with a report.
# It is slower: give it a build directory of its own (-B build-asan). The asserts stay on in every build type
# (-UNDEBUG): GCC's sanitizer does not check the sky's aligned stores, and the sky's assert catches a misaligned frame.
if(LAMPWORK_SANITIZE)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        message(FATAL_ERROR "LAMPWORK_SANITIZE needs GCC or Clang")
    endif()
    add_compile_options(-fsanitize=address,undefined,alignment -fno-sanitize-recover=all -fno-omit-frame-pointer -g -UNDEBUG)
    add_link_options(-fsanitize=address,undefined,alignment)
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

# The desktop tools for games: lampwork_add_game() (cmake/LampworkGame.cmake), the headless runner and the SDL2 player
# (tools/runner). lampwork_add_game() works in any build; LAMPWORK_BUILD_TOOLS builds the tools and their tests too.
option(LAMPWORK_BUILD_TOOLS "Build the runner and the player, and their tests" ${lampwork_top})
if(LAMPWORK_BUILD_TOOLS)
    enable_testing()
    add_subdirectory(tools/lampwork/tests)  # the lampwork command line's (Python: nothing to build)
endif()
include(cmake/LampworkGame.cmake)
add_subdirectory(tools/runner)

if(LAMPWORK_BUILD_TESTS)
    enable_testing()  # (before examples/, which adds a test for each example's script)
endif()
if(LAMPWORK_BUILD_EXAMPLES OR LAMPWORK_BUILD_TESTS)
    add_subdirectory(examples)
endif()
if(LAMPWORK_BUILD_EXAMPLES)
    add_subdirectory(tools/play)
endif()
if(LAMPWORK_BUILD_TESTS)
    add_subdirectory(tests)
endif()
