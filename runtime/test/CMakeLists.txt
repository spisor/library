spisor_bound_tests()

# download's test hooks, plain http among them, which a test takes for its loopback fixture.
include_directories(${download_SOURCE_DIR}/src)

# IN_PARTS <n> registers the program as n tests, one for each part its source splits it into.
function(runtime_test_with_allocator name allocator)
    cmake_parse_arguments(PARSE_ARGV 2 RUNTIME_TEST "TEST_HOOKS" "IN_PARTS" "")
    add_executable(${name} ${name}.c ${RUNTIME_TEST_UNPARSED_ARGUMENTS} $<TARGET_OBJECTS:runtime_path_entry_test_hooks>)
    target_link_libraries(${name} PRIVATE runtime_objects ${allocator} ${runtime_secret_store_libraries}
        ${runtime_path_entry_libraries} ${runtime_loopback_port_libraries})
    target_link_libraries(${name} PRIVATE spisor_vector_reader)
    if(RUNTIME_TEST_TEST_HOOKS)
        runtime_link_naula(${name} TEST_HOOKS)
    else()
        runtime_link_naula(${name})
    endif()
    target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR}/test ${PROJECT_SOURCE_DIR}/src)
    spisor_strict_warnings(${name})
    target_compile_definitions(${name} PRIVATE RUNTIME_SCRATCH_PATH="${CMAKE_CURRENT_BINARY_DIR}"
        TEST_BUILD_FOLDER="${CMAKE_BINARY_DIR}")
    if("IN_PARTS" IN_LIST ARGN)
        spisor_add_failure_parts(${name} ${name} "${RUNTIME_TEST_IN_PARTS}")
    else()
        add_test(NAME ${name} COMMAND ${name})
        set_tests_properties(${name} PROPERTIES SKIP_RETURN_CODE 77)
    endif()
endfunction()

function(runtime_test name)
    runtime_test_with_allocator(${name} spisor_allocator ${ARGN})
endfunction()

runtime_test_with_allocator(reader_with_counting_allocator_test spisor_allocator_counting
    $<TARGET_OBJECTS:runtime_secret_store>)
target_compile_definitions(reader_with_counting_allocator_test PRIVATE
    SPISOR_VECTOR_READER_VECTOR_PATH="${PROJECT_SOURCE_DIR}/test/vectors/vector-reader.json")

foreach(name paths_test settings_test log_test places_test)
    runtime_test(${name} $<TARGET_OBJECTS:runtime_secret_store>)
endforeach()

# The stamper built with clocks the test sets; what it is linked with reads the real ones.
runtime_test(said_queue_test ${PROJECT_SOURCE_DIR}/runtime/src/said_queue.c $<TARGET_OBJECTS:runtime_secret_store>)
runtime_test(run_stamper_test ${PROJECT_SOURCE_DIR}/runtime/src/run_stamper.c $<TARGET_OBJECTS:runtime_secret_store>)
target_compile_definitions(run_stamper_test PRIVATE runtime_now_milliseconds=set_wall_milliseconds
    runtime_clock_milliseconds=set_awake_milliseconds)

runtime_test(secrets_test fake_secret_backend.c)
runtime_test(config_test fake_secret_backend.c)
runtime_test(scope_test $<TARGET_OBJECTS:runtime_standard> $<TARGET_OBJECTS:runtime_text> $<TARGET_OBJECTS:runtime_secret_store>)
target_link_libraries(scope_test PRIVATE weivel_standard spisor_described_checks)
runtime_test(scope_services_test $<TARGET_OBJECTS:runtime_standard> $<TARGET_OBJECTS:runtime_text> $<TARGET_OBJECTS:runtime_secret_store>)
target_link_libraries(scope_services_test PRIVATE weivel_standard)
runtime_test_with_allocator(scope_http_test spisor_allocator_counting TEST_HOOKS http_fixture.c
    $<TARGET_OBJECTS:runtime_standard_test_hooks> $<TARGET_OBJECTS:runtime_text> $<TARGET_OBJECTS:runtime_secret_store>)
target_link_libraries(scope_http_test PRIVATE weivel_standard)
if(WIN32)
    target_link_libraries(scope_http_test PRIVATE Ws2_32)
endif()
find_program(RUNTIME_TEST_OPENSSL openssl)
if(RUNTIME_TEST_OPENSSL)
    target_sources(scope_http_test PRIVATE ${download_SOURCE_DIR}/test/openssl_program.c)
    target_include_directories(scope_http_test PRIVATE ${download_SOURCE_DIR}/test)
    target_compile_definitions(scope_http_test PRIVATE DOWNLOAD_TEST_OPENSSL="${RUNTIME_TEST_OPENSSL}")
else()
    message(WARNING "scope_http_test leaves out the refused certificate, which it makes with the openssl program")
endif()
runtime_test_with_allocator(scope_endpoints_test spisor_allocator_counting http_fixture.c
    $<TARGET_OBJECTS:runtime_standard> $<TARGET_OBJECTS:runtime_text> $<TARGET_OBJECTS:runtime_secret_store>)
target_link_libraries(scope_endpoints_test PRIVATE weivel_standard)
if(WIN32)
    target_link_libraries(scope_endpoints_test PRIVATE Ws2_32)
endif()
runtime_test_with_allocator(scope_routes_test spisor_allocator_counting TEST_HOOKS http_fixture.c
    $<TARGET_OBJECTS:runtime_standard_test_hooks> $<TARGET_OBJECTS:runtime_text> $<TARGET_OBJECTS:runtime_secret_store>)
target_link_libraries(scope_routes_test PRIVATE weivel_standard)
if(WIN32)
    target_link_libraries(scope_routes_test PRIVATE Ws2_32)
endif()
runtime_test(log_queue_test $<TARGET_OBJECTS:runtime_standard> $<TARGET_OBJECTS:runtime_text> $<TARGET_OBJECTS:runtime_secret_store>)
target_link_libraries(log_queue_test PRIVATE weivel_standard)
runtime_test_with_allocator(out_of_memory_scope_test spisor_allocator_counting TEST_HOOKS http_fixture.c
    $<TARGET_OBJECTS:runtime_standard> $<TARGET_OBJECTS:runtime_text> $<TARGET_OBJECTS:runtime_secret_store>)
target_link_libraries(out_of_memory_scope_test PRIVATE weivel_standard)
if(WIN32)
    target_link_libraries(out_of_memory_scope_test PRIVATE Ws2_32)
endif()

runtime_test(directory_tree_test $<TARGET_OBJECTS:runtime_secret_store>)
runtime_test(json_edit_test $<TARGET_OBJECTS:runtime_secret_store>)
runtime_test_with_allocator(json_comments_test spisor_allocator_counting $<TARGET_OBJECTS:runtime_secret_store>)
runtime_test(json_key_change_test $<TARGET_OBJECTS:runtime_secret_store>)

runtime_test(registry_test $<TARGET_OBJECTS:runtime_secret_store>)
if(NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(registry_test PRIVATE Threads::Threads)
endif()

if(WIN32 OR APPLE)
    if(WIN32)
        runtime_test(secret_store_test $<TARGET_OBJECTS:runtime_secret_store_test_hooks>)
    else()
        runtime_test(secret_store_test $<TARGET_OBJECTS:runtime_secret_store>)
    endif()
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    runtime_test(secret_linux_test $<TARGET_OBJECTS:runtime_secret_store_test_hooks>)
endif()

runtime_test(changes_test $<TARGET_OBJECTS:runtime_change_reversal_test_hooks> $<TARGET_OBJECTS:runtime_commands>
    $<TARGET_OBJECTS:runtime_cache> $<TARGET_OBJECTS:runtime_secret_store>
    $<TARGET_OBJECTS:runtime_catalog> $<TARGET_OBJECTS:runtime_catalog_refresh> $<TARGET_OBJECTS:runtime_fetch>)
if(NOT WIN32)
    target_link_libraries(changes_test PRIVATE Threads::Threads)
endif()

runtime_test(changes_settle_test $<TARGET_OBJECTS:runtime_change_reversal> $<TARGET_OBJECTS:runtime_commands>
    $<TARGET_OBJECTS:runtime_cache>
    $<TARGET_OBJECTS:runtime_secret_store>
    $<TARGET_OBJECTS:runtime_catalog> $<TARGET_OBJECTS:runtime_catalog_refresh> $<TARGET_OBJECTS:runtime_fetch>)

runtime_test_with_allocator(changes_invented_test spisor_allocator_counting
    $<TARGET_OBJECTS:runtime_change_reversal> $<TARGET_OBJECTS:runtime_commands>
    $<TARGET_OBJECTS:runtime_cache> $<TARGET_OBJECTS:runtime_secret_store>
    $<TARGET_OBJECTS:runtime_catalog> $<TARGET_OBJECTS:runtime_catalog_refresh> $<TARGET_OBJECTS:runtime_fetch>)
set_tests_properties(changes_invented_test PROPERTIES TIMEOUT 1800)

runtime_test(path_entry_test $<TARGET_OBJECTS:runtime_change_reversal> $<TARGET_OBJECTS:runtime_commands>
    $<TARGET_OBJECTS:runtime_cache> $<TARGET_OBJECTS:runtime_secret_store>
    $<TARGET_OBJECTS:runtime_catalog> $<TARGET_OBJECTS:runtime_catalog_refresh> $<TARGET_OBJECTS:runtime_fetch>)

add_executable(command_probe command_probe.c)
spisor_strict_warnings(command_probe)

runtime_test(commands_test $<TARGET_OBJECTS:runtime_change_reversal> $<TARGET_OBJECTS:runtime_commands>
    $<TARGET_OBJECTS:runtime_cache> $<TARGET_OBJECTS:runtime_secret_store>
    $<TARGET_OBJECTS:runtime_catalog> $<TARGET_OBJECTS:runtime_catalog_refresh> $<TARGET_OBJECTS:runtime_fetch>)
target_compile_definitions(commands_test PRIVATE RUNTIME_PROBE_PATH="$<TARGET_FILE:command_probe>")
add_dependencies(commands_test command_probe)
if(WIN32)
    add_dependencies(commands_test runtime_launcher)
    # It holds and moves away the runtime-launcher.exe beside it, so it gets a copy no other test copies shims from.
    set(commands_test_directory ${CMAKE_BINARY_DIR}/bin/commands_test/$<CONFIG>)
    set_target_properties(commands_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${commands_test_directory})
    add_custom_command(OUTPUT ${commands_test_directory}/runtime-launcher.exe DEPENDS runtime_launcher
        COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:runtime_launcher>
        ${commands_test_directory}/runtime-launcher.exe)
    add_custom_target(commands_test_launcher DEPENDS ${commands_test_directory}/runtime-launcher.exe)
    add_dependencies(commands_test commands_test_launcher)
endif()
runtime_test(lifecycle_test $<TARGET_OBJECTS:runtime_change_reversal> $<TARGET_OBJECTS:runtime_commands>
    $<TARGET_OBJECTS:runtime_cache> $<TARGET_OBJECTS:runtime_secret_store>
    $<TARGET_OBJECTS:runtime_catalog> $<TARGET_OBJECTS:runtime_catalog_refresh> $<TARGET_OBJECTS:runtime_fetch>)
if(WIN32)
    add_dependencies(lifecycle_test runtime_launcher)
endif()

runtime_test(sha256_file_test $<TARGET_OBJECTS:runtime_secret_store>)
runtime_test(pause_test $<TARGET_OBJECTS:runtime_secret_store>)
runtime_test(secret_input_test $<TARGET_OBJECTS:runtime_secret_store>)
set_tests_properties(pause_test PROPERTIES TIMEOUT 30)
runtime_test(identity_test fake_forge.c $<TARGET_OBJECTS:runtime_identity>
    $<TARGET_OBJECTS:runtime_fetch> $<TARGET_OBJECTS:runtime_secret_store>)

runtime_test(fetch_test TEST_HOOKS http_fixture.c $<TARGET_OBJECTS:runtime_fetch_test_hooks> $<TARGET_OBJECTS:runtime_secret_store>)
if(WIN32)
    target_link_libraries(fetch_test PRIVATE Ws2_32)
endif()

runtime_test(marketplace_build_test TEST_HOOKS fake_forge.c $<TARGET_OBJECTS:runtime_marketplace_build>
    $<TARGET_OBJECTS:runtime_marketplace_reading_test_hooks> $<TARGET_OBJECTS:runtime_identity>
    $<TARGET_OBJECTS:runtime_fetch_test_hooks> $<TARGET_OBJECTS:runtime_secret_store>)
target_compile_definitions(marketplace_build_test PRIVATE
    RUNTIME_MARKETPLACE_SCHEMA_PATH="${PROJECT_SOURCE_DIR}/runtime/schema/marketplace.schema.json"
    RUNTIME_MARKETPLACE_COPY_SCHEMA_PATH="${PROJECT_SOURCE_DIR}/runtime/schema/marketplace-copy.schema.json")
if(WIN32)
    target_link_libraries(marketplace_build_test PRIVATE Ws2_32)
endif()

runtime_test(marketplace_sources_test TEST_HOOKS http_fixture.c $<TARGET_OBJECTS:runtime_marketplace_reading_test_hooks>
    $<TARGET_OBJECTS:runtime_marketplace_build> $<TARGET_OBJECTS:runtime_identity>
    $<TARGET_OBJECTS:runtime_fetch_test_hooks> $<TARGET_OBJECTS:runtime_secret_store>)
if(WIN32)
    target_link_libraries(marketplace_sources_test PRIVATE Ws2_32)
endif()

runtime_test(marketplace_memory_test TEST_HOOKS $<TARGET_OBJECTS:runtime_marketplace_reading_test_hooks>
    $<TARGET_OBJECTS:runtime_marketplace_build> $<TARGET_OBJECTS:runtime_identity>
    $<TARGET_OBJECTS:runtime_fetch_test_hooks> $<TARGET_OBJECTS:runtime_secret_store>)
if(WIN32)
    target_link_libraries(marketplace_memory_test PRIVATE Ws2_32)
endif()

set(SPISOR_MARKETPLACE_TEMPLATES_PATH "" CACHE PATH "Folder holding the six marketplace-template-<host> checkouts; the test skips when empty")
runtime_test(marketplace_templates_test $<TARGET_OBJECTS:runtime_secret_store>)
target_compile_definitions(marketplace_templates_test PRIVATE SPISOR_MARKETPLACE_TEMPLATES_PATH="${SPISOR_MARKETPLACE_TEMPLATES_PATH}")

runtime_test(fetch_network_test $<TARGET_OBJECTS:runtime_fetch> $<TARGET_OBJECTS:runtime_secret_store>)
set_tests_properties(fetch_network_test PROPERTIES LABELS network)

set(runtime_catalog_fixture_definitions RUNTIME_CATALOG_FIXTURES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/catalog"
    RUNTIME_CATALOG_SCHEMA_PATH="${PROJECT_SOURCE_DIR}/runtime/schema/catalog.schema.json")
foreach(name catalog_test catalog_sources_test catalog_resolve_test)
    runtime_test(${name} $<TARGET_OBJECTS:runtime_catalog> $<TARGET_OBJECTS:runtime_catalog_refresh>
        $<TARGET_OBJECTS:runtime_fetch> $<TARGET_OBJECTS:runtime_secret_store>)
    target_compile_definitions(${name} PRIVATE ${runtime_catalog_fixture_definitions})
endforeach()

runtime_test(catalog_check_test TEST_HOOKS http_fixture.c $<TARGET_OBJECTS:runtime_catalog>
    $<TARGET_OBJECTS:runtime_catalog_refresh_test_hooks> $<TARGET_OBJECTS:runtime_fetch_test_hooks>
    $<TARGET_OBJECTS:runtime_secret_store>)
if(WIN32)
    target_link_libraries(catalog_check_test PRIVATE Ws2_32)
endif()

runtime_test(cache_test $<TARGET_OBJECTS:runtime_cache> $<TARGET_OBJECTS:runtime_catalog> $<TARGET_OBJECTS:runtime_catalog_refresh>
    $<TARGET_OBJECTS:runtime_fetch> $<TARGET_OBJECTS:runtime_secret_store>)

runtime_test(cache_deploy_test $<TARGET_OBJECTS:runtime_cache_test_hooks> $<TARGET_OBJECTS:runtime_catalog>
    $<TARGET_OBJECTS:runtime_catalog_refresh> $<TARGET_OBJECTS:runtime_fetch> $<TARGET_OBJECTS:runtime_secret_store>)


set(runtime_processes_test_objects $<TARGET_OBJECTS:runtime_processes> $<TARGET_OBJECTS:runtime_cache>
    $<TARGET_OBJECTS:runtime_catalog> $<TARGET_OBJECTS:runtime_catalog_refresh> $<TARGET_OBJECTS:runtime_fetch>
    $<TARGET_OBJECTS:runtime_secret_store>)
set(runtime_hosts_test_objects $<TARGET_OBJECTS:runtime_hosts> ${runtime_processes_test_objects}
    $<TARGET_OBJECTS:runtime_change_reversal> $<TARGET_OBJECTS:runtime_commands>)
foreach(name loader_test native_host_test entry_template_test detect_test lists_test)
    runtime_test(${name} ${runtime_hosts_test_objects})
    target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR}/src)
endforeach()

target_compile_definitions(native_host_test PRIVATE RUNTIME_CONTENT_PATH="${PROJECT_SOURCE_DIR}/CONTENT.md")

add_executable(node_probe node_probe.c)
spisor_strict_warnings(node_probe)

# What a test ends a process it only knows the id of by, so that an id given on to another program ends nothing.
set(known_process_sources known_process.c)

set(runtime_install_by_id_objects $<TARGET_OBJECTS:runtime_install_by_id> $<TARGET_OBJECTS:runtime_identity>)
set(runtime_install_test_objects $<TARGET_OBJECTS:runtime_install_test_hooks> $<TARGET_OBJECTS:runtime_updates>
    $<TARGET_OBJECTS:runtime_hosts_definition> $<TARGET_OBJECTS:runtime_processes_definition>
    ${runtime_install_by_id_objects} ${runtime_hosts_test_objects})

add_executable(background_fixture background_fixture.c ${runtime_install_test_objects}
    $<TARGET_OBJECTS:runtime_path_entry_test_hooks>)
target_link_libraries(background_fixture PRIVATE runtime_objects spisor_allocator ${runtime_secret_store_libraries}
    ${runtime_path_entry_libraries} ${runtime_loopback_port_libraries})
runtime_link_naula(background_fixture)
target_include_directories(background_fixture PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
spisor_strict_warnings(background_fixture)

runtime_test(process_identity_test ${known_process_sources} ${runtime_install_test_objects})
target_compile_definitions(process_identity_test PRIVATE
    RUNTIME_BACKGROUND_FIXTURE_PATH="$<TARGET_FILE:background_fixture>")
add_dependencies(process_identity_test background_fixture)
runtime_test(processes_test ${known_process_sources} ${runtime_install_test_objects})
target_compile_definitions(processes_test PRIVATE RUNTIME_BACKGROUND_FIXTURE_PATH="$<TARGET_FILE:background_fixture>")
add_dependencies(processes_test background_fixture)
if(NOT WIN32)
    runtime_test(reaped_child_test ${runtime_install_test_objects})
    target_link_libraries(processes_test PRIVATE Threads::Threads)
endif()

runtime_test(processes_ready_test ${runtime_install_test_objects})
runtime_test(record_head_test ${runtime_install_test_objects})
runtime_test(session_entry_test ${runtime_install_test_objects})
runtime_test(session_repairs_test ${runtime_install_test_objects})
runtime_test(scope_threads_test $<TARGET_OBJECTS:runtime_standard> $<TARGET_OBJECTS:runtime_text> ${runtime_install_test_objects})
target_link_libraries(scope_threads_test PRIVATE weivel_standard)

add_executable(action_fixture action_fixture.c ${PROJECT_SOURCE_DIR}/runtime/src/process_alive.c)
target_include_directories(action_fixture PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src ${PROJECT_SOURCE_DIR}/src)
if(UNIX)
    target_link_libraries(action_fixture PRIVATE m Threads::Threads)
endif()
spisor_strict_warnings(action_fixture)
runtime_test(child_start_test ${known_process_sources} ${runtime_install_test_objects})
target_compile_definitions(child_start_test PRIVATE RUNTIME_ACTION_FIXTURE_PATH="$<TARGET_FILE:action_fixture>")
add_dependencies(child_start_test action_fixture)
runtime_test_with_allocator(out_of_memory_child_start_test spisor_allocator_counting IN_PARTS 7
    ${runtime_install_test_objects})
target_compile_definitions(out_of_memory_child_start_test PRIVATE
    RUNTIME_ACTION_FIXTURE_PATH="$<TARGET_FILE:action_fixture>")
add_dependencies(out_of_memory_child_start_test action_fixture)
# A test serving byId over the loopback fake needs plain http, which only the fetch test hooks allow.
set(runtime_install_plain_http_test_objects ${runtime_install_test_objects})
list(TRANSFORM runtime_install_plain_http_test_objects REPLACE "runtime_fetch>$" "runtime_fetch_test_hooks>")
# ui's session reads a host's layers, so every test of the ui definition links what those reads stand on.
set(runtime_ui_test_objects $<TARGET_OBJECTS:runtime_ui> ${runtime_install_plain_http_test_objects})
foreach(name ui_navigation_test ui_settings_view_test ui_render_test ui_action_test)
    runtime_test(${name} TEST_HOOKS ${runtime_ui_test_objects})
    target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR}/src)
    target_compile_definitions(${name} PRIVATE RUNTIME_UI_FIXTURES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/ui")
endforeach()

runtime_test(ui_component_enum_test TEST_HOOKS ${runtime_ui_test_objects})
target_compile_definitions(ui_component_enum_test PRIVATE
    RUNTIME_UI_HEADER_PATH="${PROJECT_SOURCE_DIR}/include/runtime/ui.h")

runtime_test(ui_session_test TEST_HOOKS ${runtime_ui_test_objects})
target_link_libraries(ui_session_test PRIVATE runtime_testing_objects)
runtime_test(install_plugins_test TEST_HOOKS ${runtime_ui_test_objects})
if(WIN32)
    add_dependencies(install_plugins_test runtime_launcher)
endif()
set(own_settings_test_objects ${runtime_ui_test_objects})
list(TRANSFORM own_settings_test_objects REPLACE "runtime_change_reversal>$" "runtime_change_reversal_test_hooks>")
runtime_test(own_settings_test TEST_HOOKS ${own_settings_test_objects})
set_tests_properties(own_settings_test PROPERTIES TIMEOUT 900)
runtime_test_with_allocator(out_of_memory_ui_session_test spisor_allocator_counting TEST_HOOKS
    ${runtime_ui_test_objects})
target_link_libraries(out_of_memory_ui_session_test PRIVATE runtime_testing_objects)
set_tests_properties(out_of_memory_ui_session_test PROPERTIES TIMEOUT 1800)

set(runtime_pages_test_objects $<TARGET_OBJECTS:runtime_pages> ${runtime_ui_test_objects})
set(runtime_pages_fake_store_test_objects ${runtime_pages_test_objects})
list(FILTER runtime_pages_fake_store_test_objects EXCLUDE REGEX "runtime_secret_store>$")
runtime_test(pages_settings_test TEST_HOOKS fake_secret_backend.c ${runtime_pages_fake_store_test_objects})
target_link_libraries(pages_settings_test PRIVATE runtime_testing_objects)
runtime_test_with_allocator(out_of_memory_pages_test spisor_allocator_counting TEST_HOOKS ${runtime_pages_test_objects})
target_link_libraries(out_of_memory_pages_test PRIVATE runtime_testing_objects)
add_test(NAME out_of_memory_pages_sticky_test COMMAND out_of_memory_pages_test sticky)
set_tests_properties(out_of_memory_pages_test out_of_memory_pages_sticky_test PROPERTIES TIMEOUT 1800)
foreach(name pages_test pages_take_test)
    runtime_test(${name} TEST_HOOKS ${known_process_sources} ${runtime_pages_test_objects})
    target_compile_definitions(${name} PRIVATE RUNTIME_ACTION_FIXTURE_PATH="$<TARGET_FILE:action_fixture>")
    add_dependencies(${name} action_fixture)
endforeach()
# Another library answers `terminal.pages.0` and nothing here is built with it, so only a build told where it stands has
# the test that sees the pages in a terminal.
set(SPISOR_TERMINAL_LIBRARY "" CACHE FILEPATH "The library answering terminal.pages.0, for pages_terminal_test")
if(SPISOR_TERMINAL_LIBRARY)
    runtime_test(pages_terminal_test TEST_HOOKS ${known_process_sources} ${runtime_pages_test_objects})
    target_compile_definitions(pages_terminal_test PRIVATE RUNTIME_ACTION_FIXTURE_PATH="$<TARGET_FILE:action_fixture>"
        TERMINAL_LIBRARY_PATH="${SPISOR_TERMINAL_LIBRARY}")
    target_link_libraries(pages_terminal_test PRIVATE ${CMAKE_DL_LIBS})
    add_dependencies(pages_terminal_test action_fixture)
endif()

foreach(name updates_test boot_hint_test host_advice_test boot_unlistable_test hosts_start_test hosts_layer_start_test)
    runtime_test(${name} TEST_HOOKS ${runtime_install_plain_http_test_objects})
endforeach()
runtime_test(runtime_testing_test TEST_HOOKS ${runtime_install_plain_http_test_objects})
target_link_libraries(runtime_testing_test PRIVATE runtime_testing_objects)
runtime_test(runtime_testing_places_snapshot_test TEST_HOOKS ${runtime_install_plain_http_test_objects})
target_link_libraries(runtime_testing_places_snapshot_test PRIVATE runtime_testing_objects)
runtime_test_with_allocator(runtime_testing_out_of_memory_test spisor_allocator_counting TEST_HOOKS
    ${runtime_install_plain_http_test_objects})
target_link_libraries(runtime_testing_out_of_memory_test PRIVATE runtime_testing_objects)
set_tests_properties(runtime_testing_out_of_memory_test PROPERTIES TIMEOUT 1800)
set(runtime_standard_host_test_objects $<TARGET_OBJECTS:runtime_standard_host> $<TARGET_OBJECTS:runtime_standard> $<TARGET_OBJECTS:runtime_text>
    $<TARGET_OBJECTS:runtime_ui> ${runtime_install_plain_http_test_objects})
runtime_test(standard_host_test TEST_HOOKS ${runtime_standard_host_test_objects})
target_link_libraries(standard_host_test PRIVATE weivel_standard runtime_testing_objects)
set(runtime_awaited_check_test_objects ${runtime_standard_host_test_objects})
list(TRANSFORM runtime_awaited_check_test_objects REPLACE "runtime_standard_host>$" "runtime_standard_host_test_hooks>")
runtime_test_with_allocator(out_of_memory_host_test spisor_allocator_counting TEST_HOOKS IN_PARTS 4
    ${runtime_awaited_check_test_objects})
target_link_libraries(out_of_memory_host_test PRIVATE weivel_standard runtime_testing_objects)
spisor_add_failure_parts(out_of_memory_host_crossing_test out_of_memory_host_test 8 crossing)
add_test(NAME out_of_memory_host_secret_test COMMAND out_of_memory_host_test secret)
set_tests_properties(out_of_memory_host_secret_test PROPERTIES TIMEOUT 1800)
runtime_test(session_standing_test TEST_HOOKS ${runtime_standard_host_test_objects})
target_link_libraries(session_standing_test PRIVATE weivel_standard runtime_testing_objects)
runtime_test(session_list_test TEST_HOOKS ${runtime_standard_host_test_objects})
target_link_libraries(session_list_test PRIVATE weivel_standard runtime_testing_objects)
runtime_test(host_progress_test TEST_HOOKS ${runtime_awaited_check_test_objects})
target_link_libraries(host_progress_test PRIVATE weivel_standard runtime_testing_objects)
target_compile_definitions(host_progress_test PRIVATE
    RUNTIME_BACKGROUND_FIXTURE_PATH="$<TARGET_FILE:background_fixture>")
add_dependencies(host_progress_test background_fixture)
# Its blocking tick checks an https source on the loopback fixture through the catalog's request redirect, a test hook.
set(runtime_host_tick_threads_test_objects ${runtime_standard_host_test_objects})
list(TRANSFORM runtime_host_tick_threads_test_objects REPLACE "runtime_catalog_refresh>$"
    "runtime_catalog_refresh_test_hooks>")
runtime_test(host_tick_threads_test TEST_HOOKS http_fixture.c ${runtime_host_tick_threads_test_objects})
target_link_libraries(host_tick_threads_test PRIVATE weivel_standard runtime_testing_objects)
if(WIN32)
    target_link_libraries(host_tick_threads_test PRIVATE Ws2_32)
endif()
foreach(name install_test install_warnings_test install_methods_test install_entries_test install_applications_test
        install_switch_test install_finish_test hosts_test)
    runtime_test(${name} ${runtime_install_test_objects})
    target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR}/src)
    if(WIN32)
        add_dependencies(${name} runtime_launcher)
    endif()
endforeach()
add_executable(register_probe register_probe.c)
spisor_strict_warnings(register_probe)
if(WIN32)
    target_compile_definitions(register_probe PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
target_compile_definitions(install_finish_test PRIVATE REGISTER_PROBE_PATH="$<TARGET_FILE:register_probe>"
    INSTALL_FINISH_TEST_PATH="$<TARGET_FILE:install_finish_test>")
add_dependencies(install_finish_test register_probe)
if(WIN32)
    target_compile_definitions(install_finish_test PRIVATE RUNTIME_LAUNCHER_PATH="$<TARGET_FILE:runtime_launcher>")
endif()
# They acquire a Node pinned at a file url, which install takes only while a test lets the transport take plain http.
foreach(name cache_locate_test cache_id_key_test)
    runtime_test(${name} TEST_HOOKS ${runtime_install_test_objects})
endforeach()
runtime_test(front_door_window_test ${runtime_install_test_objects})
foreach(name install_runtime_test install_ecosystem_test)
    runtime_test(${name} TEST_HOOKS ${runtime_install_test_objects})
    target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR}/src)
    if(WIN32)
        add_dependencies(${name} runtime_launcher)
    endif()
endforeach()
if(WIN32)
    add_dependencies(hosts_test runtime_launcher)
endif()
runtime_test(install_by_id_test TEST_HOOKS http_fixture.c fake_forge.c ${runtime_install_plain_http_test_objects})
target_include_directories(install_by_id_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
if(WIN32)
    target_link_libraries(install_by_id_test PRIVATE Ws2_32)
    add_dependencies(install_by_id_test runtime_launcher)
endif()
# It serves an https source from the loopback fixture through the catalog's request redirect, a test hook.
set(runtime_failing_server_test_objects ${runtime_install_plain_http_test_objects})
list(TRANSFORM runtime_failing_server_test_objects REPLACE "runtime_catalog_refresh>$"
    "runtime_catalog_refresh_test_hooks>")
runtime_test(failing_server_test TEST_HOOKS http_fixture.c ${runtime_failing_server_test_objects})
target_include_directories(failing_server_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
if(WIN32)
    target_link_libraries(failing_server_test PRIVATE Ws2_32)
    add_dependencies(failing_server_test runtime_launcher)
endif()
target_compile_definitions(install_runtime_test PRIVATE RUNTIME_NODE_PROBE_PATH="$<TARGET_FILE:node_probe>")
add_dependencies(install_runtime_test node_probe)

runtime_test(host_removal_test ${runtime_install_test_objects})

add_executable(settings_lock_test settings_lock_test.c $<TARGET_OBJECTS:runtime_secret_store>
    $<TARGET_OBJECTS:runtime_path_entry_test_hooks>)
target_link_libraries(settings_lock_test PRIVATE runtime_objects_config_test_hooks spisor_allocator ${runtime_secret_store_libraries}
    ${runtime_path_entry_libraries} ${runtime_loopback_port_libraries})
if(NOT WIN32)
    target_link_libraries(settings_lock_test PRIVATE Threads::Threads)
endif()
target_link_libraries(settings_lock_test PRIVATE spisor_vector_reader)
runtime_link_naula(settings_lock_test)
target_include_directories(settings_lock_test PRIVATE ${PROJECT_SOURCE_DIR}/test ${PROJECT_SOURCE_DIR}/src)
spisor_strict_warnings(settings_lock_test)
target_compile_definitions(settings_lock_test PRIVATE RUNTIME_SCRATCH_PATH="${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME settings_lock_test COMMAND settings_lock_test)

set(runtime_marketplace_test_objects $<TARGET_OBJECTS:runtime_marketplace_build> $<TARGET_OBJECTS:runtime_marketplace_reading>)
set(runtime_definition_test_objects ${runtime_marketplace_test_objects} ${runtime_install_test_objects})
# Its catalog check of a remote index reaches a local file through the catalog's request redirect, a test hook.
set(runtime_out_of_memory_test_objects ${runtime_install_plain_http_test_objects})
list(TRANSFORM runtime_out_of_memory_test_objects REPLACE "runtime_catalog_refresh>$"
    "runtime_catalog_refresh_test_hooks>")
runtime_test_with_allocator(out_of_memory_test spisor_allocator_counting TEST_HOOKS http_fixture.c fake_forge.c
    ${runtime_marketplace_test_objects} ${runtime_out_of_memory_test_objects})
if(WIN32)
    target_link_libraries(out_of_memory_test PRIVATE Ws2_32)
endif()
target_include_directories(out_of_memory_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_tests_properties(out_of_memory_test PROPERTIES TIMEOUT 1800)
add_test(NAME out_of_memory_commands_test COMMAND out_of_memory_test commands)
set_tests_properties(out_of_memory_commands_test PROPERTIES TIMEOUT 1800)
add_test(NAME out_of_memory_cache_test COMMAND out_of_memory_test cache)
add_test(NAME out_of_memory_install_test COMMAND out_of_memory_test install)
set_tests_properties(out_of_memory_install_test PROPERTIES TIMEOUT 1800)
set_tests_properties(out_of_memory_cache_test PROPERTIES TIMEOUT 1800)
if(WIN32)
    add_dependencies(out_of_memory_test runtime_launcher)
endif()

runtime_test_with_allocator(out_of_memory_ecosystem_test spisor_allocator_counting IN_PARTS 2
    ${runtime_install_test_objects})
target_compile_definitions(out_of_memory_ecosystem_test PRIVATE REGISTER_PROBE_PATH="$<TARGET_FILE:register_probe>")
add_dependencies(out_of_memory_ecosystem_test register_probe)
target_include_directories(out_of_memory_ecosystem_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
spisor_add_failure_parts(out_of_memory_finish_test out_of_memory_ecosystem_test 2 finish)
spisor_add_failure_parts(out_of_memory_native_host_test out_of_memory_ecosystem_test 2 native)
foreach(name ecosystem finish native_host)
    set_tests_properties(out_of_memory_${name}_test_1_of_2 out_of_memory_${name}_test_2_of_2 PROPERTIES TIMEOUT 3000)
endforeach()
if(WIN32)
    add_dependencies(out_of_memory_ecosystem_test runtime_launcher)
endif()

runtime_test_with_allocator(out_of_memory_own_settings_test spisor_allocator_counting
    ${runtime_install_test_objects})
target_include_directories(out_of_memory_own_settings_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_tests_properties(out_of_memory_own_settings_test PROPERTIES TIMEOUT 1800)

runtime_test_with_allocator(out_of_memory_install_plugins_test spisor_allocator_counting IN_PARTS 2
    ${runtime_install_test_objects})
target_include_directories(out_of_memory_install_plugins_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
if(WIN32)
    add_dependencies(out_of_memory_install_plugins_test runtime_launcher)
endif()

runtime_test_with_allocator(out_of_memory_install_operations_test spisor_allocator_counting TEST_HOOKS IN_PARTS 12
    ${known_process_sources}
    ${runtime_install_test_objects})
target_include_directories(out_of_memory_install_operations_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_compile_definitions(out_of_memory_install_operations_test PRIVATE
    RUNTIME_NODE_PROBE_PATH="$<TARGET_FILE:node_probe>"
    RUNTIME_BACKGROUND_FIXTURE_PATH="$<TARGET_FILE:background_fixture>")
add_dependencies(out_of_memory_install_operations_test node_probe background_fixture)
if(WIN32)
    add_dependencies(out_of_memory_install_operations_test runtime_launcher)
endif()

runtime_test_with_allocator(out_of_memory_ui_test spisor_allocator_counting TEST_HOOKS ${runtime_ui_test_objects})

runtime_test_with_allocator(json_hooks_race_test spisor_allocator_counting ${runtime_definition_test_objects})
target_include_directories(json_hooks_race_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
if(NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(json_hooks_race_test PRIVATE Threads::Threads)
endif()

string(JOIN [[", "]] runtime_definition_symbol_list ${runtime_definition_symbols})
string(JOIN [[", "]] runtime_definition_body_list ${runtime_definition_bodies})
string(JOIN [[", "]] runtime_definition_getter_list ${runtime_definition_getters})
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/generated/definition_symbols.h
    CONTENT [[#define RUNTIME_DEFINITION_SYMBOLS "@runtime_definition_symbol_list@"
#define RUNTIME_DEFINITION_HEADER_COUNT @runtime_definition_header_count@
#define RUNTIME_DEFINITION_GETTER_HEADER_COUNT @runtime_definition_getter_header_count@
#define RUNTIME_DEFINITION_BODIES "@runtime_definition_body_list@"
#define RUNTIME_DEFINITION_GETTERS "@runtime_definition_getter_list@"
]])
add_executable(definition_exports_test definition_exports_test.c)
target_include_directories(definition_exports_test PRIVATE ${PROJECT_SOURCE_DIR}/test ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_compile_definitions(definition_exports_test PRIVATE RUNTIME_LIBRARY_PATH="$<TARGET_FILE:runtime>")
target_link_libraries(definition_exports_test PRIVATE ${CMAKE_DL_LIBS})
add_dependencies(definition_exports_test runtime)
spisor_strict_warnings(definition_exports_test)
add_test(NAME definition_exports_test COMMAND definition_exports_test)

add_executable(declaration_test declaration_test.c)
target_include_directories(declaration_test PRIVATE ${PROJECT_SOURCE_DIR}/test ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_compile_definitions(declaration_test PRIVATE
    RUNTIME_DECLARATION_PATH="${PROJECT_SOURCE_DIR}/runtime/library.json"
    RUNTIME_RECORD_PATH="${PROJECT_SOURCE_DIR}/runtime/recorded.contracts")
target_link_libraries(declaration_test PRIVATE weivel_standard)
spisor_strict_warnings(declaration_test)
add_test(NAME declaration_test COMMAND declaration_test)

add_executable(weivel_host_load_test weivel_host_load_test.c)
target_include_directories(weivel_host_load_test PRIVATE ${PROJECT_SOURCE_DIR}/test ${PROJECT_SOURCE_DIR}/include)
target_compile_definitions(weivel_host_load_test PRIVATE
    RUNTIME_DECLARATION_PATH="${PROJECT_SOURCE_DIR}/runtime/library.json"
    RUNTIME_LIBRARY_PATH="$<TARGET_FILE:runtime>" WEIVEL_CORE_PATH="$<TARGET_FILE:weivel_core_shared>")
target_link_libraries(weivel_host_load_test PRIVATE weivel_c_standard)
add_dependencies(weivel_host_load_test runtime weivel_core_shared)
spisor_strict_warnings(weivel_host_load_test)
add_test(NAME weivel_host_load_test COMMAND weivel_host_load_test)

spisor_add_described_checks(LIBRARY runtime DECLARATION ${PROJECT_SOURCE_DIR}/runtime/library.json)
spisor_add_described_checks(LIBRARY runtime_testing DECLARATION ${PROJECT_SOURCE_DIR}/runtime/testing/library.json)

# user_home.c is compiled in so a case's NO_COLOR is decided by the one rule C's own starts follow, never a copy of it.
add_executable(parity_test parity_test.c parity_files.c parity_json.c ${PROJECT_SOURCE_DIR}/runtime/src/user_home.c)
target_include_directories(parity_test PRIVATE ${PROJECT_SOURCE_DIR}/test ${PROJECT_SOURCE_DIR}/src
    ${PROJECT_SOURCE_DIR}/runtime/src)
target_compile_definitions(parity_test PRIVATE RUNTIME_LIBRARY_PATH="$<TARGET_FILE:runtime>"
    PARITY_PATH="${PROJECT_SOURCE_DIR}/parity" PARITY_WORK_PATH="${CMAKE_CURRENT_BINARY_DIR}/parity-work")
target_link_libraries(parity_test PRIVATE spisor_vector_reader spisor_library spisor_allocator naula ${CMAKE_DL_LIBS})
add_dependencies(parity_test runtime)
spisor_strict_warnings(parity_test)
add_test(NAME parity_test COMMAND parity_test)

file(READ ${PROJECT_SOURCE_DIR}/runtime/library.json runtime_declaration)
if(MSVC)
    set(runtime_export_lister ${CMAKE_LINKER})
    set(runtime_export_format pe)
elseif(APPLE)
    set(runtime_export_lister ${CMAKE_NM})
    set(runtime_export_format macho)
else()
    set(runtime_export_lister ${CMAKE_NM})
    set(runtime_export_format elf)
endif()
string(JOIN "," runtime_expected_exports ${runtime_exported_symbols})
add_test(NAME runtime_exports_only_definitions_test
    COMMAND ${CMAKE_COMMAND} -DLIBRARY=$<TARGET_FILE:runtime> -DLISTER=${runtime_export_lister}
        -DFORMAT=${runtime_export_format} -DEXPECTED=${runtime_expected_exports}
        -P ${PROJECT_SOURCE_DIR}/cmake/exports_check.cmake)

runtime_test_with_allocator(environment_check_test spisor_allocator_counting ${runtime_install_test_objects})
target_include_directories(environment_check_test PRIVATE ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/runtime/src)
