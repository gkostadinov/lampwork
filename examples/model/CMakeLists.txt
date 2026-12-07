# Model: a cottage built from the model module's parts, as a library: link lampwork_model and call make_model() (model.h).
add_library(lampwork_model STATIC model.cpp)
target_include_directories(lampwork_model PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(lampwork_model PUBLIC lampwork::lampwork)
target_compile_options(lampwork_model PRIVATE ${LAMPWORK_WARNINGS})
