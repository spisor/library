#ifndef RUNTIME_HOST_RUN_HOOKS_H
#define RUNTIME_HOST_RUN_HOOKS_H

/**
 * Has every tick from now on wait for the update check it begins, or not, so a test sees what the check did, and one that
 * fails one allocation after the other finds each at the same call.
 *
 * @implNote Defined only when RUNTIME_HOST_RUN_TEST_HOOKS is set, which only the runtime_standard_host_test_hooks objects
 * do.
 */
void runtime_host_run_await_checks(int awaited);

#endif
