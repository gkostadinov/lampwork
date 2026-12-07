# The desktop tools' library, which lampwork_add_game() (cmake/LampworkGame.cmake) builds into each game's <id>_run:
# lampwork_runner (the headless runner: scripts, reports, PNGs). Built only when a game uses it, unless
# LAMPWORK_BUILD_TOOLS is on.
add_library(lampwork_runner STATIC runner.cpp script.cpp png.cpp json.cpp)
target_include_directories(lampwork_runner PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(lampwork_runner PUBLIC lampwork::lampwork)
target_compile_features(lampwork_runner PUBLIC cxx_std_17)
set_target_properties(lampwork_runner PROPERTIES CXX_EXTENSIONS OFF)
lampwork_warnings(lampwork_runner)
if(NOT LAMPWORK_BUILD_TOOLS)
    set_target_properties(lampwork_runner PROPERTIES EXCLUDE_FROM_ALL ON)
endif()
