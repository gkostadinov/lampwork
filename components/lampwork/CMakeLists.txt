# Lampwork 3D Engine: a software 3D renderer drawing a W x H RGB565 frame, the modules on it (light, effects, sky,
# terrain, models, vehicles) and a sound mixer (lampwork_audio), plus what every host shares: a pixel font and the
# default HUD (lampwork_hud) and the default sound policy (lampwork_sound). Plain C++17 with no ESP-IDF or RTOS calls,
# so the same sources build as an ESP-IDF component and as a plain CMake library on a desktop.
set(lampwork_srcs
    lampwork_common.cpp
    lampwork_3d.cpp
    lampwork_light.cpp
    lampwork_ball.cpp
    lampwork_fx.cpp
    lampwork_sky.cpp
    lampwork_sky_tables.cpp
    lampwork_terrain.cpp
    lampwork_model.cpp
    lampwork_vehicle.cpp
    lampwork_vehicle_fx.cpp
    lampwork_audio.cpp
    lampwork_calls.cpp
    lampwork_font.cpp
    lampwork_hud.cpp
    lampwork_sound.cpp)

if(ESP_PLATFORM)
    # ESP-IDF. The frame's size and the IRAM placement come from Kconfig (menuconfig: "Lampwork 3D Engine").
    set(lampwork_fragments "")
    if(NOT CMAKE_BUILD_EARLY_EXPANSION)
        # The IRAM fragment names the component's archive, lib<component name>.a: liblampwork.a as a plain
        # component, libgkostadinov__lampwork.a through the component manager. ldgen ignores a fragment whose
        # archive does not exist without a word, so the fragment is written here from the real name. Its mapping's
        # name must be a C identifier, so that is made from the name too: a hyphen or a dot in it (a folder
        # named lampwork-engine, a git dependency some-user/lampwork) would stop the build. (ESP-IDF's early pass,
        # which only collects requirements, skips this.)
        string(MAKE_C_IDENTIFIER "${COMPONENT_NAME}_iram" lampwork_mapping)
        configure_file(iram.lf.in ${CMAKE_CURRENT_BINARY_DIR}/lampwork_iram.lf @ONLY)
        if(CONFIG_LAMPWORK_HOT_IN_IRAM)
            list(APPEND lampwork_fragments ${CMAKE_CURRENT_BINARY_DIR}/lampwork_iram.lf)
        endif()
    endif()

    idf_component_register(SRCS ${lampwork_srcs}
                           INCLUDE_DIRS "."
                           LDFRAGMENTS ${lampwork_fragments})

    # The engine, the game and the host must agree on the frame's size: PUBLIC passes it to every component that
    # requires this one.
    target_compile_definitions(${COMPONENT_LIB} PUBLIC
                               LAMPWORK_FRAME_W=${CONFIG_LAMPWORK_FRAME_W}
                               LAMPWORK_FRAME_H=${CONFIG_LAMPWORK_FRAME_H})
    # The draw counters (lampwork::stats), off unless asked for: then not compiled at all.
    if(CONFIG_LAMPWORK_STATS)
        target_compile_definitions(${COMPONENT_LIB} PUBLIC LAMPWORK_STATS=1)
    else()
        target_compile_definitions(${COMPONENT_LIB} PUBLIC LAMPWORK_STATS=0)
    endif()

    # Drawing is the hot loop: full optimisation and relaxed float rules, whatever the project's optimisation level.
    # Set on the source files so they come after ESP-IDF's own -O flag.
    set_source_files_properties(${lampwork_srcs} PROPERTIES COMPILE_OPTIONS "-O3;-ffast-math")
else()
    # Plain CMake (desktop and other hosts): add_subdirectory() this folder, then link lampwork::lampwork.
    set(LAMPWORK_FRAME_W 240 CACHE STRING "Lampwork's frame width in pixels: 16 to 1024, even")
    set(LAMPWORK_FRAME_H 240 CACHE STRING "Lampwork's frame height in pixels: 16 to 1024")
    option(LAMPWORK_STATS "Count what each frame draws (lampwork::stats), for the tools' board estimate" ON)

    add_library(lampwork STATIC ${lampwork_srcs})
    add_library(lampwork::lampwork ALIAS lampwork)
    target_include_directories(lampwork PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_features(lampwork PUBLIC cxx_std_17)
    set_target_properties(lampwork PROPERTIES CXX_EXTENSIONS OFF)

    # As on ESP-IDF, everything built against the engine sees the same frame size.
    target_compile_definitions(lampwork PUBLIC
                               LAMPWORK_FRAME_W=${LAMPWORK_FRAME_W}
                               LAMPWORK_FRAME_H=${LAMPWORK_FRAME_H}
                               LAMPWORK_STATS=$<BOOL:${LAMPWORK_STATS}>)

    # Full optimisation and relaxed float rules for the engine's own sources only (PRIVATE), except in Debug builds,
    # where the engine stays easy to step through.
    if(MSVC)
        target_compile_options(lampwork PRIVATE /fp:fast $<$<NOT:$<CONFIG:Debug>>:/O2>)
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(lampwork PRIVATE -ffast-math $<$<NOT:$<CONFIG:Debug>>:-O3>)
    endif()

    # The engine's sources build with the compiler's defaults, so a new compiler's warning in them never stops a game's
    # build. LAMPWORK_STRICT (off unless asked for) turns their warnings on, as errors, as the examples and the checks
    # have them. Lampwork's own CI builds with it, on the compilers it knows.
    option(LAMPWORK_STRICT "Build the engine's sources with warnings on, as errors (for Lampwork's CI)" OFF)
    if(LAMPWORK_STRICT)
        if(MSVC)
            target_compile_options(lampwork PRIVATE /W4 /WX)
        else()
            target_compile_options(lampwork PRIVATE -Wall -Wextra -Wpedantic -Werror)
        endif()
    endif()
endif()
