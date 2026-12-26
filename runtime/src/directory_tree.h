#ifndef RUNTIME_DIRECTORY_TREE_H
#define RUNTIME_DIRECTORY_TREE_H

#include <stddef.h>
#include <stdint.h>

#include "spisor/status.h"

/** An entry as it stands itself, never following a link: a link is neither a directory nor a file. */
typedef struct runtime_directory_entry {
    char *name;
    int is_directory;
    int is_file;
} runtime_directory_entry;

typedef struct runtime_directory_listing {
    runtime_directory_entry *entries;
    size_t count;
} runtime_directory_listing;

/**
 * Fills listing with the entries directly inside path, sorted by name, "." and ".." left out. A
 * path that does not exist lists as empty. SPISOR_REFUSED when the directory exists but cannot be
 * read and SPISOR_OUT_OF_MEMORY when memory runs out, both leaving listing empty.
 */
spisor_status runtime_list_directory(const char *path, runtime_directory_listing *listing);

void runtime_free_directory_listing(runtime_directory_listing *listing);

/**
 * Deletes path and everything under it. A path that does not exist counts as removed. SPISOR_OK when
 * nothing is left at path afterwards, SPISOR_REFUSED when something is, SPISOR_OUT_OF_MEMORY when memory
 * runs out, which may leave the tree partly removed.
 *
 * @implNote A symbolic link, or on Windows any reparse point, is removed itself and never followed,
 * so a link inside a host's own folder cannot lead the deletion out of it.
 */
spisor_status runtime_remove_tree(const char *path);

typedef enum runtime_entry_kind {
    RUNTIME_ENTRY_MISSING,
    RUNTIME_ENTRY_DIRECTORY,
    RUNTIME_ENTRY_OTHER,
    RUNTIME_ENTRY_UNKNOWN,
    RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY
} runtime_entry_kind;

/**
 * What stands at path itself, never following a link: a symbolic link, or on Windows any reparse
 * point, is OTHER whatever it points at. UNKNOWN when the OS would not say, PROBE_OUT_OF_MEMORY when
 * memory ran out asking.
 */
runtime_entry_kind runtime_probe_entry(const char *path);

/**
 * As runtime_probe_entry, but of what a link at path leads to: a link to a folder is DIRECTORY, a dangling one
 * MISSING.
 */
runtime_entry_kind runtime_probe_followed(const char *path);

/**
 * Whether a real file stands at path itself, never following a link: a symbolic link, or on Windows any reparse
 * point, is no real file whatever it points at.
 */
int runtime_is_real_file(const char *path);

typedef enum runtime_entry_outcome {
    RUNTIME_ENTRY_DONE,
    RUNTIME_ENTRY_EXISTS,
    RUNTIME_ENTRY_KEPT,
    RUNTIME_ENTRY_FAILED,
    RUNTIME_ENTRY_OUT_OF_MEMORY
} runtime_entry_outcome;

/** Every outcome below answers OUT_OF_MEMORY, having changed nothing, when memory runs out. */

/**
 * Creates path as a new file holding length bytes, executable by its owner on POSIX when asked.
 * EXISTS when anything, a link or a file being deleted that something still holds open included, already
 * stands at path, which is left untouched; DONE when created. The parent must exist.
 */
runtime_entry_outcome runtime_create_new_file(const char *path, const uint8_t *bytes, size_t length, int executable);

/** runtime_create_new_file, the new file on POSIX with the rights of the one at like, from its first byte on. */
runtime_entry_outcome runtime_create_file_like(const char *path, const uint8_t *bytes, size_t length,
                                               const char *like);

/** Has the owner, and on POSIX whoever may read the file at path, run it, or nobody: whether that is so then. */
int runtime_set_executable(const char *path, int executable);

/** Creates the directory path itself, never its parents. DONE when a directory stands there afterwards. */
runtime_entry_outcome runtime_create_directory(const char *path);

/**
 * Deletes the file or link at path, never following a link. DONE when nothing is left at path, KEPT
 * when a real directory stands there, which is left.
 */
runtime_entry_outcome runtime_remove_file_entry(const char *path);

/** The removal of one path, prepared while memory lasts, so that carrying it out needs none. */
typedef struct runtime_file_removal runtime_file_removal;

/** The removal of path, freed with runtime_free_file_removal; NULL when memory runs out. */
runtime_file_removal *runtime_prepare_file_removal(const char *path);

/** Does what runtime_remove_file_entry does to the path of removal, allocating nothing. */
runtime_entry_outcome runtime_carry_out_file_removal(const runtime_file_removal *removal);

void runtime_free_file_removal(runtime_file_removal *removal);

/**
 * Deletes path when it is a real, empty directory. DONE when nothing is left at path, KEPT when it
 * holds anything or is not a real directory (a link to one included), which is left.
 */
runtime_entry_outcome runtime_remove_empty_directory(const char *path);

#endif
