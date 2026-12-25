# A comparison made once and never landed: the text weivel-describe writes of every contract runtime has, held against
# the descriptions the built library answers.
include(contract_text.cmake)

set(standard ${CMAKE_SOURCE_DIR}/siblings/standard)
set(include ${PROJECT_SOURCE_DIR}/include)
file(GLOB runtime_headers ${include}/runtime/*.h)
list(SORT runtime_headers)
set(CONTRACT_TEXTS "")
foreach(service paths identity marketplace places config settings log secrets registry changes commands install fetch
        catalog cache updates boot processes hosts loader detect lists ui)
    contract_text(${service} ${service} runtime_${service}_definition ANSWERED_BY runtime_${service}_definition_of
        HEADERS ${include}/spisor/status.h ${runtime_headers})
endforeach()
foreach(service http routes session)
    contract_text(made_${service} spisor.${service} runtime_${service} MADE
        HEADERS ${include}/spisor/status.h ${include}/runtime/${service}.h)
endforeach()
set(standard_headers ${standard}/include/weivel/services.h)
contract_text(host weivel.host weivel_standard_host OWN_ROLES ANSWERED_BY runtime_standard_host_definition_of
    HEADERS ${standard_headers} ${standard}/include/weivel/host.h TEXT_OF ${standard}/test/contracts/standard.txt)
contract_text(scope weivel.scope weivel_standard_scopes OWN_ROLES ANSWERED_BY runtime_standard_scope_definition_of
    HEADERS ${standard_headers} ${standard}/include/weivel/scope.h TEXT_OF ${standard}/test/contracts/standard.txt)

set(COMPARE_SOURCES unexported.c)
contract_text_comparison(runtime ${PROJECT_SOURCE_DIR}/runtime/library.json)
target_include_directories(contract_text_compare PRIVATE ${include})
foreach(service http routes session)
    weivel_describe(contract_text_compare
        HEADERS ${include}/spisor/status.h ${include}/runtime/${service}.h
        PREFIX ${service}_from_header_
        STATUS spisor_status
        REFUSAL spisor_refusal
        SERVICE runtime_${service} SYMBOL compare_${service}_description)
endforeach()
spisor_bound_tests()

add_executable(read_time read_time.c)
target_link_libraries(read_time PRIVATE weivel_standard)
add_test(NAME read_time COMMAND ${CMAKE_COMMAND} -DPROGRAM=$<TARGET_FILE:read_time>
    -DTEXT=${CMAKE_CURRENT_BINARY_DIR}/contracts.txt -P ${CMAKE_CURRENT_SOURCE_DIR}/read_time.cmake)
