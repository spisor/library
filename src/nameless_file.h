#ifndef SPISOR_NAMELESS_FILE_H
#define SPISOR_NAMELESS_FILE_H

#include "quiet_process.h"

/**
 * An empty file in the system's temporary folder that is gone with the last process that holds it: the end a child writes
 * to, inherited on Windows and closed on exec elsewhere, and one that reads it from its start. 0 with neither open and
 * the system's reason in *error.
 */
int spisor_open_nameless_file(spisor_stream *write_end, spisor_stream *read_end, unsigned long *error);

/** How many bytes the file holds now, 0 where the system does not say. */
uint64_t spisor_nameless_file_bytes(spisor_stream read_end);

#endif
