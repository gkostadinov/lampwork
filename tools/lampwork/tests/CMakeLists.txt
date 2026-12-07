# The lampwork command line's unit tests: scenarios and --input, expectations, build diagnostics, the docs search,
# project discovery and the command line's exit statuses.
find_package(Python3 3.9 COMPONENTS Interpreter QUIET)
if(NOT Python3_Interpreter_FOUND)
    message(STATUS "Lampwork: no Python 3.9 or later, so the lampwork command line's tests are skipped")
    return()
endif()

add_test(NAME lampwork_cli_unit
         COMMAND ${Python3_EXECUTABLE} -m unittest discover -s ${CMAKE_CURRENT_SOURCE_DIR}
                 -t ${CMAKE_CURRENT_SOURCE_DIR}/../..)
# (no bytecode in the source tree)
set_tests_properties(lampwork_cli_unit PROPERTIES ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
