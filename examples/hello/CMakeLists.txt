# Hello: the smallest complete Lampwork scene, as a library: link lampwork_hello and call make_hello() (hello.h).
add_library(lampwork_hello STATIC hello.cpp)
target_include_directories(lampwork_hello PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(lampwork_hello PUBLIC lampwork::lampwork)
target_compile_options(lampwork_hello PRIVATE ${LAMPWORK_WARNINGS})
