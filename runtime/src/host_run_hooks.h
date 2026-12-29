#ifndef RUNTIME_HOST_RUN_HOOKS_H
#define RUNTIME_HOST_RUN_HOOKS_H

/**
 * @file
 * Test hooks of a run's update check and of its time to leave, defined only when RUNTIME_HOST_RUN_TEST_HOOKS is set,
 * which only the runtime_standard_host_test_hooks objects do.
 */

/**
 * Has every tick from now on wait for the update check it begins, or not, so a test sees what the check did, and one that
 * fails one allocation after the other finds each at the same call.
 */
void runtime_host_run_await_checks(int awaited);

/** Has no thread start for an update check from now on, or one again. */
void runtime_host_run_refuse_check_threads(int refused);

/**
 * Has a run that ended call end once milliseconds passed and it has not left, in place of ending its process after 10
 * seconds.
 */
void runtime_host_run_leaves_within(double milliseconds, void (*end)(void));

/** Has the library hear one of the platform's terminate signals, as if it had been sent to this process. */
void runtime_host_run_hears_stop(void);

/** Calls meanwhile, NULL for none, while each run from now on starts, before it reads what it runs. */
void runtime_host_run_starts_with(void (*meanwhile)(void));

/**
 * Calls hold, NULL for none, before the line of a run that did not leave is written, as a folder that does not answer
 * would hold that.
 */
void runtime_host_run_holds_last_line(void (*hold)(void));

#endif
