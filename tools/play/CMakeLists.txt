# lampwork-play: runs an example headless and writes some of its frames as PNG files (play.cpp).
add_executable(lampwork-play play.cpp png.cpp)
target_link_libraries(lampwork-play PRIVATE lampwork_examples)
target_compile_options(lampwork-play PRIVATE ${LAMPWORK_WARNINGS})
