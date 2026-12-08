# Lampwork's own checks, run by CTest (lampwork_check.cpp): every example run headless and checked, and the mixer.
add_executable(lampwork_check lampwork_check.cpp)
target_link_libraries(lampwork_check PRIVATE lampwork_examples)
# Warnings as errors for the checks' source, here and in the 320 x 240 program below (set on the file, not the target:
# that program builds the engine's sources too, which keep the engine's own flags).
set_source_files_properties(lampwork_check.cpp PROPERTIES COMPILE_OPTIONS "${LAMPWORK_WARNINGS}")
add_test(NAME lampwork_check COMMAND lampwork_check)
if(LAMPWORK_SANITIZE)
    # A frame 2 bytes off a 4-byte boundary breaks the frame's rules (lampwork.h): the sky's assert (on in this build,
    # whatever its type) must catch it. Clang's alignment check would too; GCC's does not see the sky's stores.
    add_test(NAME lampwork_check_misaligned COMMAND lampwork_check --misaligned)
    set_tests_properties(lampwork_check_misaligned PROPERTIES PASS_REGULAR_EXPRESSION "runtime error: .*alignment|% 4 == 0")
endif()

# The same checks with a 320 x 240 frame: the engine, the examples and the checks built again at that size, in one
# program of their own (the frame's size is fixed when the engine is built). As in the 240 x 240 build, the examples
# and the checks build with warnings as errors and the engine does not, unless LAMPWORK_STRICT is on: a harmless
# warning of one compiler in the engine (GCC 8's in the sky, say) must not stop the build.
set(sized_sources lampwork_check.cpp)
set(sized_dirs "")
foreach(target lampwork lampwork_hello lampwork_model lampwork_drive lampwork_examples)
    get_target_property(dir ${target} SOURCE_DIR)
    get_target_property(sources ${target} SOURCES)
    foreach(source ${sources})
        if(NOT IS_ABSOLUTE ${source})
            set(source ${dir}/${source})
        endif()
        list(APPEND sized_sources ${source})
        if(NOT target STREQUAL "lampwork" OR LAMPWORK_STRICT)
            # (a property set here is seen only by targets made here: the examples' own builds are not touched)
            set_source_files_properties(${source} PROPERTIES COMPILE_OPTIONS "${LAMPWORK_WARNINGS}")
        endif()
    endforeach()
    list(APPEND sized_dirs ${dir})
endforeach()
add_executable(lampwork_check_320x240 ${sized_sources})
target_include_directories(lampwork_check_320x240 PRIVATE ${sized_dirs})
target_compile_features(lampwork_check_320x240 PRIVATE cxx_std_17)
target_compile_definitions(lampwork_check_320x240 PRIVATE LAMPWORK_FRAME_W=320 LAMPWORK_FRAME_H=240)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(lampwork_check_320x240 PRIVATE -ffast-math)  # (as the engine's own build has it)
elseif(MSVC)
    target_compile_options(lampwork_check_320x240 PRIVATE /fp:fast)
endif()
add_test(NAME lampwork_check_320x240 COMMAND lampwork_check_320x240)

# The component's own copies of LICENSE and NOTICE match the repository's. (They are there because a registry archive,
# or a git dependency with path: components/lampwork, holds only that folder.)
foreach(file LICENSE NOTICE)
    add_test(NAME lampwork_component_${file}
             COMMAND ${CMAKE_COMMAND} -E compare_files --ignore-eol ${PROJECT_SOURCE_DIR}/${file}
             ${PROJECT_SOURCE_DIR}/components/lampwork/${file})
endforeach()
