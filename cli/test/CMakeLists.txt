spisor_bound_tests()

# A program of an invented name on the library's every object, so one that needs anything of runtime does not link, and
# none of whose folders is runtime's, so a header of runtime's is not found.
add_executable(orchard orchard.c $<TARGET_OBJECTS:spisor_cli_objects>)
target_include_directories(orchard PRIVATE ${PROJECT_SOURCE_DIR})
target_link_libraries(orchard PRIVATE spisor_library spisor_allocator naula)
spisor_strict_warnings(orchard)

add_executable(cli_program_test cli_program_test.c)
target_include_directories(cli_program_test PRIVATE ${PROJECT_SOURCE_DIR}/test)
target_compile_definitions(cli_program_test PRIVATE ORCHARD_PATH="$<TARGET_FILE:orchard>")
spisor_strict_warnings(cli_program_test)
add_dependencies(cli_program_test orchard)
add_test(NAME cli_program_test COMMAND cli_program_test)

add_executable(cli_answer_test answer_test.c $<TARGET_OBJECTS:spisor_cli_objects>)
target_include_directories(cli_answer_test PRIVATE ${PROJECT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/test)
target_link_libraries(cli_answer_test PRIVATE spisor_library spisor_allocator_counting naula)
spisor_strict_warnings(cli_answer_test)
add_test(NAME cli_answer_test COMMAND cli_answer_test)

if(WIN32)
    add_executable(cli_terminal_look_test terminal_look_test.c)
    target_include_directories(cli_terminal_look_test PRIVATE ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/test)
    target_link_libraries(cli_terminal_look_test PRIVATE spisor_cli spisor_allocator naula)
    spisor_strict_warnings(cli_terminal_look_test)
    add_test(NAME cli_terminal_look_test COMMAND cli_terminal_look_test)
else()
    find_package(Threads REQUIRED)
    add_executable(cli_child_test child_test.c)
    target_include_directories(cli_child_test PRIVATE ${PROJECT_SOURCE_DIR}/test)
    target_link_libraries(cli_child_test PRIVATE spisor_cli spisor_allocator naula Threads::Threads)
    spisor_strict_warnings(cli_child_test)
    add_test(NAME cli_child_test COMMAND cli_child_test)
endif()

# The program the tests below start, which knows nothing of the library.
add_executable(graft graft.c)
spisor_strict_warnings(graft)

add_executable(cli_quiet_run_test quiet_run_test.c $<TARGET_OBJECTS:spisor_cli_objects>)
target_include_directories(cli_quiet_run_test PRIVATE ${PROJECT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/test)
target_link_libraries(cli_quiet_run_test PRIVATE spisor_library spisor_allocator_counting naula)
target_compile_definitions(cli_quiet_run_test PRIVATE GRAFT_PATH="$<TARGET_FILE:graft>"
    SCRATCH_PATH="${CMAKE_CURRENT_BINARY_DIR}/quiet-run-$<CONFIG>")
spisor_strict_warnings(cli_quiet_run_test)
add_dependencies(cli_quiet_run_test graft)
add_test(NAME cli_quiet_run_test COMMAND cli_quiet_run_test)

add_executable(cli_run_command_test run_command_test.c)
target_include_directories(cli_run_command_test PRIVATE ${PROJECT_SOURCE_DIR}/test)
target_link_libraries(cli_run_command_test PRIVATE spisor_cli spisor_allocator naula)
target_compile_definitions(cli_run_command_test PRIVATE GRAFT_PATH="$<TARGET_FILE:graft>"
    SCRATCH_PATH="${CMAKE_CURRENT_BINARY_DIR}/run-command-$<CONFIG>")
spisor_strict_warnings(cli_run_command_test)
add_dependencies(cli_run_command_test graft)
add_test(NAME cli_run_command_test COMMAND cli_run_command_test)

if(NOT WIN32)
    add_executable(cli_child_terminal_test child_terminal_test.c)
    target_include_directories(cli_child_terminal_test PRIVATE ${PROJECT_SOURCE_DIR}/test)
    target_compile_definitions(cli_child_terminal_test PRIVATE ORCHARD_PATH="$<TARGET_FILE:orchard>"
        GRAFT_PATH="$<TARGET_FILE:graft>")
    spisor_strict_warnings(cli_child_terminal_test)
    add_dependencies(cli_child_terminal_test orchard graft)
    add_test(NAME cli_child_terminal_test COMMAND cli_child_terminal_test)
else()
    add_executable(cli_child_console_test child_console_test.c $<TARGET_OBJECTS:spisor_cli_objects>)
    target_include_directories(cli_child_console_test PRIVATE ${PROJECT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/test)
    target_link_libraries(cli_child_console_test PRIVATE spisor_library spisor_allocator naula)
    spisor_strict_warnings(cli_child_console_test)
    add_test(NAME cli_child_console_test COMMAND cli_child_console_test)
endif()
