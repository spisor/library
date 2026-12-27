# spisor_add_failure_parts(<name> <program> <count> [<word>...]) registers `program <word>... part <k> <count>` for each k as
# the test <name>_<k>_of_<count>, for a program that fails every allocation in turn and takes too long as one test. The
# parts run side by side, so what a part writes lies under its process id. test/allocation_failure.h reads the arguments.

include_guard(GLOBAL)

function(spisor_add_failure_parts name program count)
    foreach(part RANGE 1 ${count})
        set(test ${name}_${part}_of_${count})
        add_test(NAME ${test} COMMAND ${program} ${ARGN} part ${part} ${count})
        set_tests_properties(${test} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 1800)
    endforeach()
endfunction()
