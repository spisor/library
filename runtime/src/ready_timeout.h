#ifndef RUNTIME_READY_TIMEOUT_H
#define RUNTIME_READY_TIMEOUT_H

#define RUNTIME_READY_TIMEOUT_MILLISECONDS 10000u

/**
 * How long a launch waits for its session host to publish that it is ready.
 *
 * @implNote Ten seconds, except in the test build of this file, which takes SPISOR_TEST_READY_TIMEOUT
 * milliseconds from the environment; no argument or setting reaches it, so nothing a user passes shortens it.
 */
unsigned runtime_ready_timeout_milliseconds(void);

/**
 * How long a wait of milliseconds between two tries of a layer is.
 *
 * @implNote As long as it says, except in the test build, where SPISOR_TEST_HURRY in the environment divides it, as it
 * does the time between two turns of a layer whose runtime was built for that (library_load.c).
 */
double runtime_wait_of(double milliseconds);

#endif
