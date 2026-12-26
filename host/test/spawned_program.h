#ifndef HOST_TEST_SPAWNED_PROGRAM_H
#define HOST_TEST_SPAWNED_PROGRAM_H

/** What a test starts: its arguments and variables end with NULL, and its standard streams are the files named. */
typedef struct spawned_program {
    char *const *arguments;
    char *const *variables;
    const char *directory;
    const char *input;
    const char *output;
    const char *error;
} spawned_program;

/**
 * Starts arguments[0] in a session of its own; its process id, 0 with errno when it cannot be started.
 *
 * @implNote No fork: in a forked child macOS runs handlers of its own, which allocate, before the one by which
 * AddressSanitizer gives up the locks it took for the fork. Where such an allocation begins a new block of its stack
 * store, the child is aborted with SIGKILL before it can become the program.
 */
long spawn_program(const spawned_program *program);

#endif
