#ifndef SPISOR_QUIET_TEXT_H
#define SPISOR_QUIET_TEXT_H

#include <stddef.h>

/**
 * What is kept of a stream a quiet run takes: its first `most_bytes`, or with `keeps_last` its last, `is_cut` once any
 * byte was dropped. `bytes`, freed by whoever asked for the run, is ended by a NUL.
 */
typedef struct spisor_quiet_text {
    size_t most_bytes;
    int keeps_last;
    char *bytes;
    size_t length;
    size_t capacity;
    int is_cut;
    int is_out_of_memory;
} spisor_quiet_text;

/** Takes the next length bytes of the stream; once memory ran out it takes none, and says so. */
void spisor_quiet_text_take(spisor_quiet_text *text, const char *bytes, size_t length);

/** Ends the text, also one that took nothing: 1, also for NULL, or 0 with the text freed when memory ran out. */
int spisor_quiet_text_end(spisor_quiet_text *text);

#endif
