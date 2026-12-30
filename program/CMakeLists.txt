# The frame of a native host, for a program written in C to link: it finds its install, records that it runs, opens its
# libraries and registers itself. A program links spisor_program and one allocator, in any order, and includes
# "program/<name>.h", "cli/<name>.h" and "runtime/<name>.h". naula comes last of what the frame hands on, since a linker
# that reads each archive once has to have met every use of it.
set(program_sources action.c answer.c asker.c cache_files.c command_answer.c environment.c layer_json.c layers.c open_libraries.c own_place.c own_run.c page_table.c pages.c portable.c program.c register.c running_process.c said_lines.c
    secret_answers.c service_refusal.c take_back.c)
# An archive hands a program the objects it needs and no other, so naming a whole group of them costs it nothing.
set(program_runtime_objects)
foreach(group objects cache catalog catalog_refresh change_reversal commands fetch hosts identity install install_by_id
        path_entry processes secret_store updates)
    list(APPEND program_runtime_objects $<TARGET_OBJECTS:runtime_${group}>)
endforeach()

get_property(program_system_libraries GLOBAL PROPERTY SPISOR_RUNTIME_EXECUTABLE_LIBRARIES)

function(add_program_library target)
    add_library(${target} STATIC ${program_sources} ${program_runtime_objects})
    target_include_directories(${target} PUBLIC ${PROJECT_SOURCE_DIR}
        PRIVATE ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/runtime/src)
    target_link_libraries(${target} PUBLIC spisor_cli spisor_library weivel_c_standard
        ${program_system_libraries} naula)
    if(WIN32)
        target_link_libraries(${target} PUBLIC Bcrypt)
    endif()
    spisor_strict_warnings(${target})
endfunction()

add_program_library(spisor_program)

# The frame for a loader's tests, which tells program_reached each step it comes to. The one of stop_at_step.c ends the
# program there, unless the program defines its own. A program naming spisor_program through objects of its own names
# this one before them, so that the linker takes the frame from here.
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR OR SPISOR_HOST_PROOF_KIT)
    add_program_library(spisor_program_test_hooks)
    target_sources(spisor_program_test_hooks PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test/stop_at_step.c)
    target_compile_definitions(spisor_program_test_hooks PRIVATE SPISOR_PROGRAM_TEST_HOOKS)
    set_target_properties(spisor_program_test_hooks PROPERTIES SPISOR_TEST_ONLY TRUE)

    # The application a loader's tests ask, which answers what a test wrote down for it.
    add_executable(told_application ${CMAKE_CURRENT_SOURCE_DIR}/test/told_application.c)
    target_compile_definitions(told_application PRIVATE $<$<C_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS>)
    set_target_properties(told_application PROPERTIES SPISOR_TEST_ONLY TRUE)
    spisor_strict_warnings(told_application)
endif()

if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    add_subdirectory(test)
endif()
