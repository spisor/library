spisor_bound_tests()

# download's test hooks, plain http among them, which a test takes for its loopback fixture.
include_directories(${download_SOURCE_DIR}/src)

set(host_test_runtime_objects ${host_runtime_shared_objects} $<TARGET_OBJECTS:runtime_path_entry_test_hooks>
    $<TARGET_OBJECTS:runtime_install_test_hooks> $<TARGET_OBJECTS:host_ready_timeout_test_hook>
    $<TARGET_OBJECTS:host_terminal_attached_test_hook>)

host_executable(spisor_host_test spisor-host-test ${PROJECT_SOURCE_DIR}/host/src/main.c $<TARGET_OBJECTS:host_objects>
    ${host_test_runtime_objects})
if(WIN32)
    add_dependencies(spisor_host_test runtime_launcher)
endif()

set(host_test_bundles $<TARGET_FILE_DIR:spisor_host_test>/test-bundles)
stage_bundles(spisor_host_test_bundles spisor_host_test ${host_test_bundles})

add_executable(fake_application fake_application.c)
target_link_libraries(fake_application PRIVATE naula_cjson spisor_allocator)
target_include_directories(fake_application PRIVATE ${PROJECT_SOURCE_DIR}/host/src ${PROJECT_SOURCE_DIR}/src
    ${PROJECT_SOURCE_DIR}/include)
if(WIN32)
    target_sources(fake_application PRIVATE ${PROJECT_SOURCE_DIR}/host/src/host_arguments.c)
endif()
spisor_strict_warnings(fake_application)

set(lifecycle_proof_host_runtime_objects $<TARGET_OBJECTS:runtime_change_reversal_test_hooks> $<TARGET_OBJECTS:runtime_commands> $<TARGET_OBJECTS:runtime_secret_store>
    $<TARGET_OBJECTS:runtime_fetch> $<TARGET_OBJECTS:runtime_identity>
    $<TARGET_OBJECTS:runtime_install_by_id> $<TARGET_OBJECTS:runtime_catalog> $<TARGET_OBJECTS:runtime_catalog_refresh>
    $<TARGET_OBJECTS:runtime_cache> $<TARGET_OBJECTS:runtime_updates> $<TARGET_OBJECTS:runtime_processes>
    $<TARGET_OBJECTS:runtime_hosts> $<TARGET_OBJECTS:runtime_hosts_definition>
    $<TARGET_OBJECTS:runtime_processes_definition>
    $<TARGET_OBJECTS:runtime_path_entry_test_hooks> $<TARGET_OBJECTS:runtime_install_test_hooks>)
host_executable(lifecycle_proof_host lifecycle-proof-host lifecycle_proof_host.c
    ${PROJECT_SOURCE_DIR}/host/src/host_definition.c ${lifecycle_proof_host_runtime_objects})
if(WIN32)
    add_dependencies(lifecycle_proof_host runtime_launcher)
endif()

add_executable(javascript_trap javascript_trap.c)
spisor_strict_warnings(javascript_trap)

host_executable(layer_fixture layer-fixture layer_fixture.c $<TARGET_OBJECTS:host_objects> ${host_test_runtime_objects})

# A C plugin links weivel/c's shared layer, which the c-host bundle carries beside weivel-host.
add_library(c_fixture_plugin SHARED c_fixture_plugin.c)
target_link_libraries(c_fixture_plugin PRIVATE weivel_c_shared)
target_include_directories(c_fixture_plugin PRIVATE ${PROJECT_SOURCE_DIR}/include)
set_target_properties(c_fixture_plugin PROPERTIES C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(c_fixture_plugin)

set(language_host_bundles $<TARGET_FILE_DIR:spisor_host_test>/language-hosts)
set(typescript_host_inputs ${CMAKE_CURRENT_BINARY_DIR}/typescript-host-inputs)
file(WRITE ${typescript_host_inputs}/host.js "export {};\n")
set(typescript_host_data ${CMAKE_CURRENT_BINARY_DIR}/typescript-host-data.json)
file(WRITE ${typescript_host_data} "{\"node\": {\"pinned\": \"26.13.1\", \"minimum\": \"22.18.0\", \"builds\": {}}}\n")
set(staged_weivel $<TARGET_FILE:weivel_core_shared> $<TARGET_FILE:weivel_standard_shared>)
add_custom_target(language_host_test_bundles ALL
    COMMAND ${CMAKE_COMMAND} -E chdir ${typescript_host_inputs} $<TARGET_FILE:stage_bundle> language-host
        ${language_host_bundles}/typescript-host 1.0.0 typescript javascript host.js ${typescript_host_data} ${staged_weivel}
    VERBATIM)
add_dependencies(language_host_test_bundles stage_bundle weivel_core_shared weivel_standard_shared
    spisor_host_test)

set(host_test_fixture_definitions RUNTIME_SCRATCH_PATH="${CMAKE_CURRENT_BINARY_DIR}"
    SPISOR_HOST_PATH="$<TARGET_FILE:spisor_host_test>" SPISOR_BOOT_PATH="$<TARGET_FILE:spisor_boot>"
    FAKE_APPLICATION_PATH="$<TARGET_FILE:fake_application>" LAYER_FIXTURE_PATH="$<TARGET_FILE:layer_fixture>"
    LIFECYCLE_PROOF_HOST_PATH="$<TARGET_FILE:lifecycle_proof_host>" JAVASCRIPT_TRAP_PATH="$<TARGET_FILE:javascript_trap>"
    STAGED_BUNDLES_PATH="${host_test_bundles}" SPISOR_HOST_VERSION="${SPISOR_HOST_VERSION}" BUILD_TYPE="$<CONFIG>"
    STAGED_LANGUAGE_HOSTS_PATH="${language_host_bundles}" C_FIXTURE_PLUGIN_PATH="$<TARGET_FILE:c_fixture_plugin>"
    RUNTIME_BINARY_NAME="$<TARGET_FILE_NAME:runtime>" STAGE_BUNDLE_PATH="$<TARGET_FILE:stage_bundle>")
if(WIN32)
    list(APPEND host_test_fixture_definitions RUNTIME_LAUNCHER_PATH="$<TARGET_FILE:runtime_launcher>")
endif()

function(host_test name)
    host_executable(${name} ${name} ${name}.c ${ARGN} $<TARGET_OBJECTS:host_objects> ${host_test_runtime_objects})
    target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR}/test ${PROJECT_SOURCE_DIR}/runtime/test)
    target_link_libraries(${name} PRIVATE spisor_vector_reader)
    target_compile_definitions(${name} PRIVATE ${host_test_fixture_definitions})
    add_dependencies(${name} spisor_host_test spisor_boot fake_application layer_fixture spisor_host_test_bundles)
    add_test(NAME host_${name} COMMAND ${name})
    set_tests_properties(host_${name} PROPERTIES SKIP_RETURN_CODE 77)
endfunction()

host_test(launch_test)
# A sanitized macOS runner runs past the 300 s SPISOR_TEST_TIMEOUT_SECONDS gives every other test.
set_tests_properties(host_launch_test PROPERTIES TIMEOUT 900)
host_test(action_test)
host_test(language_layers_test process_image.c)
add_dependencies(language_layers_test language_host_test_bundles c_fixture_plugin stage_bundle)

set(plain_http_bundles $<TARGET_FILE_DIR:spisor_host_test>/plain-http-bundles)
add_custom_target(plain_http_runtime_bundle
    COMMAND stage_bundle library ${plain_http_bundles}/runtime
        $<TARGET_PROPERTY:runtime_plain_http,SPISOR_DECLARATION> $<TARGET_FILE:runtime_plain_http>
    VERBATIM)
add_dependencies(plain_http_runtime_bundle stage_bundle runtime_plain_http spisor_host_test)
host_test(c_plugin_http_test ${PROJECT_SOURCE_DIR}/runtime/test/http_fixture.c process_image.c)
target_compile_definitions(c_plugin_http_test PRIVATE PLAIN_HTTP_BUNDLES_PATH="${plain_http_bundles}")
if(WIN32)
    target_link_libraries(c_plugin_http_test PRIVATE Ws2_32)
endif()
add_dependencies(c_plugin_http_test plain_http_runtime_bundle c_fixture_plugin)

# forebay's proxy-pool, from the checkout repo.json pins, as the route plugin of the proof that a provider's requests
# leave through it; built here from its sources since its own build adds this repository beneath it.
set(proxy_pool_checkout ${PROJECT_SOURCE_DIR}/siblings/proxy-pool)
file(GLOB proxy_pool_sources CONFIGURE_DEPENDS ${proxy_pool_checkout}/src/*.c)
add_library(proxy_pool_plugin SHARED ${proxy_pool_sources})
target_include_directories(proxy_pool_plugin PRIVATE ${proxy_pool_checkout}/src ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(proxy_pool_plugin PRIVATE spisor_library naula spisor_allocator weivel_c_shared)
if(NOT WIN32)
    target_link_libraries(proxy_pool_plugin PRIVATE Threads::Threads)
endif()
set_target_properties(proxy_pool_plugin PROPERTIES PREFIX "" OUTPUT_NAME proxy-pool SUFFIX ".plugin"
    C_VISIBILITY_PRESET hidden)
host_test(proxy_pool_proof_test ${PROJECT_SOURCE_DIR}/runtime/test/http_fixture.c process_image.c)
target_compile_definitions(proxy_pool_proof_test PRIVATE PLAIN_HTTP_BUNDLES_PATH="${plain_http_bundles}"
    PROXY_POOL_PLUGIN_PATH="$<TARGET_FILE:proxy_pool_plugin>" PROXY_POOL_MANIFEST_PATH="${proxy_pool_checkout}/plugin.json")
if(WIN32)
    target_link_libraries(proxy_pool_proof_test PRIVATE Ws2_32)
endif()
add_dependencies(proxy_pool_proof_test plain_http_runtime_bundle c_fixture_plugin proxy_pool_plugin)
host_test(ui_command_test)
host_test(hook_test)
host_test(install_command_test)
host_test(boot_stub_test)
host_test(lifecycle_command_test)
host_test(profile_test)
host_test(command_line_test)
host_test(child_test)
host_test(catalog_build_test)
if(WIN32)
    set(failing_stage_bundle_sources ${PROJECT_SOURCE_DIR}/host/src/host_arguments.c)
else()
    set(failing_stage_bundle_sources "")
endif()
host_executable(stage_bundle_failing stage-bundle-failing ${PROJECT_SOURCE_DIR}/host/bundle/stage_bundle.c
    ${failing_stage_bundle_sources} ${host_runtime_objects})
target_compile_definitions(stage_bundle_failing PRIVATE STAGE_BUNDLE_FAILING_RENAME_INTO_PLACE)
set_target_properties(stage_bundle_failing PROPERTIES SPISOR_TEST_ONLY TRUE)

host_test(stage_bundle_test)
add_dependencies(stage_bundle_test stage_bundle stage_bundle_failing)
target_compile_definitions(stage_bundle_test PRIVATE
    FAILING_STAGE_BUNDLE_PATH="$<TARGET_FILE:stage_bundle_failing>"
    CMAKE_PATH="${CMAKE_COMMAND}" TYPESCRIPT_HOST_SCRIPT="${SPISOR_TYPESCRIPT_HOST_SCRIPT}"
    C_HOST_SCRIPT="${SPISOR_C_HOST_SCRIPT}")
add_test(NAME host_stage_bundle_node_test COMMAND stage_bundle_test node)
set_tests_properties(host_stage_bundle_node_test PROPERTIES SKIP_RETURN_CODE 77)
host_test(install_script_test)
host_test(lifecycle_proof_test)
add_dependencies(lifecycle_proof_test lifecycle_proof_host)
host_test(hook_without_javascript)
add_dependencies(hook_without_javascript javascript_trap)
# Its 200 ms latency budget is measured, so it runs with no other test beside it.
set_tests_properties(host_hook_without_javascript PROPERTIES RUN_SERIAL TRUE)
target_compile_definitions(install_script_test PRIVATE INSTALL_SCRIPTS_PATH="${PROJECT_SOURCE_DIR}/install"
    CATALOG_SCHEMA_PATH="${PROJECT_SOURCE_DIR}/runtime/schema/catalog.schema.json")
# Windows PowerShell runs take up to 631 s on a windows-latest runner, against 28 s on a workstation.
set(install_script_timeout_seconds 1200)
set_tests_properties(host_install_script_test PROPERTIES TIMEOUT ${install_script_timeout_seconds})
if(WIN32)
    find_program(SPISOR_PWSH pwsh)
    if(SPISOR_PWSH)
        add_test(NAME host_install_script_test_pwsh COMMAND install_script_test)
        set_tests_properties(host_install_script_test_pwsh PROPERTIES SKIP_RETURN_CODE 77
            ENVIRONMENT "INSTALL_SCRIPT_POWERSHELL=${SPISOR_PWSH}" TIMEOUT ${install_script_timeout_seconds})
    endif()
endif()

set(host_marketplace_test_objects ${host_test_runtime_objects})
list(REMOVE_ITEM host_marketplace_test_objects $<TARGET_OBJECTS:runtime_fetch>)
list(APPEND host_marketplace_test_objects $<TARGET_OBJECTS:runtime_fetch_test_hooks>)
host_executable(marketplace_command_test marketplace_command_test TEST_HOOKS marketplace_command_test.c
    ${PROJECT_SOURCE_DIR}/runtime/test/http_fixture.c ${PROJECT_SOURCE_DIR}/runtime/test/fake_forge.c
    $<TARGET_OBJECTS:host_objects> ${host_marketplace_test_objects})
if(WIN32)
    target_link_libraries(marketplace_command_test PRIVATE Ws2_32)
endif()
target_include_directories(marketplace_command_test PRIVATE ${PROJECT_SOURCE_DIR}/test ${PROJECT_SOURCE_DIR}/runtime/test)
target_link_libraries(marketplace_command_test PRIVATE spisor_vector_reader)
target_compile_definitions(marketplace_command_test PRIVATE ${host_test_fixture_definitions})
add_dependencies(marketplace_command_test spisor_host_test spisor_boot fake_application layer_fixture spisor_host_test_bundles)
add_test(NAME host_marketplace_command_test COMMAND marketplace_command_test)
set_tests_properties(host_marketplace_command_test PROPERTIES SKIP_RETURN_CODE 77)

host_executable(install_by_name_test install_by_name_test TEST_HOOKS install_by_name_test.c
    ${PROJECT_SOURCE_DIR}/runtime/test/http_fixture.c ${PROJECT_SOURCE_DIR}/runtime/test/fake_forge.c
    $<TARGET_OBJECTS:host_objects> ${host_marketplace_test_objects})
if(WIN32)
    target_link_libraries(install_by_name_test PRIVATE Ws2_32)
endif()
target_include_directories(install_by_name_test PRIVATE ${PROJECT_SOURCE_DIR}/test ${PROJECT_SOURCE_DIR}/runtime/test)
target_link_libraries(install_by_name_test PRIVATE spisor_vector_reader)
target_compile_definitions(install_by_name_test PRIVATE ${host_test_fixture_definitions})
add_dependencies(install_by_name_test spisor_host_test spisor_boot fake_application layer_fixture spisor_host_test_bundles)
add_test(NAME host_install_by_name_test COMMAND install_by_name_test)
set_tests_properties(host_install_by_name_test PROPERTIES SKIP_RETURN_CODE 77)

host_executable(variables_json_test variables_json_test variables_json_test.c $<TARGET_OBJECTS:host_objects>
    ${host_test_runtime_objects})
target_include_directories(variables_json_test PRIVATE ${PROJECT_SOURCE_DIR}/test ${PROJECT_SOURCE_DIR}/runtime/test)
add_test(NAME host_variables_json_test COMMAND variables_json_test)

host_executable(application_environment_test application_environment_test application_environment_test.c
    $<TARGET_OBJECTS:host_objects> ${host_test_runtime_objects})
target_include_directories(application_environment_test PRIVATE ${PROJECT_SOURCE_DIR}/test ${PROJECT_SOURCE_DIR}/runtime/test)
target_compile_definitions(application_environment_test PRIVATE RUNTIME_SCRATCH_PATH="${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME host_application_environment_test COMMAND application_environment_test)
