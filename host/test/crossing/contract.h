#ifndef HOST_TEST_CROSSING_CONTRACT_H
#define HOST_TEST_CROSSING_CONTRACT_H

/**
 * @file
 * The contract of `crossing.words`, the smallest one holding each thing a call between two layers can carry: an answer
 * with storage, a refusal, a stream read behind a handle, and a read that waits until a cancel from another call ends
 * it. The library publishing it implements none; provider.c does.
 */

#include <stdint.h>

#include "spisor/status.h"

#if defined(_WIN32)
#define CROSSING_API __declspec(dllexport)
#else
#define CROSSING_API __attribute__((visibility("default")))
#endif

/** A stream of numbered words, the provider's until release_stream. It is read by one thread at a time. */
typedef struct crossing_stream crossing_stream;

/** What greet answers. First shape ends at `storage`. */
typedef struct crossing_greeting {
    uint32_t size;
    const char *text;
    void *storage;
} crossing_greeting;

/**
 * The contract. First shape ends at `release_refusal`.
 *
 * @revision 1
 */
typedef struct crossing_words_definition {
    uint32_t size;
    void *context;
    /** Greets `name`; REFUSED for an empty one. */
    spisor_status (*greet)(void *context, const char *name, crossing_greeting *greeting, spisor_refusal *refusal);
    /**
     * Opens a stream of `length` words that ends after them, or, with `ends` 0, stays open for a word that never comes.
     * `token` names the stream to cancel until it is released.
     */
    spisor_status (*open)(void *context, uint32_t token, uint32_t length, uint32_t ends, crossing_stream **stream);
    /**
     * The number of the stream's next word, from 1; NONE at its end; REFUSED once it is cancelled. @blocking it waits
     * for the word.
     */
    spisor_status (*next)(void *context, crossing_stream *stream, uint32_t *word, spisor_refusal *refusal);
    /** Makes a `next` waiting on the stream of `token`, and every later one, refuse; an unknown token does nothing. */
    spisor_status (*cancel)(void *context, uint32_t token);
    void (*release_greeting)(void *context, crossing_greeting *greeting);
    void (*release_stream)(void *context, crossing_stream *stream);
    void (*release_refusal)(void *context, spisor_refusal *refusal);
} crossing_words_definition;

#endif
