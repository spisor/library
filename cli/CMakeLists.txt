# The command line library, for a program written in C to link: its options, its refusals, its questions, its terminal and
# the programs it starts. It needs spisor_library alone and nothing of runtime, which test/ holds. Its headers are
# included as "cli/<name>.h" and offered to no other repository yet.
set(cli_sources answer.c npm_shim.c options.c output.c own_executable.c quiet_run.c refusal.c run_command.c secret_question.c
    terminal_attached.c terminal_look.c terminal_question.c terminal_state.c text_width.c windows_command.c words.c)
if(WIN32)
    list(APPEND cli_sources arguments.c child_windows.c stops_windows.c windows_line.c)
else()
    list(APPEND cli_sources child_posix.c stops_posix.c)
endif()

add_library(spisor_cli_objects OBJECT ${cli_sources})
target_include_directories(spisor_cli_objects PUBLIC ${PROJECT_SOURCE_DIR} PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(spisor_cli_objects PUBLIC spisor_library)
spisor_strict_warnings(spisor_cli_objects)

add_library(spisor_cli STATIC $<TARGET_OBJECTS:spisor_cli_objects>)
target_include_directories(spisor_cli PUBLIC ${PROJECT_SOURCE_DIR})
target_link_libraries(spisor_cli PUBLIC spisor_library)

# Linked as an object before the library, it answers in place of the library's own terminal_attached.
add_library(cli_terminal_attached_test_hook OBJECT terminal_attached.c)
target_include_directories(cli_terminal_attached_test_hook PRIVATE ${PROJECT_SOURCE_DIR})
target_compile_definitions(cli_terminal_attached_test_hook PRIVATE CLI_TERMINAL_TEST_HOOK)
spisor_strict_warnings(cli_terminal_attached_test_hook)
set_target_properties(cli_terminal_attached_test_hook PROPERTIES SPISOR_TEST_ONLY TRUE)

if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    add_subdirectory(test)
endif()
