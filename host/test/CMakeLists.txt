spisor_bound_tests()

# download's test hooks, plain http among them, which a test takes for its loopback fixture.
include_directories(${download_SOURCE_DIR}/src)

include(${CMAKE_CURRENT_SOURCE_DIR}/kit/kit.cmake)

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

set(host_test_only_definitions LIFECYCLE_PROOF_HOST_PATH="$<TARGET_FILE:lifecycle_proof_host>"
    JAVASCRIPT_TRAP_PATH="$<TARGET_FILE:javascript_trap>" SPISOR_HOST_VERSION="${SPISOR_HOST_VERSION}"
    BUILD_TYPE="$<CONFIG>" STAGED_LANGUAGE_HOSTS_PATH="${language_host_bundles}")
set(host_test_fixture_definitions ${host_proof_definitions} RUNTIME_SCRATCH_PATH="${CMAKE_CURRENT_BINARY_DIR}"
    ${host_test_only_definitions})

function(host_test name)
    spisor_add_host_proof(NAME ${name} TEST_NAME host_${name} SOURCES ${name}.c ${ARGN})
    target_compile_definitions(${name} PRIVATE ${host_test_only_definitions})
endfunction()

host_test(launch_test ${PROJECT_SOURCE_DIR}/runtime/test/http_fixture.c)
if(WIN32)
    target_link_libraries(launch_test PRIVATE Ws2_32)
endif()
# A sanitized macOS runner runs past the 300 s SPISOR_TEST_TIMEOUT_SECONDS gives every other test.
set_tests_properties(host_launch_test PROPERTIES TIMEOUT 900)
host_test(action_test)
host_test(language_layers_test)
add_dependencies(language_layers_test language_host_test_bundles stage_bundle)

# A front door calling a provider in another layer, both the one numbers plugin, and the library publishing the contract
# they share, once as it is and once as a later version whose fingerprint differs.
function(session_numbers_library target header)
    add_library(${target} SHARED)
    set_target_properties(${target} PROPERTIES LINKER_LANGUAGE C C_VISIBILITY_PRESET hidden SPISOR_TEST_ONLY TRUE)
    target_include_directories(${target} PRIVATE ${PROJECT_SOURCE_DIR}/include)
    foreach(id session.numbers session.deep)
        weivel_contract(${target} ${id} DEFINITION session_numbers_definition PROVIDED_BY_PLUGINS
            HEADERS ${PROJECT_SOURCE_DIR}/include/spisor/status.h ${header} STATUS spisor_status REFUSAL spisor_refusal)
    endforeach()
    weivel_carry_contracts(${target} FUNCTION session_numbers_contracts EXPORT SESSION_NUMBERS_API INCLUDE ${header})
endfunction()
session_numbers_library(session_numbers session/numbers.h)
session_numbers_library(session_numbers_later session/numbers_later.h)
add_library(session_numbers_plugin SHARED session/numbers_plugin.c ${PROJECT_SOURCE_DIR}/runtime/src/process_alive.c
    ${PROJECT_SOURCE_DIR}/runtime/src/thread.c)
target_link_libraries(session_numbers_plugin PRIVATE spisor_library spisor_allocator weivel_c_shared)
target_include_directories(session_numbers_plugin PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src ${PROJECT_SOURCE_DIR}/src)
set_target_properties(session_numbers_plugin PROPERTIES C_VISIBILITY_PRESET hidden SPISOR_TEST_ONLY TRUE)
spisor_strict_warnings(session_numbers_plugin)
if(WIN32)
    target_link_libraries(session_numbers_plugin PRIVATE Ws2_32)
else()
    target_link_libraries(session_numbers_plugin PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
endif()
set(hurried_bundles $<TARGET_FILE_DIR:spisor_host_test>/hurried-bundles)
spisor_add_fixture_languages(fixture-two fixture-three fixture-four)

add_custom_target(hurried_runtime_bundle
    COMMAND stage_bundle library ${hurried_bundles}/runtime $<TARGET_PROPERTY:runtime_hurried,SPISOR_DECLARATION>
        $<TARGET_FILE:runtime_hurried>
    VERBATIM)
add_dependencies(hurried_runtime_bundle stage_bundle runtime_hurried spisor_host_test)
# An application that runs its front door inside itself, on the sources of weivel-host itself and, as that does, on the
# shared layer, so that a plugin linking it shares the one copy.
get_target_property(weivel_program_sources weivel_c_program SOURCES)
get_target_property(weivel_program_directory weivel_c_program SOURCE_DIR)
list(TRANSFORM weivel_program_sources PREPEND ${weivel_program_directory}/)
add_library(keeping_program STATIC ${weivel_program_sources})
target_link_libraries(keeping_program PUBLIC weivel_c_standard_shared)
weivel_c_strict_warnings(keeping_program)
add_executable(keeping_application session/keeping_application.c ${PROJECT_SOURCE_DIR}/runtime/src/thread.c)
target_link_libraries(keeping_application PRIVATE keeping_program spisor_allocator)
target_include_directories(keeping_application PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src ${PROJECT_SOURCE_DIR}/include)
spisor_strict_warnings(keeping_application)
if(NOT WIN32)
    target_link_libraries(keeping_program PUBLIC Threads::Threads)
endif()
foreach(name session_life_test session_repair_test session_keeper_test session_newer_test layers_test)
    host_test(${name})
    target_compile_definitions(${name} PRIVATE NUMBERS_PLUGIN_PATH="$<TARGET_FILE:session_numbers_plugin>"
        NUMBERS_LIBRARY_PATH="$<TARGET_FILE:session_numbers>"
        NUMBERS_LATER_LIBRARY_PATH="$<TARGET_FILE:session_numbers_later>" HURRIED_BUNDLES_PATH="${hurried_bundles}"
        NUMBERS_DECLARATION_PATH="${CMAKE_CURRENT_SOURCE_DIR}/session/library.json")
    add_dependencies(${name} session_numbers session_numbers_later session_numbers_plugin stage_bundle hurried_runtime_bundle)
    set_tests_properties(host_${name} PROPERTIES TIMEOUT 1800)
    if(WIN32)
        target_link_libraries(${name} PRIVATE Ws2_32)
    endif()
endforeach()

target_sources(layers_test PRIVATE $<TARGET_OBJECTS:runtime_layers_definition>)
target_compile_definitions(session_keeper_test PRIVATE
    KEEPING_APPLICATION_PATH="$<TARGET_FILE:keeping_application>")
add_dependencies(session_keeper_test keeping_application)

# What installs a world per case or waits out a layer's time is a run of its own.
foreach(part shapes_0 shapes_1 shapes_2 endings stuck hung leaving unwatched last_moment last_answer late unstartable unreached answers unjoined stranger)
    add_test(NAME host_session_${part}_test COMMAND session_repair_test ${part})
    set_tests_properties(host_session_${part}_test PROPERTIES TIMEOUT 1800 SKIP_RETURN_CODE 77)
endforeach()

if(NOT WIN32)
    host_test(ended_by_signal_test)
endif()
if(APPLE AND SPISOR_SANITIZE)
    host_test(spawned_program_test)
endif()
host_test(c_plugin_http_test)
host_test(contract_refusal_test)

# A route plugin written in C, built as the C fixture plugin is, for the proof that a provider's requests leave the way
# the layer's route chooses.
add_library(c_route_fixture_plugin SHARED c_route_fixture_plugin.c)
target_link_libraries(c_route_fixture_plugin PRIVATE weivel_c_shared)
target_include_directories(c_route_fixture_plugin PRIVATE ${PROJECT_SOURCE_DIR}/include)
set_target_properties(c_route_fixture_plugin PROPERTIES C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(c_route_fixture_plugin)
if(NOT WIN32)
    target_link_libraries(c_route_fixture_plugin PRIVATE Threads::Threads)
endif()
host_test(route_proof_test)
target_compile_definitions(route_proof_test PRIVATE ROUTE_FIXTURE_PLUGIN_PATH="$<TARGET_FILE:c_route_fixture_plugin>")
add_dependencies(route_proof_test c_route_fixture_plugin)

add_executable(out_of_memory_launch_session_test out_of_memory_launch_session_test.c $<TARGET_OBJECTS:host_objects>
    ${host_runtime_objects})
get_property(launch_session_libraries GLOBAL PROPERTY SPISOR_RUNTIME_EXECUTABLE_LIBRARIES)
target_link_libraries(out_of_memory_launch_session_test PRIVATE spisor_cli runtime_objects runtime_testing_objects
    spisor_allocator_counting ${launch_session_libraries})
runtime_link_naula(out_of_memory_launch_session_test)
target_include_directories(out_of_memory_launch_session_test PRIVATE ${PROJECT_SOURCE_DIR}/test
    ${PROJECT_SOURCE_DIR}/runtime/test ${PROJECT_SOURCE_DIR}/host/src ${PROJECT_SOURCE_DIR}/runtime/src
    ${PROJECT_SOURCE_DIR}/src)
target_compile_definitions(out_of_memory_launch_session_test PRIVATE
    RUNTIME_SCRATCH_PATH="${CMAKE_CURRENT_BINARY_DIR}")
spisor_strict_warnings(out_of_memory_launch_session_test)
# Thousands of launches one after the other took over an hour on a runner, so each part is a run of its own.
foreach(part joining unstartable optional needed)
    foreach(mode once sticky)
        add_test(NAME out_of_memory_launch_session_${part}_${mode}_test
            COMMAND out_of_memory_launch_session_test ${part} ${mode})
        set_tests_properties(out_of_memory_launch_session_${part}_${mode}_test PROPERTIES TIMEOUT 3000)
    endforeach()
endforeach()
add_executable(out_of_memory_layers_test out_of_memory_layers_test.c $<TARGET_OBJECTS:host_objects>
    ${host_runtime_objects} $<TARGET_OBJECTS:runtime_layers_definition>)
target_link_libraries(out_of_memory_layers_test PRIVATE spisor_cli runtime_objects runtime_testing_objects
    spisor_allocator_counting ${launch_session_libraries})
runtime_link_naula(out_of_memory_layers_test)
target_include_directories(out_of_memory_layers_test PRIVATE ${PROJECT_SOURCE_DIR}/test
    ${PROJECT_SOURCE_DIR}/runtime/test ${PROJECT_SOURCE_DIR}/host/src ${PROJECT_SOURCE_DIR}/runtime/src
    ${PROJECT_SOURCE_DIR}/src)
target_compile_definitions(out_of_memory_layers_test PRIVATE RUNTIME_SCRATCH_PATH="${CMAKE_CURRENT_BINARY_DIR}")
spisor_strict_warnings(out_of_memory_layers_test)
add_test(NAME out_of_memory_layers_test COMMAND out_of_memory_layers_test)
set_tests_properties(out_of_memory_layers_test PROPERTIES TIMEOUT 1200)
host_executable(session_caller_test session_caller_test session_caller_test.c $<TARGET_OBJECTS:host_objects>
    ${host_test_runtime_objects})
target_link_libraries(session_caller_test PRIVATE runtime_testing_objects)
target_include_directories(session_caller_test PRIVATE ${PROJECT_SOURCE_DIR}/test ${PROJECT_SOURCE_DIR}/runtime/test)
target_compile_definitions(session_caller_test PRIVATE RUNTIME_SCRATCH_PATH="${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME host_session_caller_test COMMAND session_caller_test)
set_tests_properties(host_session_caller_test PROPERTIES TIMEOUT 300)

if(WIN32)
    add_executable(out_of_memory_npm_shim_test out_of_memory_npm_shim_test.c $<TARGET_OBJECTS:host_objects>
        ${host_runtime_objects})
    target_link_libraries(out_of_memory_npm_shim_test PRIVATE spisor_cli runtime_objects spisor_allocator_counting
        ${launch_session_libraries})
    runtime_link_naula(out_of_memory_npm_shim_test)
    target_include_directories(out_of_memory_npm_shim_test PRIVATE ${PROJECT_SOURCE_DIR}/test
        ${PROJECT_SOURCE_DIR}/runtime/test ${PROJECT_SOURCE_DIR}/host/src ${PROJECT_SOURCE_DIR}/runtime/src
        ${PROJECT_SOURCE_DIR}/src)
    target_compile_definitions(out_of_memory_npm_shim_test PRIVATE
        RUNTIME_SCRATCH_PATH="${CMAKE_CURRENT_BINARY_DIR}")
    spisor_strict_warnings(out_of_memory_npm_shim_test)
    add_test(NAME out_of_memory_npm_shim_test COMMAND out_of_memory_npm_shim_test)
    set_tests_properties(out_of_memory_npm_shim_test PROPERTIES TIMEOUT 300)
endif()

# Calls between a TypeScript and a C layer, on the typescript-host the shipped script stages from the weivel/typescript
# test/bindings built, and on a library that only publishes the contract the two fixture plugins share.
get_property(typescript_unavailable GLOBAL PROPERTY SPISOR_TYPESCRIPT_UNAVAILABLE)
if(typescript_unavailable STREQUAL "")
    get_property(typescript_package GLOBAL PROPERTY SPISOR_TYPESCRIPT_PACKAGE)
    set(crossing_typescript_host $<TARGET_FILE_DIR:spisor_host_test>/crossing-bundles/typescript-host)
    add_custom_target(crossing_typescript_host_bundle
        COMMAND ${CMAKE_COMMAND} -DSTAGE_BUNDLE=$<TARGET_FILE:stage_bundle> -DDIRECTORY=${crossing_typescript_host}
            -DVERSION=${SPISOR_TYPESCRIPT_HOST_VERSION} -DCHECKOUT=${typescript_package}
            -DNODE_PIN=${PROJECT_SOURCE_DIR}/host/bundle/node.json -DCORE=$<TARGET_FILE:weivel_core_shared>
            -DSTANDARD=$<TARGET_FILE:weivel_standard_shared>
            -DSCRATCH=${CMAKE_CURRENT_BINARY_DIR}/crossing-typescript-host-inputs/$<CONFIG>
            -P ${SPISOR_TYPESCRIPT_HOST_SCRIPT}
        VERBATIM)
    add_dependencies(crossing_typescript_host_bundle stage_bundle spisor_host_test weivel_core_shared
        weivel_standard_shared spisor_bindings_typescript_addon)

    add_library(crossing_contract SHARED)
    set_target_properties(crossing_contract PROPERTIES LINKER_LANGUAGE C C_VISIBILITY_PRESET hidden
        SPISOR_TEST_ONLY TRUE)
    target_include_directories(crossing_contract PRIVATE ${PROJECT_SOURCE_DIR}/include)
    weivel_contract(crossing_contract crossing.words DEFINITION crossing_words_definition PROVIDED_BY_PLUGINS
        HEADERS ${PROJECT_SOURCE_DIR}/include/spisor/status.h crossing/contract.h
        STATUS spisor_status REFUSAL spisor_refusal)
    weivel_carry_contracts(crossing_contract FUNCTION crossing_contracts
        EXPORT CROSSING_API INCLUDE crossing/contract.h)

    add_library(crossing_provider SHARED crossing/provider.c)
    target_link_libraries(crossing_provider PRIVATE spisor_library naula spisor_allocator weivel_c_shared)
    set_target_properties(crossing_provider PROPERTIES C_VISIBILITY_PRESET hidden SPISOR_TEST_ONLY TRUE)
    spisor_strict_warnings(crossing_provider)

    # The layers run a node of this build's own, since a test ends no process but one running a program of its build.
    get_filename_component(crossing_node_name ${SPISOR_BINDINGS_NODE} NAME)
    set(crossing_node_directory ${CMAKE_CURRENT_BINARY_DIR}/crossing-node)
    add_custom_command(OUTPUT ${crossing_node_directory}/${crossing_node_name}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${crossing_node_directory}
        COMMAND ${CMAKE_COMMAND} -E copy ${SPISOR_BINDINGS_NODE} ${crossing_node_directory}
        DEPENDS ${SPISOR_BINDINGS_NODE} VERBATIM)
    add_custom_target(crossing_node DEPENDS ${crossing_node_directory}/${crossing_node_name})
    foreach(name crossing_proof_test crossing_reopen_test)
        host_test(${name})
        target_compile_definitions(${name} PRIVATE
            CROSSING_DECLARATION_PATH="${CMAKE_CURRENT_SOURCE_DIR}/crossing/library.json"
            CROSSING_LIBRARY_PATH="$<TARGET_FILE:crossing_contract>"
            CROSSING_CONSUMER_PATH="${CMAKE_CURRENT_SOURCE_DIR}/crossing/consumer.ts"
            CROSSING_PROVIDER_PATH="$<TARGET_FILE:crossing_provider>"
            CROSSING_TYPESCRIPT_HOST_PATH="${crossing_typescript_host}"
            CROSSING_NODE_DIRECTORY="${crossing_node_directory}")
        add_dependencies(${name} crossing_contract crossing_provider crossing_typescript_host_bundle crossing_node)
    endforeach()
else()
    foreach(name crossing_proof_test crossing_reopen_test)
        add_test(NAME host_${name} COMMAND ${CMAKE_COMMAND} -E echo "SKIPPED: ${typescript_unavailable}")
        set_tests_properties(host_${name} PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED:")
    endforeach()
endif()
host_test(ui_command_test)
host_test(open_command_test)
host_test(hook_test)
host_test(install_command_test)
host_test(boot_stub_test)
host_test(starter_replaced_test IN_PARTS 2)
host_test(lifecycle_command_test IN_PARTS 4)
host_test(native_host_install_test)
# It runs some thirty installs, 170 s under the sanitizer on Linux, and a Mac is slower.
set_tests_properties(host_native_host_install_test PROPERTIES TIMEOUT 900)
host_test(profile_test)
host_test(command_line_test)
host_test(child_test)
host_test(catalog_build_test)
host_executable(stage_bundle_failing stage-bundle-failing ${PROJECT_SOURCE_DIR}/host/bundle/stage_bundle.c
    ${host_runtime_objects})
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
set(install_script_timeout_seconds 600)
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
else()
    target_sources(marketplace_command_test PRIVATE spawned_program.c)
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
else()
    target_sources(install_by_name_test PRIVATE spawned_program.c)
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

# The file that times the layers of a launch, built with clocks the test sets; the objects it is linked with read the real
# ones, and what it asks of the rest of a session stands in the test.
set(sleeping_machine_objects ${host_test_runtime_objects})
list(REMOVE_ITEM sleeping_machine_objects $<TARGET_OBJECTS:runtime_layers>)
host_executable(sleeping_machine_test sleeping_machine_test sleeping_machine_test.c
    ${PROJECT_SOURCE_DIR}/runtime/src/session_hanging.c ${sleeping_machine_objects})
target_include_directories(sleeping_machine_test PRIVATE ${PROJECT_SOURCE_DIR}/test ${PROJECT_SOURCE_DIR}/runtime/test)
target_compile_definitions(sleeping_machine_test PRIVATE runtime_now_milliseconds=set_wall_milliseconds
    runtime_clock_milliseconds=set_awake_milliseconds)
add_test(NAME host_sleeping_machine_test COMMAND sleeping_machine_test)

host_executable(application_environment_test application_environment_test application_environment_test.c
    $<TARGET_OBJECTS:host_objects> ${host_test_runtime_objects})
target_include_directories(application_environment_test PRIVATE ${PROJECT_SOURCE_DIR}/test ${PROJECT_SOURCE_DIR}/runtime/test)
target_compile_definitions(application_environment_test PRIVATE RUNTIME_SCRATCH_PATH="${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME host_application_environment_test COMMAND application_environment_test)

foreach(name launch_note_test session_awaited_test session_ending_test session_tiers_test session_variables_test session_vendor_test)
    host_executable(${name} ${name} ${name}.c ${PROJECT_SOURCE_DIR}/runtime/test/http_fixture.c
        $<TARGET_OBJECTS:host_objects> ${host_test_runtime_objects})
    if(WIN32)
        target_link_libraries(${name} PRIVATE Ws2_32)
    endif()
    target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR}/test ${PROJECT_SOURCE_DIR}/runtime/test)
    target_compile_definitions(${name} PRIVATE RUNTIME_SCRATCH_PATH="${CMAKE_CURRENT_BINARY_DIR}")
    add_test(NAME host_${name} COMMAND ${name})
endforeach()

host_executable(secret_answers_test secret_answers_test secret_answers_test.c $<TARGET_OBJECTS:host_objects>
    ${host_test_runtime_objects})
target_include_directories(secret_answers_test PRIVATE ${PROJECT_SOURCE_DIR}/test)
add_test(NAME host_secret_answers_test COMMAND secret_answers_test)
if(NOT WIN32)
    host_executable(terminal_state_test terminal_state_test terminal_state_test.c $<TARGET_OBJECTS:host_objects>
        ${host_test_runtime_objects})
    target_include_directories(terminal_state_test PRIVATE ${PROJECT_SOURCE_DIR}/test)
    add_test(NAME host_terminal_state_test COMMAND terminal_state_test)
endif()
set_tests_properties(host_secret_answers_test PROPERTIES SKIP_RETURN_CODE 77)
