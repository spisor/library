#ifndef HOST_TEST_SESSION_NUMBERS_H
#define HOST_TEST_SESSION_NUMBERS_H

/** @file The contract of `session.numbers`, which numbers_plugin.c provides in one layer and consumes in another. */

#include <stdint.h>

#include "spisor/status.h"

#if defined(_WIN32)
#define SESSION_NUMBERS_API __declspec(dllexport)
#else
#define SESSION_NUMBERS_API __attribute__((visibility("default")))
#endif

/**
 * The contract. First shape ends at `double_number`.
 *
 * @revision 1
 */
typedef struct session_numbers_definition {
    uint32_t size;
    void *context;
    /** Answers twice `number`, and the process that answered it. */
    spisor_status (*double_number)(void *context, uint32_t number, uint32_t *doubled, uint32_t *process);
} session_numbers_definition;

#endif
