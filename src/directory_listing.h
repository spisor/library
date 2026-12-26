#ifndef SPISOR_DIRECTORY_LISTING_H
#define SPISOR_DIRECTORY_LISTING_H

#include <stddef.h>

#include "spisor/status.h"

/** An entry as it stands itself, never following a link: a link is neither a directory nor a file. */
typedef struct spisor_directory_entry {
    char *name;
    int is_directory;
    int is_file;
} spisor_directory_entry;

typedef struct spisor_directory_listing {
    spisor_directory_entry *entries;
    size_t count;
} spisor_directory_listing;

/**
 * Fills listing with the entries directly inside path, sorted by name, "." and ".." left out. A
 * path that does not exist lists as empty. SPISOR_REFUSED when the directory exists but cannot be
 * read and SPISOR_OUT_OF_MEMORY when memory runs out, both leaving listing empty.
 */
spisor_status spisor_list_directory(const char *path, spisor_directory_listing *listing);

void spisor_free_directory_listing(spisor_directory_listing *listing);

#endif
