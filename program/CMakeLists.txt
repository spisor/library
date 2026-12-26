# The frame of a native host, for a program written in C to link: it finds its install, records that it runs, opens its
# libraries and registers itself. A program links spisor_program, one allocator and naula, and includes
# "program/program.h", "cli/<name>.h" and "runtime/<name>.h".
set(program_sources action.c answer.c layer_json.c open_libraries.c own_place.c own_run.c program.c register.c
    secret_answers.c)
# An archive hands a program the objects it needs and no other, so naming a whole group of them costs it nothing.
set(program_runtime_objects)
foreach(group objects cache catalog catalog_refresh fetch install processes secret_store updates)
    list(APPEND program_runtime_objects $<TARGET_OBJECTS:runtime_${group}>)
endforeach()

get_property(program_system_libraries GLOBAL PROPERTY SPISOR_RUNTIME_EXECUTABLE_LIBRARIES)

function(add_program_library target)
    add_library(${target} STATIC ${program_sources} ${program_runtime_objects})
    target_include_directories(${target} PUBLIC ${PROJECT_SOURCE_DIR}
        PRIVATE ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/runtime/src)
    target_link_libraries(${target} PUBLIC spisor_cli spisor_library weivel_c_standard
        ${program_system_libraries})
    if(WIN32)
        target_link_libraries(${target} PUBLIC Bcrypt)
    endif()
    spisor_strict_warnings(${target})
endfunction()

add_program_library(spisor_program)

if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    add_program_library(spisor_program_test_hooks)
    target_compile_definitions(spisor_program_test_hooks PRIVATE SPISOR_PROGRAM_TEST_HOOKS)
    set_target_properties(spisor_program_test_hooks PROPERTIES SPISOR_TEST_ONLY TRUE)
    add_subdirectory(test)
endif()
