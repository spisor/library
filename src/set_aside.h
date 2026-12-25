#ifndef SPISOR_SET_ASIDE_H
#define SPISOR_SET_ASIDE_H

#include "spisor/status.h"

/**
 * SPISOR_OK when nothing stands at path while spisor_replace_file set something aside there, which a process ended
 * between setting the old one aside and moving the new one in leaves; else SPISOR_REFUSED, as always but on Windows, or
 * SPISOR_OUT_OF_MEMORY when memory runs out.
 */
spisor_status spisor_is_only_set_aside(const char *path);

/** Moves the newest file set aside back to path when spisor_is_only_set_aside: SPISOR_OK when it did, else as that. */
spisor_status spisor_restore_set_aside(const char *path);

#endif
