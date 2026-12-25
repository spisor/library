#ifndef HOST_TEST_SESSION_NUMBERS_LATER_H
#define HOST_TEST_SESSION_NUMBERS_LATER_H

/** @file `session.numbers` as a later version of its library publishes it, whose fingerprint differs from numbers.h's. */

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
    /** Answers twice `number`, the process that answered it, and how often it answered. */
    spisor_status (*double_number)(void *context, uint32_t number, uint32_t *doubled, uint32_t *process,
                                   uint32_t *answers);
} session_numbers_definition;

#endif
