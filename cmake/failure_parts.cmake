# spisor_add_failure_parts(<name> <program> <count> [<word>...]) registers `program <word>... part <k> <count>` for each
# k as the test <name>_<k>_of_<count>, for a program that takes too long as one test, as one that fails every allocation
# in turn does. The parts run side by side, so what a part writes lies under its process id or a name no other part
# uses. The program's source says what each part runs and refuses another count; test/failure_parts.h reads the arguments.

include_guard(GLOBAL)

function(spisor_add_failure_parts name program count)
    if(NOT count MATCHES "^([2-9]|[1-9][0-9]+)$")
        message(FATAL_ERROR "${name} is to run in \"${count}\" parts, which is no number from 2 on")
    endif()
    foreach(part RANGE 1 ${count})
        set(test ${name}_${part}_of_${count})
        add_test(NAME ${test} COMMAND ${program} ${ARGN} part ${part} ${count})
        set_tests_properties(${test} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 1800)
    endforeach()
endfunction()
