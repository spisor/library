spisor_bound_tests()

# The loader of an invented editor. It includes program/, cli/ and runtime's public headers alone, and none of its
# folders is an internal one, so whatever a stranger's loader could not reach does not build here either.
function(quill_loader target frame)
    add_executable(${target} quill_loader.c)
    target_link_libraries(${target} PRIVATE ${frame} spisor_allocator naula)
    spisor_strict_warnings(${target})
    set_target_properties(${target} PROPERTIES SPISOR_TEST_ONLY TRUE)
endfunction()

quill_loader(quill_loader spisor_program)
quill_loader(quill_loader_held spisor_program_test_hooks)
target_compile_definitions(quill_loader_held PRIVATE QUILL_IS_HELD)

spisor_add_host_proof(NAME program_test SOURCES program_test.c)
target_compile_definitions(program_test PRIVATE QUILL_LOADER_PATH="$<TARGET_FILE:quill_loader>"
    QUILL_LOADER_HELD_PATH="$<TARGET_FILE:quill_loader_held>" WEIVEL_CORE_PATH="$<TARGET_FILE:weivel_core_shared>"
    WEIVEL_CORE_NAME="$<TARGET_FILE_NAME:weivel_core_shared>" RUNTIME_PATH="$<TARGET_FILE:runtime>"
    RUNTIME_DECLARATION_PATH="${PROJECT_SOURCE_DIR}/runtime/library.json"
    PAGES_PATH="$<TARGET_FILE:runtime_testing>" PAGES_NAME="$<TARGET_FILE_NAME:runtime_testing>"
    PAGES_DECLARATION_PATH="${PROJECT_SOURCE_DIR}/runtime/testing/library.json")
add_dependencies(program_test quill_loader quill_loader_held weivel_core_shared runtime runtime_testing)
set_tests_properties(program_test PROPERTIES TIMEOUT 900)
