# The games engine: a 3D software renderer drawing a 240 x 240 RGB565 frame,
# the modules on it (light, effects, sky, terrain, models, vehicles) and a
# sound mixer (games_audio). Plain
# C++17: no ESP-IDF or RTOS calls, so it also builds on a desktop (tests).
set(srcs games_common.cpp games_3d.cpp games_light.cpp games_fx.cpp games_sky.cpp games_sky_tables.cpp games_terrain.cpp
    games_model.cpp games_vehicle.cpp games_vehicle_fx.cpp games_audio.cpp games_calls.cpp)
idf_component_register(SRCS ${srcs} INCLUDE_DIRS ".")
# The drawing is the hot loop: full optimisation, relaxed float rules.
set_source_files_properties(${srcs} PROPERTIES COMPILE_OPTIONS "-O3;-ffast-math")
