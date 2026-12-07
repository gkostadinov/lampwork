# Lampwork, a software 3D game engine for the ESP32: a renderer drawing a
# 240 x 240 RGB565 frame, the modules on it (light, effects, sky, terrain,
# models, vehicles) and a sound mixer (lampwork_audio). Plain C++17: no ESP-IDF
# or RTOS calls, so it also builds on a desktop.
set(srcs lampwork_common.cpp lampwork_3d.cpp lampwork_light.cpp lampwork_fx.cpp lampwork_sky.cpp lampwork_sky_tables.cpp lampwork_terrain.cpp
    lampwork_model.cpp lampwork_vehicle.cpp lampwork_vehicle_fx.cpp lampwork_audio.cpp lampwork_calls.cpp lampwork_font.cpp lampwork_hud.cpp lampwork_sound.cpp)
idf_component_register(SRCS ${srcs} INCLUDE_DIRS ".")
# The drawing is the hot loop: full optimisation, relaxed float rules.
set_source_files_properties(${srcs} PROPERTIES COMPILE_OPTIONS "-O3;-ffast-math")
