# contract_text(<name> <id> <definition> ANSWERED_BY <function> | PLUGINS | MADE
#               HEADERS <header>... [TEXT_OF <text>...] [OWN_ROLES])
#
# Writes the text of one contract from its headers at build time, into `<name>.txt`, and adds it to CONTRACT_TEXTS of
# the calling directory. OWN_ROLES leaves the types of the standard in place of spisor's.
function(contract_text name id definition)
    cmake_parse_arguments(PARSE_ARGV 3 CONTRACT "PLUGINS;MADE;OWN_ROLES" "ANSWERED_BY" "HEADERS;TEXT_OF")
    set(text ${CMAKE_CURRENT_BINARY_DIR}/texts/${name}.txt)
    set(table --made-at-run-time)
    if(CONTRACT_ANSWERED_BY)
        set(table --answered-by ${CONTRACT_ANSWERED_BY})
    elseif(CONTRACT_PLUGINS)
        set(table --provided-by-plugins)
    endif()
    set(roles --status spisor_status --refusal spisor_refusal --value spisor_value --tree spisor_value_tree)
    if(CONTRACT_OWN_ROLES)
        set(roles "")
    endif()
    set(others "")
    foreach(other IN LISTS CONTRACT_TEXT_OF)
        list(APPEND others --text-of ${other})
    endforeach()
    file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/texts)
    add_custom_command(OUTPUT ${text}
        COMMAND weivel-describe --text ${text} --contract ${id} --definition ${definition} ${table} ${roles} ${others}
            ${CONTRACT_HEADERS}
        DEPENDS weivel-describe ${CONTRACT_HEADERS} ${CONTRACT_TEXT_OF} VERBATIM)
    set(CONTRACT_TEXTS ${CONTRACT_TEXTS} ${text} PARENT_SCOPE)
endfunction()

# contract_text_comparison(<library target> <library.json>): the test comparing CONTRACT_TEXTS with the built library,
# given the sources that define compare_unexported in COMPARE_SOURCES. The header, the layout and the joined text are
# made as well, since these are the largest contracts there are to make them of.
function(contract_text_comparison library declaration)
    set(standard ${CMAKE_SOURCE_DIR}/siblings/standard)
    set(whole ${CMAKE_CURRENT_BINARY_DIR}/contracts.txt)
    add_custom_command(OUTPUT ${whole}
        COMMAND weivel-describe --join ${whole} ${CONTRACT_TEXTS} DEPENDS weivel-describe ${CONTRACT_TEXTS} VERBATIM)
    add_custom_target(contract_text_whole DEPENDS ${whole})
    add_executable(contract_text_compare compare.c ${COMPARE_SOURCES} ${standard}/test/contracts_support.c)
    target_include_directories(contract_text_compare PRIVATE ${standard}/test)
    target_compile_definitions(contract_text_compare PRIVATE WEIVEL_CONTRACTS_FIXTURES="${standard}/test/contracts")
    target_link_libraries(contract_text_compare PRIVATE weivel_contracts_described)
    add_dependencies(contract_text_compare contract_text_whole weivel-library ${library})
    add_test(NAME contract_text_compare
        COMMAND contract_text_compare $<TARGET_FILE:${library}> ${declaration} ${whole})
    foreach(command layout header)
        add_test(NAME contract_text_${command} COMMAND weivel-library ${command} ${whole})
    endforeach()
endfunction()
