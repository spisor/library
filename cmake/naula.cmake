# naula and download live in the top-level project's siblings/, where the repo file's pins put them, as the weivel
# checkouts do. Their own tests are not added: each builds them only as the top-level project. download is added first,
# with the test-hooks library a test here links for plain http, so naula builds on this same checkout of it.

include_guard(GLOBAL)

function(spisor_add_download)
    if(TARGET download)
        return()
    endif()
    set(checkout ${CMAKE_SOURCE_DIR}/siblings/download)
    if(NOT EXISTS ${checkout}/CMakeLists.txt)
        message(FATAL_ERROR "siblings/download is missing: check out intisy/download there at the commit repo.json "
            "pins, as CI does")
    endif()
    set(DOWNLOAD_TESTS OFF)
    set(DOWNLOAD_TEST_HOOKS_LIBRARY ON)
    add_subdirectory(${checkout} ${CMAKE_BINARY_DIR}/download EXCLUDE_FROM_ALL)
    set_target_properties(download_test_hooks PROPERTIES SPISOR_TEST_ONLY TRUE)
endfunction()

function(spisor_add_naula)
    if(TARGET naula)
        return()
    endif()
    spisor_add_download()
    set(checkout ${CMAKE_SOURCE_DIR}/siblings/naula)
    if(NOT EXISTS ${checkout}/CMakeLists.txt)
        message(FATAL_ERROR "siblings/naula is missing: check out naula/naula there at the commit repo.json pins, "
            "as CI does")
    endif()
    set(NAULA_TESTS OFF)
    add_subdirectory(${checkout} ${CMAKE_BINARY_DIR}/naula EXCLUDE_FROM_ALL)
    set_target_properties(naula_test_hooks PROPERTIES SPISOR_TEST_ONLY TRUE)
endfunction()
