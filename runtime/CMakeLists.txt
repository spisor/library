set(runtime_objects_sources src/segment.c src/paths.c src/merge.c src/config.c src/remembered_settings.c src/log.c src/places.c src/user_home.c
    src/secret_file.c src/secrets.c src/directory_tree.c src/registry.c src/registered_host.c
    src/change_kinds.c src/path_comparison.c src/same_place.c
    src/changes.c src/changes_refusal.c src/entry_places.c src/abandoned_writes.c src/kept_beside.c src/process_alive.c
    src/hosts_lock.c src/hosts_lock_wait.c src/lock_wait.c src/lock_file_removal.c src/process_name.c src/install.c
    src/json_span.c src/json_with_comments.c src/json_style.c src/json_edit.c src/json_reread.c src/json_key_change.c
    src/sha256_file.c src/file_stream.c src/identity_id.c src/install_warnings.c src/import_name.c src/json_service.c src/catalog_answer.c src/marketplace_check.c
    src/definition_support.c src/answer_storage.c src/paths_definition.c src/places_definition.c
    src/secrets_definition.c src/config_conversion.c src/setting_value.c src/config_definition.c src/settings_definition.c
    src/log_definition.c src/registry_definition.c src/catalog_time.c src/file_times.c src/thread.c src/atomic.c
    src/action_declaration.c src/action_inputs.c src/held_secrets.c src/secret_pipe.c src/scope_manifest.c src/random_value.c
    src/network_entry.c src/url_fault.c src/access_note.c src/text_append.c src/kept_format.c)
if(WIN32)
    set(runtime_random_libraries Bcrypt)
else()
    set(runtime_random_libraries "")
endif()
add_library(runtime_objects OBJECT ${runtime_objects_sources})
target_include_directories(runtime_objects PUBLIC src)
target_include_directories(runtime_objects PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_include_directories(runtime_objects PUBLIC $<TARGET_PROPERTY:naula,INTERFACE_INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:download,INTERFACE_INCLUDE_DIRECTORIES>)
target_link_libraries(runtime_objects PUBLIC spisor_library ${runtime_random_libraries})
set_target_properties(runtime_objects PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(runtime_objects)
if(NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(runtime_objects PUBLIC Threads::Threads)
endif()

add_library(runtime_objects_config_test_hooks OBJECT ${runtime_objects_sources})
target_include_directories(runtime_objects_config_test_hooks PUBLIC src)
target_include_directories(runtime_objects_config_test_hooks PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_include_directories(runtime_objects_config_test_hooks PUBLIC
    $<TARGET_PROPERTY:naula,INTERFACE_INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:download,INTERFACE_INCLUDE_DIRECTORIES>)
target_link_libraries(runtime_objects_config_test_hooks PUBLIC spisor_library ${runtime_random_libraries})
target_compile_definitions(runtime_objects_config_test_hooks PRIVATE SPISOR_CONFIG_TEST_HOOKS)
spisor_strict_warnings(runtime_objects_config_test_hooks)
set_target_properties(runtime_objects_config_test_hooks PROPERTIES SPISOR_TEST_ONLY TRUE)

set(runtime_change_reversal_sources src/change_reversal.c src/changes_definition.c src/changes_settle.c
    src/entry_leftovers.c)
add_library(runtime_change_reversal OBJECT ${runtime_change_reversal_sources})
target_link_libraries(runtime_change_reversal PUBLIC runtime_objects)
target_include_directories(runtime_change_reversal PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_target_properties(runtime_change_reversal PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(runtime_change_reversal)

add_library(runtime_change_reversal_test_hooks OBJECT ${runtime_change_reversal_sources})
target_link_libraries(runtime_change_reversal_test_hooks PUBLIC runtime_objects)
target_include_directories(runtime_change_reversal_test_hooks PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_compile_definitions(runtime_change_reversal_test_hooks PRIVATE SPISOR_CHANGES_TEST_HOOKS)
spisor_strict_warnings(runtime_change_reversal_test_hooks)
set_target_properties(runtime_change_reversal_test_hooks PROPERTIES SPISOR_TEST_ONLY TRUE)

add_library(runtime_commands OBJECT src/commands.c src/commands_definition.c)
target_link_libraries(runtime_commands PUBLIC runtime_change_reversal)
target_include_directories(runtime_commands PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_target_properties(runtime_commands PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(runtime_commands)

if(WIN32)
    set(runtime_path_entry_source src/path_entry_windows.c)
    set(runtime_path_entry_test_source src/path_entry_windows.c)
    set(runtime_path_entry_libraries Advapi32 User32)
    set(runtime_loopback_port_libraries Ws2_32)
else()
    set(runtime_path_entry_source src/path_entry_posix.c)
    set(runtime_path_entry_test_source src/path_entry_posix.c)
    set(runtime_path_entry_libraries "")
    set(runtime_loopback_port_libraries "")
endif()
add_library(runtime_path_entry OBJECT ${runtime_path_entry_source})
target_include_directories(runtime_path_entry PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(runtime_path_entry PUBLIC runtime_objects)
set_target_properties(runtime_path_entry PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(runtime_path_entry)

add_library(runtime_path_entry_test_hooks OBJECT ${runtime_path_entry_test_source})
target_include_directories(runtime_path_entry_test_hooks PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(runtime_path_entry_test_hooks PUBLIC runtime_objects)
target_compile_definitions(runtime_path_entry_test_hooks PRIVATE SPISOR_PATH_ENTRY_TEST_HOOKS)
spisor_strict_warnings(runtime_path_entry_test_hooks)
set_target_properties(runtime_path_entry_test_hooks PROPERTIES SPISOR_TEST_ONLY TRUE)

if(WIN32)
    set(runtime_secret_store_source src/secret_windows.c)
    set(runtime_secret_store_libraries Advapi32)
elseif(APPLE)
    set(runtime_secret_store_source src/secret_macos.c)
    set(runtime_secret_store_libraries "-framework Security" "-framework CoreFoundation")
else()
    set(runtime_secret_store_source src/secret_linux.c)
    set(runtime_secret_store_libraries ${CMAKE_DL_LIBS})
endif()
add_library(runtime_secret_store OBJECT ${runtime_secret_store_source})
target_include_directories(runtime_secret_store PRIVATE ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/include)
target_include_directories(runtime_secret_store PUBLIC src)
set_target_properties(runtime_secret_store PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(runtime_secret_store)

if(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_library(runtime_secret_store_test_hooks OBJECT ${runtime_secret_store_source})
    target_include_directories(runtime_secret_store_test_hooks PRIVATE ${PROJECT_SOURCE_DIR}/src
        ${PROJECT_SOURCE_DIR}/include)
    target_include_directories(runtime_secret_store_test_hooks PUBLIC src)
    target_compile_definitions(runtime_secret_store_test_hooks PRIVATE SPISOR_SECRET_TEST_HOOKS)
    spisor_strict_warnings(runtime_secret_store_test_hooks)
    set_target_properties(runtime_secret_store_test_hooks PROPERTIES SPISOR_TEST_ONLY TRUE)
endif()

set(runtime_fetch_sources src/fetch.c src/fetch_file.c src/fetch_many.c src/fetch_repeat.c)
add_library(runtime_fetch OBJECT ${runtime_fetch_sources})
target_include_directories(runtime_fetch PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(runtime_fetch PUBLIC runtime_objects)
set_target_properties(runtime_fetch PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(runtime_fetch)

add_library(runtime_fetch_test_hooks OBJECT ${runtime_fetch_sources})
target_include_directories(runtime_fetch_test_hooks PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(runtime_fetch_test_hooks PUBLIC runtime_objects)
target_compile_definitions(runtime_fetch_test_hooks PRIVATE SPISOR_FETCH_TEST_HOOKS)
spisor_strict_warnings(runtime_fetch_test_hooks)
set_target_properties(runtime_fetch_test_hooks PROPERTIES SPISOR_TEST_ONLY TRUE)

# Every binary carrying runtime's objects links one of naula's two builds, naula_test_hooks (with download_test_hooks)
# when it is given TEST_HOOKS; the binary's allocator answers naula's allocations, so an out-of-memory test counts them
# too. download keeps its own allocator.
function(runtime_link_naula target)
    cmake_parse_arguments(PARSE_ARGV 1 NAULA "TEST_HOOKS" "" "")
    if(NAULA_TEST_HOOKS)
        target_link_libraries(${target} PRIVATE naula_test_hooks)
    else()
        target_link_libraries(${target} PRIVATE naula)
    endif()
endfunction()

add_library(runtime_identity OBJECT src/identity_naula.c src/identity_definition.c)
target_link_libraries(runtime_identity PUBLIC runtime_objects)
target_include_directories(runtime_identity PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_target_properties(runtime_identity PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(runtime_identity)

set(runtime_catalog_sources src/catalog.c src/catalog_check.c src/catalog_definition.c src/catalog_patterns.c src/catalog_schema.c src/catalog_fold.c
    src/catalog_fold_table.c src/catalog_sources.c src/catalog_path.c src/catalog_read.c src/catalog_listed_source.c
    src/catalog_resolve.c src/catalog_semver.c src/catalog_source.c src/catalog_state.c
    src/catalog_url.c src/catalog_url_host.c)
add_library(runtime_install_by_id OBJECT src/install_by_id.c)
target_link_libraries(runtime_install_by_id PUBLIC runtime_objects)
target_include_directories(runtime_install_by_id PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_target_properties(runtime_install_by_id PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(runtime_install_by_id)

add_library(runtime_marketplace_build OBJECT src/marketplace_build.c)
target_include_directories(runtime_marketplace_build PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(runtime_marketplace_build PUBLIC runtime_objects)
set_target_properties(runtime_marketplace_build PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(runtime_marketplace_build)

add_library(runtime_marketplace_reading OBJECT src/marketplace_sources.c src/marketplace_read.c src/marketplace_name_lookup.c src/marketplace_memory.c
    src/marketplace_definition.c)
target_link_libraries(runtime_marketplace_reading PUBLIC runtime_objects)
target_include_directories(runtime_marketplace_reading PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_target_properties(runtime_marketplace_reading PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(runtime_marketplace_reading)

add_library(runtime_marketplace_reading_test_hooks OBJECT src/marketplace_sources.c src/marketplace_read.c src/marketplace_name_lookup.c src/marketplace_memory.c
    src/marketplace_definition.c)
target_link_libraries(runtime_marketplace_reading_test_hooks PUBLIC runtime_objects)
target_include_directories(runtime_marketplace_reading_test_hooks PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_compile_definitions(runtime_marketplace_reading_test_hooks PRIVATE SPISOR_MARKETPLACE_TEST_HOOKS)
spisor_strict_warnings(runtime_marketplace_reading_test_hooks)
set_target_properties(runtime_marketplace_reading_test_hooks PROPERTIES SPISOR_TEST_ONLY TRUE)

add_library(runtime_catalog OBJECT ${runtime_catalog_sources})
target_link_libraries(runtime_catalog PUBLIC runtime_objects)
target_include_directories(runtime_catalog PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_target_properties(runtime_catalog PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(runtime_catalog)

add_library(runtime_catalog_refresh OBJECT src/catalog_refresh.c)
target_link_libraries(runtime_catalog_refresh PUBLIC runtime_objects)
target_include_directories(runtime_catalog_refresh PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_target_properties(runtime_catalog_refresh PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(runtime_catalog_refresh)

add_library(runtime_catalog_refresh_test_hooks OBJECT src/catalog_refresh.c)
target_link_libraries(runtime_catalog_refresh_test_hooks PUBLIC runtime_objects)
target_include_directories(runtime_catalog_refresh_test_hooks PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_compile_definitions(runtime_catalog_refresh_test_hooks PRIVATE SPISOR_CATALOG_TEST_HOOKS)
spisor_strict_warnings(runtime_catalog_refresh_test_hooks)
set_target_properties(runtime_catalog_refresh_test_hooks PROPERTIES SPISOR_TEST_ONLY TRUE)

set(runtime_cache_sources src/active_set.c src/active_set_shape.c src/native_host.c src/unfinished.c src/boot_hint.c
    src/boot_restore.c src/boot_stub.c src/cache.c src/cache_damaged.c
    src/cache_folders.c src/cache_install.c src/cache_installed.c src/cache_locate.c src/cache_marker.c
    src/cache_deploy.c src/cache_definition.c src/cache_place.c src/cache_plan.c src/cache_references.c
    src/cache_store.c src/cache_sweep.c
    src/host_advice.c src/host_references.c src/install_holds.c src/node_json_file.c src/platform_key.c
    src/run_records.c src/run_stamper.c src/kept_file.c src/record_head.c src/run_result.c src/runnable.c
    src/alive_stamp.c src/definition_host_target.c src/process_image.c)
add_library(runtime_cache OBJECT ${runtime_cache_sources})
target_link_libraries(runtime_cache PUBLIC runtime_objects)
target_include_directories(runtime_cache PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_target_properties(runtime_cache PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(runtime_cache)

add_library(runtime_cache_test_hooks OBJECT ${runtime_cache_sources})
target_link_libraries(runtime_cache_test_hooks PUBLIC runtime_objects)
target_include_directories(runtime_cache_test_hooks PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_compile_definitions(runtime_cache_test_hooks PRIVATE SPISOR_CACHE_TEST_HOOKS)
spisor_strict_warnings(runtime_cache_test_hooks)
set_target_properties(runtime_cache_test_hooks PROPERTIES SPISOR_TEST_ONLY TRUE)

    set(runtime_updates_sources src/boot.c src/boot_resolve.c src/hosts_crossings.c src/hosts_layers.c src/hosts_session.c src/hosts_start.c src/action_manifest.c src/action_setting.c src/action_stays.c src/ready_entries.c src/exposed_input.c src/ready_inputs.c src/session_list.c src/session_open.c src/session_windows.c src/session_wire.c src/plugin_choices.c src/required_plugins.c
    src/front_door_choices.c src/front_door_listing.c src/front_door_models.c src/front_door_window.c
    src/active_versions.c src/updates.c src/updates_apply.c src/updates_catalog.c src/updates_check.c
    src/updates_recorded.c src/updates_rollback.c src/version_map.c)
add_library(runtime_updates OBJECT ${runtime_updates_sources})
target_link_libraries(runtime_updates PUBLIC runtime_objects)
target_include_directories(runtime_updates PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_target_properties(runtime_updates PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(runtime_updates)

set(runtime_processes_sources src/holders.c src/holders_lock.c src/host_life.c src/process_start.c src/processes.c
    src/processes_hold.c src/processes_ready.c src/processes_runs.c src/layer_look.c src/session_layers.c src/session_entry.c src/session_repairs.c)
if(WIN32)
    list(APPEND runtime_processes_sources src/session_endpoint_windows.c)
else()
    list(APPEND runtime_processes_sources src/session_endpoint_posix.c)
endif()
add_library(runtime_processes OBJECT ${runtime_processes_sources})
target_link_libraries(runtime_processes PUBLIC runtime_objects)
target_include_directories(runtime_processes PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_target_properties(runtime_processes PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(runtime_processes)

set(runtime_layers_sources src/launch_note.c src/launch_place.c src/launch_session.c src/loader_layers.c src/loader_versions.c
    src/layers_look.c src/layers_session.c src/open_requests.c src/said_queue.c src/session_caller.c src/session_ending.c src/session_forming.c src/session_hanging.c
    src/session_joining.c src/session_look.c src/session_repair.c)
if(WIN32)
    list(APPEND runtime_layers_sources src/open_requests_windows.c)
    set(runtime_layers_libraries Iphlpapi)
else()
    list(APPEND runtime_layers_sources src/open_requests_posix.c)
endif()
add_library(runtime_layers OBJECT ${runtime_layers_sources})
add_library(runtime_layers_definition OBJECT src/layers_definition.c)
add_library(runtime_ready_timeout OBJECT src/ready_timeout.c)
add_library(runtime_ready_timeout_test_hook OBJECT src/ready_timeout.c)
target_compile_definitions(runtime_ready_timeout_test_hook PRIVATE RUNTIME_READY_TIMEOUT_TEST_HOOK)
set_target_properties(runtime_ready_timeout_test_hook PROPERTIES SPISOR_TEST_ONLY TRUE)
foreach(target runtime_layers runtime_layers_definition runtime_ready_timeout runtime_ready_timeout_test_hook)
    target_link_libraries(${target} PUBLIC runtime_objects)
    target_include_directories(${target} PRIVATE ${PROJECT_SOURCE_DIR}/src)
    set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
    spisor_strict_warnings(${target})
endforeach()

set(runtime_hosts_sources src/application_home.c src/application_provenance.c
    src/hosts_register.c src/hosts_remove.c src/lists.c src/loader_installed.c
    src/overtaken_commands.c
    src/loader_definition.c src/loader_standard.c src/loader_application_facts.c src/entry_template.c src/detect_definition.c
    src/lists_definition.c)
add_library(runtime_hosts OBJECT ${runtime_hosts_sources})
target_link_libraries(runtime_hosts PUBLIC runtime_objects)
target_include_directories(runtime_hosts PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_target_properties(runtime_hosts PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(runtime_hosts)

add_library(runtime_hosts_definition OBJECT src/hosts_definition.c src/hosts_layer_start.c src/interface_start.c)
target_link_libraries(runtime_hosts_definition PUBLIC runtime_objects)
target_include_directories(runtime_hosts_definition PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_target_properties(runtime_hosts_definition PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(runtime_hosts_definition)

# Apart from runtime_processes, as the hosts definition is apart from runtime_hosts: its child start stands on the
# layer start and the process runs, which a test of the holders alone does not link.
add_library(runtime_processes_definition OBJECT src/processes_definition.c src/processes_child_start.c)
target_link_libraries(runtime_processes_definition PUBLIC runtime_objects)
target_include_directories(runtime_processes_definition PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_target_properties(runtime_processes_definition PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(runtime_processes_definition)

set(runtime_ui_sources src/ui_action.c src/ui_binding.c src/ui_components.c src/ui_definition.c src/ui_items.c
    src/ui_navigation.c src/ui_refusal.c src/ui_render.c src/ui_screen.c src/ui_screen_definition.c src/ui_session.c
    src/ui_session_definition.c src/ui_settings_view.c)
add_library(runtime_ui OBJECT ${runtime_ui_sources})
target_link_libraries(runtime_ui PUBLIC runtime_objects)
target_include_directories(runtime_ui PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_target_properties(runtime_ui PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(runtime_ui)

set(runtime_pages_sources src/pages/open.c src/pages/plugins.c src/pages/plugin.c src/pages/action.c src/pages/action_form.c
    src/pages/action_run.c src/pages/run.c src/pages/offer.c src/pages/take.c src/pages/field.c src/pages/settings_form.c src/pages/settings_run.c src/pages/paint.c
    src/pages/untold.c)
add_library(runtime_pages OBJECT ${runtime_pages_sources})
target_link_libraries(runtime_pages PUBLIC runtime_objects)
target_include_directories(runtime_pages PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_target_properties(runtime_pages PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(runtime_pages)

set(runtime_install_sources src/boot_place.c src/install_application.c src/install_applications.c
    src/install_definition.c src/install_ecosystem.c src/install_entries.c src/install_gate.c src/interface_choice.c src/library_form.c src/install_hosts.c src/install_commands.c src/install_loaders.c src/install_items.c src/install_methods.c src/install_plugins.c
    src/install_draft.c src/install_finish.c src/install_in_use.c src/install_native_hosts.c src/install_references.c
    src/install_required.c src/install_register_native.c src/native_answer.c src/host_plugins.c src/own_settings.c src/hosts_native.c
    src/install_register_loader.c src/install_report.c src/install_runtime.c src/install_settings.c src/install_support.c
    src/action_cancel.c src/process_run.c src/boot_definition.c src/updates_definition.c src/updates_run.c)
add_library(runtime_install OBJECT ${runtime_install_sources})
target_link_libraries(runtime_install PUBLIC runtime_objects)
target_include_directories(runtime_install PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_target_properties(runtime_install PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(runtime_install)

add_library(runtime_install_test_hooks OBJECT ${runtime_install_sources} src/install_method_fake.c)
target_link_libraries(runtime_install_test_hooks PUBLIC runtime_objects)
target_include_directories(runtime_install_test_hooks PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_compile_definitions(runtime_install_test_hooks PRIVATE SPISOR_INSTALL_TEST_HOOKS)
spisor_strict_warnings(runtime_install_test_hooks)
set_target_properties(runtime_install_test_hooks PROPERTIES SPISOR_TEST_ONLY TRUE)

set(runtime_standard_sources src/standard_refusal.c src/scope_host.c src/plugin_scope.c src/open_scopes.c src/own_contracts.c
    src/scope_config.c src/scope_secrets.c src/scope_paths.c src/scope_log.c src/log_queue.c src/log_writer.c
    src/standard_scope.c src/scope_http.c src/scope_routes.c src/scope_session.c src/session_teller.c src/http_access.c
    src/access_setting.c src/http_transfer.c src/http_fault.c)
function(runtime_standard_objects target)
    add_library(${target} OBJECT ${runtime_standard_sources})
    target_link_libraries(${target} PUBLIC runtime_objects weivel_standard)
    target_include_directories(${target} PRIVATE ${PROJECT_SOURCE_DIR}/src)
    set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
    spisor_strict_warnings(${target})
endfunction()

# runtime's own text, once for every binary that carries runtime's objects. A scope hands out three of its contracts and
# no function answers them: each scope makes its own.
add_library(runtime_text OBJECT)
target_link_libraries(runtime_text PUBLIC runtime_objects weivel_standard)
set_target_properties(runtime_text PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
file(GLOB runtime_described_headers CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/include/runtime/*.h)
list(SORT runtime_described_headers)
# The pages nest a contract of another library, which no other service's description knows.
list(FILTER runtime_described_headers EXCLUDE REGEX "/pages[.]h$")
set(spisor_contract_roles STATUS spisor_status REFUSAL spisor_refusal VALUE spisor_value TREE spisor_value_tree)
foreach(service IN ITEMS paths identity marketplace places config settings log secrets registry changes commands install
        fetch catalog cache updates boot processes hosts loader detect lists ui)
    weivel_contract(runtime_text ${service} DEFINITION runtime_${service}_definition
        ANSWERED_BY runtime_${service}_definition_of
        HEADERS ${PROJECT_SOURCE_DIR}/include/spisor/status.h ${runtime_described_headers} ${spisor_contract_roles})
endforeach()
weivel_contract(runtime_text pages.0 DEFINITION runtime_pages_definition
    ANSWERED_BY runtime_pages_definition_of
    HEADERS ${PROJECT_SOURCE_DIR}/include/spisor/status.h ${PROJECT_SOURCE_DIR}/include/terminal/pages.h
    ${PROJECT_SOURCE_DIR}/include/runtime/environment.h ${PROJECT_SOURCE_DIR}/include/runtime/pages.h
    TEXT_OF ${PROJECT_SOURCE_DIR}/include/terminal/pages.contracts
    ${spisor_contract_roles})
weivel_contract(runtime_text layers.0 DEFINITION runtime_layers_definition
    ANSWERED_BY runtime_layers_definition_of
    HEADERS ${PROJECT_SOURCE_DIR}/include/spisor/status.h ${runtime_described_headers} ${spisor_contract_roles})
foreach(service IN ITEMS http.2 routes session)
    string(REGEX REPLACE "[.][0-9]+$" "" service_name ${service})
    weivel_contract(runtime_text spisor.${service} DEFINITION runtime_${service_name} MADE_AT_RUN_TIME
        HEADERS ${PROJECT_SOURCE_DIR}/include/spisor/status.h ${PROJECT_SOURCE_DIR}/include/runtime/${service_name}.h
        ${spisor_contract_roles})
endforeach()
set(runtime_standard_headers ${weivel_standard_SOURCE_DIR}/include/weivel)
weivel_contract(runtime_text weivel.host DEFINITION weivel_standard_host
    ANSWERED_BY runtime_standard_host_definition_of
    HEADERS ${runtime_standard_headers}/services.h ${runtime_standard_headers}/scope.h ${runtime_standard_headers}/host.h
    TEXT_OF ${weivel_standard_SOURCE_DIR}/contracts/recorded.contracts)
weivel_contract(runtime_text weivel.scope DEFINITION weivel_standard_scopes
    ANSWERED_BY runtime_standard_scope_definition_of
    HEADERS ${runtime_standard_headers}/services.h ${runtime_standard_headers}/scope.h
    TEXT_OF ${weivel_standard_SOURCE_DIR}/contracts/recorded.contracts)
weivel_carry_contracts(runtime_text FUNCTION runtime_contracts EXPORT RUNTIME_DEFINITION_API INCLUDE src/own_contracts.h)

runtime_standard_objects(runtime_standard)
runtime_standard_objects(runtime_standard_test_hooks)
target_compile_definitions(runtime_standard_test_hooks PRIVATE RUNTIME_BUILDING RUNTIME_SCOPE_TEST_HOOKS)
set_target_properties(runtime_standard_test_hooks PROPERTIES SPISOR_TEST_ONLY TRUE
    SPISOR_BUILD_DEFINITIONS RUNTIME_BUILDING)

function(runtime_standard_host_objects target)
    add_library(${target} OBJECT src/crossing_check.c src/host_run.c src/host_run_progress.c
        src/host_run_leaving.c src/stop_signals.c src/host_run_log.c src/host_run_session.c src/host_front_door.c src/loopback_port.c src/session_standing.c src/session_view.c
        src/standard_host.c)
    target_link_libraries(${target} PUBLIC runtime_objects weivel_standard)
    target_include_directories(${target} PRIVATE ${PROJECT_SOURCE_DIR}/src)
    set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
    spisor_strict_warnings(${target})
endfunction()
runtime_standard_host_objects(runtime_standard_host)
runtime_standard_host_objects(runtime_standard_host_test_hooks)
target_compile_definitions(runtime_standard_host_test_hooks PRIVATE RUNTIME_BUILDING RUNTIME_HOST_RUN_TEST_HOOKS)
set_target_properties(runtime_standard_host_test_hooks PROPERTIES SPISOR_TEST_ONLY TRUE
    SPISOR_BUILD_DEFINITIONS RUNTIME_BUILDING)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# Whether a definition is exported follows membership here, never which object library holds its source.
set(runtime_shipped_object_libraries runtime_objects runtime_change_reversal runtime_commands runtime_path_entry runtime_secret_store
    runtime_fetch runtime_identity runtime_install_by_id runtime_marketplace_build
    runtime_marketplace_reading runtime_catalog runtime_catalog_refresh runtime_cache runtime_updates runtime_processes
    runtime_layers runtime_layers_definition runtime_ready_timeout
    runtime_hosts runtime_hosts_definition runtime_processes_definition runtime_ui runtime_pages runtime_install runtime_text runtime_standard
    runtime_standard_host)
set(runtime_shipped_objects "")
foreach(library IN LISTS runtime_shipped_object_libraries)
    target_compile_definitions(${library} PRIVATE RUNTIME_BUILDING)
    list(APPEND runtime_shipped_objects $<TARGET_OBJECTS:${library}>)
endforeach()

# The headers name the getter of every definition runtime exports. With its text these are all its symbols, for the tests
# that check the exports and for the macOS linker, which exports only these.
file(GLOB runtime_public_headers CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/include/runtime/*.h)
set(runtime_definition_symbols "")
set(runtime_definition_header_count 0)
set(runtime_definition_getter_header_count 0)
set(runtime_definition_bodies "")
set(runtime_definition_getters "")
foreach(header IN LISTS runtime_public_headers)
    file(READ ${header} header_text)
    get_filename_component(header_name ${header} NAME)
    string(REGEX MATCHALL "typedef[ \t\r\n]+struct[ \t\r\n]+runtime_[a-z_]+_definition[ \t\r\n]*{" bodies
        "${header_text}")
    foreach(body IN LISTS bodies)
        string(REGEX MATCH "runtime_[a-z_]+_definition" struct "${body}")
        list(APPEND runtime_definition_bodies "${header_name} ${struct}")
    endforeach()
    if(header_text MATCHES "#include \"runtime/definition.h\"")
        math(EXPR runtime_definition_header_count "${runtime_definition_header_count} + 1")
    endif()
    string(REGEX MATCHALL "runtime_[a-z_]+_definition_of[ \t\r\n]*[(][ \t\r\n]*void[ \t\r\n]*[)]" declarations
        "${header_text}")
    foreach(declaration IN LISTS declarations)
        string(REGEX MATCH "runtime_[a-z_]+_definition_of" symbol "${declaration}")
        list(APPEND runtime_definition_symbols ${symbol})
        list(APPEND runtime_definition_getters "${header_name} ${symbol}")
    endforeach()
    if(declarations)
        math(EXPR runtime_definition_getter_header_count "${runtime_definition_getter_header_count} + 1")
    endif()
endforeach()
list(REMOVE_DUPLICATES runtime_definition_symbols)
set(runtime_exported_symbols ${runtime_definition_symbols} runtime_contracts)

# runtime's shared library as `target`, linking naula's test hooks when TEST_HOOKS is given, so a directory below
# this one can build a variant of it.
function(runtime_shared_library target)
    cmake_parse_arguments(PARSE_ARGV 1 RUNTIME_LIBRARY "TEST_HOOKS" "" "")
    set(naula_hooks "")
    if(RUNTIME_LIBRARY_TEST_HOOKS)
        set(naula_hooks TEST_HOOKS)
    endif()
    add_library(${target} SHARED ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/library_load.c ${runtime_shipped_objects})
    target_compile_definitions(${target} PRIVATE RUNTIME_BUILDING)
    target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src ${PROJECT_SOURCE_DIR}/src)
    target_link_libraries(${target} PRIVATE spisor_library spisor_allocator ${runtime_secret_store_libraries}
        ${runtime_path_entry_libraries} ${runtime_loopback_port_libraries} ${runtime_random_libraries}
        ${runtime_layers_libraries})
    runtime_link_naula(${target} ${naula_hooks})
    set_target_properties(${target} PROPERTIES C_VISIBILITY_PRESET hidden)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_options(${target} PRIVATE -Wl,--exclude-libs,ALL)
    elseif(APPLE)
        # ld64 has no --exclude-libs, and weivel/standard's archive gives its API default visibility, so only a list
        # keeps what runtime links statically out of its exports.
        list(TRANSFORM runtime_exported_symbols PREPEND "_" OUTPUT_VARIABLE runtime_macho_exports)
        string(JOIN "\n" runtime_macho_export_lines ${runtime_macho_exports})
        set(runtime_export_list ${CMAKE_CURRENT_BINARY_DIR}/${target}_exports.txt)
        file(CONFIGURE OUTPUT ${runtime_export_list} CONTENT "${runtime_macho_export_lines}\n")
        target_link_options(${target} PRIVATE "LINKER:-exported_symbols_list,${runtime_export_list}")
        set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS ${runtime_export_list})
    endif()
    spisor_strict_warnings(${target})

    target_link_libraries(${target} PRIVATE weivel_standard)
endfunction()

runtime_shared_library(runtime)
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    # The text stands in an object library, and the tests of what a library carries look for it at the library.
    get_target_property(runtime_text_path runtime_text WEIVEL_CONTRACTS_TEXT)
    get_target_property(runtime_text_headers runtime_text WEIVEL_CONTRACT_HEADERS)
    set_target_properties(runtime PROPERTIES WEIVEL_CONTRACTS_TEXT "${runtime_text_path}"
        WEIVEL_CONTRACT_HEADERS "${runtime_text_headers}")
    spisor_bound_tests()
    weivel_test_contracts(runtime DECLARATION library.json RECORD recorded.contracts)
endif()

if(WIN32)
    add_executable(runtime_launcher src/launcher_windows.c ${PROJECT_SOURCE_DIR}/src/command_line_windows.c)
    set_target_properties(runtime_launcher PROPERTIES OUTPUT_NAME runtime-launcher)
    target_include_directories(runtime_launcher PRIVATE ${PROJECT_SOURCE_DIR}/src)
    spisor_strict_warnings(runtime_launcher)
    add_dependencies(runtime runtime_launcher)
endif()

add_subdirectory(testing)
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    add_subdirectory(test)
endif()

set_property(GLOBAL PROPERTY SPISOR_RUNTIME_EXECUTABLE_LIBRARIES ${runtime_secret_store_libraries}
    ${runtime_path_entry_libraries} ${runtime_loopback_port_libraries} ${runtime_layers_libraries})
