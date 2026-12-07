idf_component_register(SRCS main.cpp)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
# Spin's game (spin_game.h), shared with the runtime's build check in this repository. (On the target, not as the
# component's own include directory: that folder is inside another component's.)
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../../../../../components/lampwork_esp32/test_apps/spin/main")
