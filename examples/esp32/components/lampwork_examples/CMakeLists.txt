# The desktop examples as an ESP-IDF component, for the ESP32 projects beside it (games, bench): the same sources the
# desktop builds (examples/hello, model, drive and examples.cpp), unchanged, by relative path, with the same headers
# (examples.h lists them by name). The engine comes through the component manager (idf_component.yml:
# gkostadinov/lampwork, public: the examples' headers include it); a build without the manager finds it as the
# component named lampwork.
set(examples "${CMAKE_CURRENT_LIST_DIR}/../../..")
set(requires)
if(DEFINED ENV{IDF_COMPONENT_MANAGER} AND "$ENV{IDF_COMPONENT_MANAGER}" STREQUAL "0")
    list(APPEND requires lampwork)
endif()

idf_component_register(
    SRCS "${examples}/examples.cpp" "${examples}/hello/hello.cpp" "${examples}/model/model.cpp" "${examples}/drive/drive.cpp"
    INCLUDE_DIRS "${examples}" "${examples}/hello" "${examples}/model" "${examples}/drive"
    REQUIRES ${requires})

# As strict as the desktop build is with them (its LAMPWORK_WARNINGS), on these sources only.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Wpedantic -Werror)
