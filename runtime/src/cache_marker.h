#ifndef RUNTIME_CACHE_MARKER_H
#define RUNTIME_CACHE_MARKER_H

#include "cJSON.h"
#include "spisor/status.h"
#include "work_end.h"

/** The file an install writes last, so its presence means every file it names was stored and verified. */
#define RUNTIME_INSTALL_MARKER ".stored.json"

/**
 * The marker spisor-host's version holds beside its own, and every version installed by a spisor-host before 0.2.0.
 *
 * @implNote A spisor-boot from before looks for this file before it starts spisor-host, and one stands until the first
 * install that replaces it. The other items go without it, so a spisor-host from before does not see, and never runs,
 * what an install stores while it is still the one in use.
 */
#define RUNTIME_BOOTED_MARKER ".installed.json"

/** What a check of a version's folder found. */
typedef enum runtime_cache_presence {
    RUNTIME_CACHE_NOT_PRESENT = 0,
    RUNTIME_CACHE_PRESENT = 1,
    RUNTIME_CACHE_PRESENCE_OUT_OF_MEMORY = 2
} runtime_cache_presence;

/** {<file>: <SHA-256>} as directory's completion marker names them; NULL for no readable marker, or out of memory. */
cJSON *runtime_cache_marked_hashes(const char *directory, int *out_of_memory);

/** runtime_cache_marked_hashes, or what a RUNTIME_BOOTED_MARKER alone names of a version installed before 0.2.0. */
cJSON *runtime_cache_installed_hashes(const char *directory, int *out_of_memory);

/**
 * Whether version of the bundle id, installed in cache, counts as such from now on: one that a spisor-host before
 * 0.2.0 stored gets this one's marker too. 0 also when it is not installed, and with *out_of_memory set when memory
 * runs out.
 */
int runtime_cache_take_over(const char *cache, const char *id, const char *version, int *out_of_memory);

/** Whether key names one of the markers in any case, as Windows and macOS take .STORED.json for the same file. */
int runtime_cache_is_marker_key(const char *key);

/** Whether directory holds a readable completion marker, without re-hashing the files it names. */
runtime_cache_presence runtime_cache_has_marker(const char *directory);

/**
 * Whether directory holds a readable completion marker and every file it names is present inside
 * directory, without re-hashing them.
 *
 * @implNote A sweep that removes a version while an install of it is completing can leave the marker
 * behind its files, so a marker alone does not mean the version can run.
 */
runtime_cache_presence runtime_cache_has_files(const char *directory);

/**
 * Writes directory's completion marker naming hashes, an object of file keys to SHA-256s, and sizes, an
 * object of the same keys to byte counts, as JSON.stringify({files, sizes}, null, 2) and a newline: OK;
 * REFUSED when it could not be written; OUT_OF_MEMORY, having written nothing.
 *
 * @implNote Written beside its name and renamed; when the rename fails because another host sharing the
 * cache holds the marker it just wrote, a marker already holding these bytes is accepted.
 */
spisor_status runtime_cache_write_marker(const char *directory, const cJSON *hashes, const cJSON *sizes);

/** runtime_cache_write_marker's text as the RUNTIME_BOOTED_MARKER, which spisor-host's version alone gets, first. */
spisor_status runtime_cache_write_booted_marker(const char *directory, const cJSON *hashes, const cJSON *sizes);

/**
 * Whether the version in directory finished installing and every file still has its recorded hash:
 * {kind: absent}, {kind: intact} or {kind: damaged, detail, fix, file?}. NULL when memory runs out.
 */
cJSON *runtime_cache_check_version(const char *directory);

/** runtime_cache_check_version that stops once until says so, answering {kind: unread} then. */
cJSON *runtime_cache_check_version_until(const char *directory, const runtime_work_end *until);

/**
 * runtime_cache_check_version's answer from sizes alone: whether the marker is readable and every file it
 * names is present inside directory with the size its install recorded, a marker recording none being
 * damaged; NULL when memory runs out.
 *
 * @implNote A start runs this rather than hashing: hashing every file of spisor-host's version cost each
 * SessionStart about 55 ms on Windows. A same-size corruption is left to install, update and status,
 * which hash.
 */
cJSON *runtime_cache_check_version_sizes(const char *directory);

#endif
