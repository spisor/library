#ifndef RUNTIME_CACHE_INSTALL_H
#define RUNTIME_CACHE_INSTALL_H

#include "cJSON.h"
#include "download/cancel.h"
#include "fetch_many.h"
#include "lock_wait.h"

/**
 * Installs version of the catalog item id into cache for platform, answering {id, version, directory,
 * fetched, cached}. A refusal answers NULL with *refusal set to its {message, fix}; NULL with *refusal
 * NULL means memory ran out. A stop, NULL for none, may be stopped from any thread: what is being fetched then ends at
 * once, refused, and a version that was not complete before is left without the files fetched for it. servers, or NULL, is
 * what the call knows of the servers of its files.
 *
 * @implNote The catalog schema already refuses escaping ids and file keys; every destination is resolved
 * and checked again because cache.install takes any item, not only one catalog.read produced.
 */
cJSON *runtime_cache_install_version(const char *cache, const char *id, const cJSON *item, const char *version,
                                     const char *platform, download_cancel *stop, runtime_failing_servers *servers,
                                     cJSON **refusal);

/**
 * Whether version of id is not installed for platform, or with the very files the catalog item lists: 0 with *refusal
 * set naming both when it is installed with others, as a version number never stands for two contents, or with it NULL
 * when memory runs out. An install that never completed counts as none, and one for another platform as the same.
 */
int runtime_cache_is_as_installed(const char *cache, const char *id, const cJSON *item, const char *version,
                                  const char *platform, cJSON **refusal);

/** An install with every file stored and its answer built, its completion marker not yet written. */
typedef struct runtime_cache_installation runtime_cache_installation;

/**
 * runtime_cache_install_version up to its completion marker, which it does not write, so a caller can take its own
 * answer's storage first. cache, id, version and stop are borrowed for the installation's life. NULL as that function answers it.
 */
runtime_cache_installation *runtime_cache_store_version(const char *cache, const char *id, const cJSON *item,
                                                        const char *version, const char *platform,
                                                        download_cancel *stop, runtime_failing_servers *servers,
                                                        cJSON **refusal);

/** {id, version, directory, fetched, cached}, owned by the installation. */
const cJSON *runtime_cache_installation_answer(const runtime_cache_installation *installation);

/** {<file>: <SHA-256>} and {<file>: <bytes>} of the files stored, owned by the installation. */
const cJSON *runtime_cache_installation_hashes(const runtime_cache_installation *installation);
const cJSON *runtime_cache_installation_sizes(const runtime_cache_installation *installation);

/** A bundle whose files an installation stored, as it said them, its completion marker left out. */
typedef struct runtime_cache_stored_version {
    const char *cache;
    const char *directory;
    const char *id;
    const char *version;
    const cJSON *hashes;
    const cJSON *sizes;
} runtime_cache_stored_version;

/**
 * Writes the completion marker of what was stored earlier, once every file of it is found to be as it was then: 1, or 0
 * with *refusal set, or with it NULL when memory runs out. `stop`, NULL for none, ends a wait for the lock of the markers.
 *
 * @implNote A marker is written, and unmarked files are taken back, under one lock of the cache, each after a look at what
 * the other left, so that no version ends up marked with files missing. It is held for a moment and waited for no longer than
 * lock_wait.h says.
 */
int runtime_cache_mark_stored(const runtime_cache_stored_version *stored, download_cancel *stop, cJSON **refusal);

/**
 * Removes the files of fetched, the names an installation's answer gives, from directory, and the folders this leaves
 * empty. 1, or 0 when the lock of the markers was still held once wait was over, so that they stay, unmarked, until this is
 * called again or a sweep comes.
 *
 * @implNote Does nothing once directory has a marker, for which it takes no lock: what was fetched then only mended a version
 * that something may run, or another install completed it.
 */
int runtime_cache_take_back(const char *cache, const char *directory, const cJSON *fetched,
                             const runtime_lock_wait *wait);

/** Writes the completion marker: 1, or 0 with *refusal set, or with it NULL when memory ran out. */
int runtime_cache_mark_installation(const runtime_cache_installation *installation, cJSON **refusal);

/** Marks installation complete and frees it, answering as runtime_cache_install_version does; NULL passes through. */
cJSON *runtime_cache_finish_installation(runtime_cache_installation *installation, cJSON **refusal);

void runtime_cache_free_installation(runtime_cache_installation *installation);

#endif
