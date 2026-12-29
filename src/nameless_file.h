#ifndef SPISOR_NAMELESS_FILE_H
#define SPISOR_NAMELESS_FILE_H

#include "quiet_process.h"

/**
 * An empty file in the system's temporary folder that is gone with the last process that holds it: the end a child writes
 * to, inherited on Windows and closed on exec elsewhere, and one that reads it from its start. 0 with neither open and
 * the system's reason in *error.
 */
int spisor_open_nameless_file(spisor_stream *write_end, spisor_stream *read_end, unsigned long *error);

/** Whether error, one spisor_open_nameless_file gave, is about the folder, not about this process. */
int spisor_is_nameless_file_refused_by_folder(unsigned long error);

/** The system's temporary folder as this process has it, in UTF-8 and freed; NULL when memory runs out. */
char *spisor_nameless_file_folder(void);

/** The variable that names another temporary folder. */
#if defined(_WIN32)
#define SPISOR_NAMELESS_FILE_VARIABLE "TMP"
#else
#define SPISOR_NAMELESS_FILE_VARIABLE "TMPDIR"
#endif

/** How many bytes the file holds now, 0 where the system does not say. */
uint64_t spisor_nameless_file_bytes(spisor_stream read_end);

#endif
