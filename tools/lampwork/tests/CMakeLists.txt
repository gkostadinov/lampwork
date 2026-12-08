# The lampwork command line's tests: the unit tests (scenarios and --input, expectations, build diagnostics, the docs
# search, project discovery, exit statuses, the MCP server's protocol) and two end-to-end tests, each making projects
# in a temporary folder (outside the checkout, as lampwork new requires) and building, running and checking them: one
# through the command line (a project from each template), one through the MCP server on stdio (as a legacy and as a
# stateless client).
find_package(Python3 3.9 COMPONENTS Interpreter QUIET)
if(NOT Python3_Interpreter_FOUND)
    message(STATUS "Lampwork: no Python 3.9 or later, so the lampwork command line's tests are skipped")
    return()
endif()

add_test(NAME lampwork_cli_unit
         COMMAND ${Python3_EXECUTABLE} -m unittest discover -s ${CMAKE_CURRENT_SOURCE_DIR}
                 -t ${CMAKE_CURRENT_SOURCE_DIR}/../..)
add_test(NAME lampwork_cli_end_to_end COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/end_to_end.py)
add_test(NAME lampwork_mcp_end_to_end COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/mcp_end_to_end.py)
# No bytecode in the source tree. The end-to-end tests build whole games (seconds; the timeouts are for slow machines).
set_tests_properties(lampwork_cli_unit lampwork_cli_end_to_end lampwork_mcp_end_to_end
                     PROPERTIES ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
set_tests_properties(lampwork_cli_end_to_end PROPERTIES TIMEOUT 600)
set_tests_properties(lampwork_mcp_end_to_end PROPERTIES TIMEOUT 600)
