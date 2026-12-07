# Drive: a four-wheel vehicle on open land, as a library: link lampwork_drive and call make_drive() (drive.h).
add_library(lampwork_drive STATIC drive.cpp)
target_include_directories(lampwork_drive PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(lampwork_drive PUBLIC lampwork::lampwork)
target_compile_options(lampwork_drive PRIVATE ${LAMPWORK_WARNINGS})
