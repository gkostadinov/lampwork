# The examples: each a lampwork::Game in a library of its own (lampwork_hello, lampwork_model, lampwork_drive), and
# lampwork_examples, which lists them by name for tools/play and the checks (examples.h).
add_subdirectory(hello)
add_subdirectory(model)
add_subdirectory(drive)

add_library(lampwork_examples STATIC examples.cpp)
target_include_directories(lampwork_examples PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(lampwork_examples PUBLIC lampwork_hello lampwork_model lampwork_drive)
target_compile_options(lampwork_examples PRIVATE ${LAMPWORK_WARNINGS})
