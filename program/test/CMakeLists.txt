spisor_bound_tests()

# The loader of an invented editor. It includes program/, cli/ and runtime's public headers alone, and none of its
# folders is an internal one, so whatever a stranger's loader could not reach does not build here either.
function(quill_loader target frame)
    add_executable(${target} quill_loader.c)
    target_link_libraries(${target} PRIVATE ${frame} spisor_allocator)
    target_include_directories(${target} PRIVATE ${PROJECT_SOURCE_DIR}/test ${PROJECT_SOURCE_DIR}/runtime/src)
    spisor_strict_warnings(${target})
    set_target_properties(${target} PROPERTIES SPISOR_TEST_ONLY TRUE)
endfunction()

quill_loader(quill_loader spisor_program)
quill_loader(quill_loader_held spisor_program_test_hooks)
target_compile_definitions(quill_loader_held PRIVATE QUILL_IS_HELD)
quill_loader(quill_loader_stopped spisor_program_test_hooks)
quill_loader(quill_loader_drawn spisor_program)
target_sources(quill_loader_drawn PRIVATE $<TARGET_OBJECTS:cli_terminal_attached_test_hook>)

# Holds every object of the frame, so a function that draws in one the frame lacks fails to link here, and not in the
# loader that calls it first.
add_executable(whole_frame_test whole_frame_test.c)
target_link_libraries(whole_frame_test PRIVATE spisor_program spisor_allocator)
if(MSVC)
    target_link_options(whole_frame_test PRIVATE "/WHOLEARCHIVE:$<TARGET_FILE:spisor_program>")
elseif(APPLE)
    target_link_options(whole_frame_test PRIVATE "-Wl,-force_load,$<TARGET_FILE:spisor_program>")
else()
    target_link_options(whole_frame_test PRIVATE -Wl,--whole-archive "$<TARGET_FILE:spisor_program>"
        -Wl,--no-whole-archive)
endif()
set_target_properties(whole_frame_test PROPERTIES SPISOR_TEST_ONLY TRUE)
spisor_strict_warnings(whole_frame_test)
add_test(NAME whole_frame_test COMMAND whole_frame_test)

foreach(name environment_test answer_test asker_test command_answer_test running_process_test said_lines_test
        page_table_test service_refusal_test shown_pages_test)
    add_executable(${name} ${name}.c)
    target_link_libraries(${name} PRIVATE spisor_program spisor_allocator_counting)
    target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR}/test ${PROJECT_SOURCE_DIR}/runtime/src
        ${PROJECT_SOURCE_DIR}/program)
    target_compile_definitions(${name} PRIVATE SCRATCH_PATH="${CMAKE_CURRENT_BINARY_DIR}")
    set_target_properties(${name} PROPERTIES SPISOR_TEST_ONLY TRUE)
    spisor_strict_warnings(${name})
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 120)
endforeach()

add_executable(program_layers_test layers_test.c)
target_link_libraries(program_layers_test PRIVATE spisor_program spisor_allocator_counting)
target_include_directories(program_layers_test PRIVATE ${PROJECT_SOURCE_DIR}/test ${PROJECT_SOURCE_DIR}/runtime/src
    ${PROJECT_SOURCE_DIR}/src)
set_target_properties(program_layers_test PROPERTIES SPISOR_TEST_ONLY TRUE)
spisor_strict_warnings(program_layers_test)
add_test(NAME program_layers_test COMMAND program_layers_test)
set_tests_properties(program_layers_test PROPERTIES TIMEOUT 120)

target_sources(shown_pages_test PRIVATE $<TARGET_OBJECTS:cli_terminal_attached_test_hook>)
target_compile_definitions(asker_test PRIVATE GRAFT_PATH="$<TARGET_FILE:graft>")
add_dependencies(asker_test graft)

# In parts, since every case installs a whole world: under the sanitizers one install takes 20 seconds.
spisor_add_host_proof(NAME program_test TEST_NAME program_test_1 SOURCES program_test.c ARGUMENTS 1/8)
foreach(part RANGE 2 8)
    add_test(NAME program_test_${part} COMMAND program_test ${part}/8)
    set_tests_properties(program_test_${part} PROPERTIES TIMEOUT 1200)
endforeach()
target_compile_definitions(program_test PRIVATE QUILL_LOADER_PATH="$<TARGET_FILE:quill_loader>"
    QUILL_LOADER_HELD_PATH="$<TARGET_FILE:quill_loader_held>"
    QUILL_LOADER_DRAWN_PATH="$<TARGET_FILE:quill_loader_drawn>"
    QUILL_LOADER_STOPPED_PATH="$<TARGET_FILE:quill_loader_stopped>" WEIVEL_CORE_PATH="$<TARGET_FILE:weivel_core_shared>"
    WEIVEL_CORE_NAME="$<TARGET_FILE_NAME:weivel_core_shared>" RUNTIME_PATH="$<TARGET_FILE:runtime>"
    RUNTIME_DECLARATION_PATH="${PROJECT_SOURCE_DIR}/runtime/library.json"
    PAGES_PATH="$<TARGET_FILE:runtime_testing>" PAGES_NAME="$<TARGET_FILE_NAME:runtime_testing>"
    PAGES_DECLARATION_PATH="${PROJECT_SOURCE_DIR}/runtime/testing/library.json")
add_dependencies(program_test quill_loader quill_loader_held quill_loader_stopped quill_loader_drawn
    weivel_core_shared runtime runtime_testing)
set_tests_properties(program_test_1 PROPERTIES TIMEOUT 1200)
