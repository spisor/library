set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
if(NOT WIN32)
    find_package(Threads REQUIRED)
endif()

set(host_sources src/absent_applications.c src/application_choices.c src/application_run.c src/catalog_inputs.c src/catalog_writer.c
    src/command_action.c src/command_background.c src/command_catalog_build.c src/command_hook.c src/command_install.c src/command_launch.c src/command_marketplace.c src/command_open.c
    src/command_remove.c src/command_session.c src/command_status.c src/command_ui.c src/command_update.c src/host_context.c
    src/host_definition.c src/host_holds.c src/host_options.c
    src/host_output.c src/host_service.c src/host_start.c src/install_by_name.c src/install_warning_report.c src/interface_run.c src/known_sizes.c src/launch_environment.c src/launch_note.c src/launch_session.c src/marketplace_copies.c src/loader_layers.c src/loader_start.c src/npm_shim.c src/open_requests.c src/own_executable.c src/own_login.c src/own_run.c src/secret_answers.c src/secret_question.c src/session_awaited.c src/session_compaction.c src/session_ending.c src/session_forming.c src/session_hanging.c src/session_joining.c src/session_look.c src/session_ready.c src/session_repair.c src/session_tiers.c src/session_variables.c src/session_vendor.c src/taken_commands.c src/terminal_question.c src/terminal_state.c src/windows_command.c)
if(WIN32)
    set(host_platform_sources src/child_windows.c src/host_arguments.c src/open_requests_windows.c src/opening_stop_windows.c)
else()
    set(host_platform_sources src/child_posix.c src/open_requests_posix.c src/opening_stop_posix.c)
endif()

add_library(host_objects OBJECT ${host_sources} ${host_platform_sources})
target_include_directories(host_objects PUBLIC src ${PROJECT_SOURCE_DIR}/runtime/src PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(host_objects PUBLIC runtime_objects)
spisor_strict_warnings(host_objects)


add_library(host_ready_timeout OBJECT src/ready_timeout.c)
target_include_directories(host_ready_timeout PRIVATE src)
spisor_strict_warnings(host_ready_timeout)

add_library(host_terminal_attached OBJECT src/terminal_attached.c)
target_include_directories(host_terminal_attached PRIVATE src)
spisor_strict_warnings(host_terminal_attached)

add_library(host_terminal_attached_test_hook OBJECT src/terminal_attached.c)
target_include_directories(host_terminal_attached_test_hook PRIVATE src)
target_compile_definitions(host_terminal_attached_test_hook PRIVATE HOST_TERMINAL_TEST_HOOK)
spisor_strict_warnings(host_terminal_attached_test_hook)
set_target_properties(host_terminal_attached_test_hook PROPERTIES SPISOR_TEST_ONLY TRUE)

add_library(host_ready_timeout_test_hook OBJECT src/ready_timeout.c)
target_include_directories(host_ready_timeout_test_hook PRIVATE src)
target_compile_definitions(host_ready_timeout_test_hook PRIVATE HOST_READY_TIMEOUT_TEST_HOOK)
spisor_strict_warnings(host_ready_timeout_test_hook)
set_target_properties(host_ready_timeout_test_hook PROPERTIES SPISOR_TEST_ONLY TRUE)

set(host_runtime_shared_objects $<TARGET_OBJECTS:runtime_change_reversal> $<TARGET_OBJECTS:runtime_commands> $<TARGET_OBJECTS:runtime_secret_store>
    $<TARGET_OBJECTS:runtime_fetch> $<TARGET_OBJECTS:runtime_identity>
    $<TARGET_OBJECTS:runtime_install_by_id> $<TARGET_OBJECTS:runtime_marketplace_build> $<TARGET_OBJECTS:runtime_marketplace_reading>
    $<TARGET_OBJECTS:runtime_catalog> $<TARGET_OBJECTS:runtime_catalog_refresh>
    $<TARGET_OBJECTS:runtime_cache> $<TARGET_OBJECTS:runtime_updates> $<TARGET_OBJECTS:runtime_processes>
    $<TARGET_OBJECTS:runtime_hosts> $<TARGET_OBJECTS:runtime_hosts_definition>
    $<TARGET_OBJECTS:runtime_processes_definition>)
set(host_runtime_objects ${host_runtime_shared_objects} $<TARGET_OBJECTS:runtime_path_entry>
    $<TARGET_OBJECTS:runtime_install> $<TARGET_OBJECTS:host_ready_timeout>
    $<TARGET_OBJECTS:host_terminal_attached>)

# Called from a consumer's folder too, by spisor_add_host_proof, so it names the library's folders and libraries
# without the caller's scope.
if(WIN32)
    set_property(GLOBAL APPEND PROPERTY SPISOR_RUNTIME_EXECUTABLE_LIBRARIES Iphlpapi)
endif()

function(host_executable target output_name)
    cmake_parse_arguments(PARSE_ARGV 2 HOST "TEST_HOOKS" "" "")
    add_executable(${target} ${HOST_UNPARSED_ARGUMENTS})
    get_property(runtime_executable_libraries GLOBAL PROPERTY SPISOR_RUNTIME_EXECUTABLE_LIBRARIES)
    target_link_libraries(${target} PRIVATE runtime_objects spisor_allocator ${runtime_executable_libraries})
    if(HOST_TEST_HOOKS)
        runtime_link_naula(${target} TEST_HOOKS)
    else()
        runtime_link_naula(${target})
    endif()
    target_include_directories(${target} PRIVATE ${spisor_library_SOURCE_DIR}/host/src
        ${spisor_library_SOURCE_DIR}/runtime/src ${spisor_library_SOURCE_DIR}/src)
    set_target_properties(${target} PROPERTIES OUTPUT_NAME ${output_name})
    spisor_strict_warnings(${target})
endfunction()

host_executable(spisor_host spisor-host src/main.c $<TARGET_OBJECTS:host_objects> ${host_runtime_objects})

if(WIN32)
    set(host_boot_platform_sources src/child_windows.c src/host_arguments.c ${PROJECT_SOURCE_DIR}/runtime/src/command_line_windows.c
        ${PROJECT_SOURCE_DIR}/runtime/src/windows_process.c)
else()
    set(host_boot_platform_sources src/child_posix.c)
endif()
set(host_boot_runtime_sources active_set.c active_set_shape.c alive_stamp.c boot.c boot_hint.c boot_resolve.c
    cache_folders.c cache_marker.c cache_place.c cache_refusal.c
    catalog_answer.c catalog_path.c catalog_semver.c catalog_text.c directory_tree.c file_stream.c file_times.c
    process_alive.c host_advice.c host_references.c hosts_lock.c
    identity_id.c json_service.c kept_file.c record_head.c kept_format.c node_json_file.c platform_key.c run_records.c runnable.c segment.c sha256_file.c
    atomic.c
    user_home.c)
list(TRANSFORM host_boot_runtime_sources PREPEND ${PROJECT_SOURCE_DIR}/runtime/src/)

# spisor-boot changes almost never once published, so it carries only what boot.resolve needs.
add_executable(spisor_boot src/boot_main.c src/host_output.c src/host_service.c src/own_executable.c src/windows_command.c
    ${host_boot_platform_sources} ${host_boot_runtime_sources})
target_link_libraries(spisor_boot PRIVATE spisor_library spisor_allocator)
runtime_link_naula(spisor_boot)
target_include_directories(spisor_boot PRIVATE ${PROJECT_SOURCE_DIR}/host/src ${PROJECT_SOURCE_DIR}/runtime/src
    ${PROJECT_SOURCE_DIR}/src)
set_target_properties(spisor_boot PROPERTIES OUTPUT_NAME spisor-boot)
spisor_strict_warnings(spisor_boot)

if(WIN32)
    add_dependencies(spisor_host runtime_launcher)
endif()

set(SPISOR_HOST_VERSION 0.4.0)

if(WIN32)
    set(stage_bundle_platform_sources src/host_arguments.c)
else()
    set(stage_bundle_platform_sources "")
endif()
host_executable(stage_bundle stage-bundle bundle/stage_bundle.c ${stage_bundle_platform_sources} ${host_runtime_objects})

set(SPISOR_C_HOST_VERSION 0.2.0)
set(SPISOR_C_HOST_SCRIPT ${CMAKE_CURRENT_SOURCE_DIR}/bundle/c_host_bundle.cmake)

function(stage_bundles target executable directory)
    set(host_files $<TARGET_FILE:${executable}> $<TARGET_FILE:spisor_boot>)
    if(WIN32)
        list(APPEND host_files $<TARGET_FILE:runtime_launcher>)
    endif()
    add_custom_target(${target} ALL
        COMMAND stage_bundle host ${directory}/spisor-host ${SPISOR_HOST_VERSION} ${host_files}
        COMMAND stage_bundle library ${directory}/runtime ${PROJECT_SOURCE_DIR}/runtime/library.json $<TARGET_FILE:runtime>
        COMMAND ${CMAKE_COMMAND} -DSTAGE_BUNDLE=$<TARGET_FILE:stage_bundle> -DDIRECTORY=${directory}/c-host
            -DVERSION=${SPISOR_C_HOST_VERSION} -DPROGRAM=$<TARGET_FILE:weivel-host>
            "-DLIBRARIES=$<TARGET_FILE:weivel_c_shared>;$<TARGET_FILE:weivel_c_standard_shared>"
            -DCORE=$<TARGET_FILE:weivel_core_shared> -DSTANDARD=$<TARGET_FILE:weivel_standard_shared>
            -DSCRATCH=${CMAKE_CURRENT_BINARY_DIR}/${target}-c-host-inputs/$<CONFIG> -P ${SPISOR_C_HOST_SCRIPT}
        VERBATIM)
    add_dependencies(${target} stage_bundle ${executable} spisor_boot runtime weivel-host weivel_c_shared
        weivel_c_standard_shared weivel_core_shared weivel_standard_shared)
    if(WIN32)
        add_dependencies(${target} runtime_launcher)
    endif()
endfunction()

stage_bundles(spisor_host_bundles spisor_host $<TARGET_FILE_DIR:spisor_host>/bundles)

# Not built by default: it runs weivel/typescript's bundler, so it needs node and that checkout installed and built.
# CMake's string(JSON) writes the host data's keys in its own sorted order, so host.json's node members read builds,
# minimum, pinned: the content is what the pin says, and every reader and test compares it as JSON.
set(SPISOR_TYPESCRIPT_HOST_VERSION 0.3.0)
set(SPISOR_TYPESCRIPT_HOST_SCRIPT ${CMAKE_CURRENT_SOURCE_DIR}/bundle/typescript_host_bundle.cmake)
add_custom_target(typescript_host_bundle
    COMMAND ${CMAKE_COMMAND} -DSTAGE_BUNDLE=$<TARGET_FILE:stage_bundle>
        -DDIRECTORY=$<TARGET_FILE_DIR:spisor_host>/bundles/typescript-host -DVERSION=${SPISOR_TYPESCRIPT_HOST_VERSION}
        -DCHECKOUT=${SPISOR_WEIVEL_TYPESCRIPT_DIR} -DNODE_PIN=${CMAKE_CURRENT_SOURCE_DIR}/bundle/node.json
        -DCORE=$<TARGET_FILE:weivel_core_shared> -DSTANDARD=$<TARGET_FILE:weivel_standard_shared>
        -DSCRATCH=${CMAKE_CURRENT_BINARY_DIR}/typescript-host-inputs/$<CONFIG> -P ${SPISOR_TYPESCRIPT_HOST_SCRIPT}
    VERBATIM)
add_dependencies(typescript_host_bundle stage_bundle spisor_host weivel_core_shared weivel_standard_shared)

if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    add_subdirectory(test)
else()
    add_subdirectory(test/kit)
endif()
