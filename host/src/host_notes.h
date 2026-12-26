#ifndef SPISOR_HOST_NOTES_H
#define SPISOR_HOST_NOTES_H

#include "cJSON.h"

/**
 * Names on standard error what the rows of an install's hosts tell of a written entry, and of a native host's whatever
 * it is: a file left beside it or as the user changed it, an application that is missing.
 */
void host_say_notes(const cJSON *hosts);

#endif
