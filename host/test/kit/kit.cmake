# The host proof kit: the test host, its bundles, the fake application, the C fixture provider and the runtime that
# takes plain http, and spisor_add_host_proof, which builds a proof on them. host/test includes it into its own scope,
# and a consumer with SPISOR_HOST_PROOF_KIT on gets it through host/test/kit. It names no plugin.

set(host_test_directory ${spisor_library_SOURCE_DIR}/host/test)

set(host_test_runtime_objects ${host_runtime_shared_objects} $<TARGET_OBJECTS:runtime_path_entry_test_hooks>
    $<TARGET_OBJECTS:runtime_install_test_hooks> $<TARGET_OBJECTS:runtime_ready_timeout_test_hook>
    $<TARGET_OBJECTS:cli_terminal_attached_test_hook>)

host_executable(spisor_host_test spisor-host-test ${spisor_library_SOURCE_DIR}/host/src/main.c
    $<TARGET_OBJECTS:host_objects> ${host_test_runtime_objects})
if(WIN32)
    add_dependencies(spisor_host_test runtime_launcher)
endif()

set(host_test_bundles $<TARGET_FILE_DIR:spisor_host_test>/test-bundles)
stage_bundles(spisor_host_test_bundles spisor_host_test ${host_test_bundles})

add_executable(fake_application ${host_test_directory}/fake_application.c)
target_link_libraries(fake_application PRIVATE naula_cjson spisor_allocator)
target_include_directories(fake_application PRIVATE ${spisor_library_SOURCE_DIR}/host/src
    ${spisor_library_SOURCE_DIR}/src ${spisor_library_SOURCE_DIR}/include)
if(WIN32)
    target_link_libraries(fake_application PRIVATE spisor_cli)
endif()
spisor_strict_warnings(fake_application)

host_executable(layer_fixture layer-fixture ${host_test_directory}/layer_fixture.c $<TARGET_OBJECTS:host_objects>
    ${host_test_runtime_objects})

# The spisor-boot of 2026-12-23, for host/test/old_starter.h.
if(WIN32)
    set(old_starter_path ${host_test_directory}/fixtures/spisor-boot-2026-12-23.exe)
else()
    add_executable(old_starter ${host_test_directory}/old_starter.c
        ${spisor_library_SOURCE_DIR}/runtime/src/platform_key.c
        ${spisor_library_SOURCE_DIR}/runtime/src/runnable.c)
    target_link_libraries(old_starter PRIVATE spisor_cli spisor_library naula_cjson spisor_allocator)
    target_include_directories(old_starter PRIVATE ${spisor_library_SOURCE_DIR}/runtime/src
        ${spisor_library_SOURCE_DIR}/src)
    spisor_strict_warnings(old_starter)
    set(old_starter_path $<TARGET_FILE:old_starter>)
endif()

# What a program's pages are drawn by in a test, in place of a library that needs a terminal.
add_library(stand_in_terminal SHARED ${host_test_directory}/stand_in_terminal.c)
target_include_directories(stand_in_terminal PRIVATE ${host_test_directory} ${spisor_library_SOURCE_DIR}/include)
target_compile_definitions(stand_in_terminal PRIVATE $<$<PLATFORM_ID:Windows>:_CRT_SECURE_NO_WARNINGS>)
set_target_properties(stand_in_terminal PROPERTIES SPISOR_TEST_ONLY TRUE C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(stand_in_terminal)
weivel_contract(stand_in_terminal terminal.pages.0 DEFINITION terminal_pages ANSWERED_BY terminal_pages_table
    HEADERS ${spisor_library_SOURCE_DIR}/include/spisor/status.h ${spisor_library_SOURCE_DIR}/include/terminal/pages.h
    STATUS spisor_status REFUSAL spisor_refusal)
weivel_carry_contracts(stand_in_terminal FUNCTION terminal_pages_contracts
    EXPORT STAND_IN_TERMINAL_API INCLUDE ${host_test_directory}/stand_in_terminal.h)

# A C plugin links weivel/c's shared layer, which the c-host bundle carries beside weivel-host.
add_library(c_fixture_plugin SHARED ${host_test_directory}/c_fixture_plugin.c)
target_link_libraries(c_fixture_plugin PRIVATE weivel_c_shared)
target_include_directories(c_fixture_plugin PRIVATE ${spisor_library_SOURCE_DIR}/include)
set_target_properties(c_fixture_plugin PROPERTIES C_VISIBILITY_PRESET hidden)
spisor_strict_warnings(c_fixture_plugin)

set(plain_http_bundles $<TARGET_FILE_DIR:spisor_host_test>/plain-http-bundles)
add_custom_target(plain_http_runtime_bundle
    COMMAND stage_bundle library ${plain_http_bundles}/runtime
        $<TARGET_PROPERTY:runtime_plain_http,SPISOR_DECLARATION> $<TARGET_FILE:runtime_plain_http>
    VERBATIM)
add_dependencies(plain_http_runtime_bundle stage_bundle runtime_plain_http spisor_host_test)

set(fixture_language_hosts $<TARGET_FILE_DIR:spisor_host_test>/fixture-languages)
add_custom_target(spisor_fixture_languages)
set_property(GLOBAL PROPERTY SPISOR_FIXTURE_LANGUAGE_HOSTS "${fixture_language_hosts}")

# spisor_add_fixture_languages(<language>...) builds weivel-host once for each invented language a proof runs layers in,
# offering that language's contract in place of C's. Its libraries stand beside it, since stage-bundle copies an entry and
# its files from one folder.
function(spisor_add_fixture_languages)
    find_package(Threads REQUIRED)
    get_property(hosts GLOBAL PROPERTY SPISOR_FIXTURE_LANGUAGE_HOSTS)
    get_target_property(sources weivel-host SOURCES)
    get_target_property(directory weivel-host SOURCE_DIR)
    set(stating src/program/compatibility.c)
    if(NOT stating IN_LIST sources)
        message(FATAL_ERROR "weivel-host has no ${stating}, which states the language it offers")
    endif()
    list(REMOVE_ITEM sources ${stating})
    list(TRANSFORM sources PREPEND ${directory}/)
    foreach(language IN LISTS ARGN)
        set(target ${language}-host)
        add_executable(${target} ${sources} ${spisor_library_SOURCE_DIR}/host/test/fixture_language.c)
        target_link_libraries(${target} PRIVATE weivel_c_standard_shared Threads::Threads)
        target_compile_definitions(${target} PRIVATE FIXTURE_LANGUAGE="${language}"
            FIXTURE_LANGUAGE_SOURCE="${directory}/${stating}")
        set_target_properties(${target} PROPERTIES OUTPUT_NAME weivel-host RUNTIME_OUTPUT_DIRECTORY ${hosts}/${language}
            SPISOR_TEST_ONLY TRUE)
        # A folder a project sets for one build type would otherwise win over the one above.
        foreach(build_type DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
            set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${build_type} ${hosts}/${language})
        endforeach()
        spisor_relocate_beside_its_libraries(${target})
        weivel_c_strict_warnings(${target})
        add_custom_command(TARGET ${target} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:weivel_c_shared> $<TARGET_FILE:weivel_c_standard_shared> $<TARGET_FILE_DIR:${target}> VERBATIM)
        add_dependencies(spisor_fixture_languages ${target})
    endforeach()
endfunction()

set(host_proof_definitions SPISOR_HOST_PATH="$<TARGET_FILE:spisor_host_test>"
    SPISOR_BOOT_PATH="$<TARGET_FILE:spisor_boot>" FAKE_APPLICATION_PATH="$<TARGET_FILE:fake_application>"
    LAYER_FIXTURE_PATH="$<TARGET_FILE:layer_fixture>" STAGED_BUNDLES_PATH="${host_test_bundles}"
    C_FIXTURE_PLUGIN_PATH="$<TARGET_FILE:c_fixture_plugin>" RUNTIME_BINARY_NAME="$<TARGET_FILE_NAME:runtime>"
    STAGE_BUNDLE_PATH="$<TARGET_FILE:stage_bundle>" PLAIN_HTTP_BUNDLES_PATH="${plain_http_bundles}"
    FIXTURE_LANGUAGE_HOSTS_PATH="${fixture_language_hosts}" OLD_STARTER_PATH="${old_starter_path}"
    STAND_IN_TERMINAL_PATH="$<TARGET_FILE:stand_in_terminal>"
    STAND_IN_TERMINAL_NAME="$<TARGET_FILE_NAME:stand_in_terminal>"
    STAND_IN_TERMINAL_DECLARATION_PATH="${host_test_directory}/stand_in_terminal.json")
if(WIN32)
    list(APPEND host_proof_definitions RUNTIME_LAUNCHER_PATH="$<TARGET_FILE:runtime_launcher>")
endif()
set_property(GLOBAL PROPERTY SPISOR_HOST_PROOF_DEFINITIONS "${host_proof_definitions}")
set_property(GLOBAL PROPERTY SPISOR_HOST_PROOF_RUNTIME_OBJECTS "${host_test_runtime_objects}")

# spisor_add_host_proof(NAME <target> [TEST_NAME <test>] SOURCES <file>... [ARGUMENTS <word>...]
# [IN_PARTS <count>]) builds a proof that runs worlds through the kit's host, with the fixtures under host/test and
# runtime/test, the loopback server and proxies among them, and registers it as TEST_NAME, else NAME, started with
# ARGUMENTS, in as many parts as IN_PARTS says (cmake/failure_parts.cmake).
function(spisor_add_host_proof)
    cmake_parse_arguments(PARSE_ARGV 0 PROOF "" "NAME;TEST_NAME;IN_PARTS" "SOURCES;ARGUMENTS")
    if(NOT PROOF_NAME OR NOT PROOF_SOURCES)
        message(FATAL_ERROR "spisor_add_host_proof needs NAME and SOURCES")
    endif()
    if(NOT PROOF_TEST_NAME)
        set(PROOF_TEST_NAME ${PROOF_NAME})
    endif()
    get_property(definitions GLOBAL PROPERTY SPISOR_HOST_PROOF_DEFINITIONS)
    get_property(runtime_objects GLOBAL PROPERTY SPISOR_HOST_PROOF_RUNTIME_OBJECTS)
    host_executable(${PROOF_NAME} ${PROOF_NAME} ${PROOF_SOURCES} ${spisor_library_SOURCE_DIR}/runtime/test/http_fixture.c
        ${spisor_library_SOURCE_DIR}/runtime/test/known_process.c $<TARGET_OBJECTS:host_objects> ${runtime_objects})
    if(WIN32)
        target_link_libraries(${PROOF_NAME} PRIVATE Ws2_32)
    else()
        target_sources(${PROOF_NAME} PRIVATE ${spisor_library_SOURCE_DIR}/host/test/spawned_program.c)
    endif()
    target_include_directories(${PROOF_NAME} PRIVATE ${spisor_library_SOURCE_DIR}/host/test
        ${spisor_library_SOURCE_DIR}/test ${spisor_library_SOURCE_DIR}/runtime/test ${download_SOURCE_DIR}/src)
    target_link_libraries(${PROOF_NAME} PRIVATE spisor_vector_reader)
    target_compile_definitions(${PROOF_NAME} PRIVATE ${definitions}
        RUNTIME_SCRATCH_PATH="${CMAKE_CURRENT_BINARY_DIR}" TEST_BUILD_FOLDER="${CMAKE_BINARY_DIR}")
    add_dependencies(${PROOF_NAME} spisor_host_test spisor_boot fake_application layer_fixture
        spisor_host_test_bundles c_fixture_plugin plain_http_runtime_bundle spisor_fixture_languages
        stand_in_terminal)
    if(TARGET old_starter)
        add_dependencies(${PROOF_NAME} old_starter)
    endif()
    if(PROOF_IN_PARTS)
        spisor_add_failure_parts(${PROOF_TEST_NAME} ${PROOF_NAME} "${PROOF_IN_PARTS}" ${PROOF_ARGUMENTS})
    else()
        add_test(NAME ${PROOF_TEST_NAME} COMMAND ${PROOF_NAME} ${PROOF_ARGUMENTS})
        set_tests_properties(${PROOF_TEST_NAME} PROPERTIES SKIP_RETURN_CODE 77)
    endif()
endfunction()
