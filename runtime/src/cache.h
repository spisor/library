#ifndef RUNTIME_CACHE_H
#define RUNTIME_CACHE_H

#include "cJSON.h"
#include "cache_install.h"

/**
 * @file
 * The cache service's functions, for runtime's own callers: each answers its result, or NULL with *refusal set to
 * {message, fix}, or with it NULL when memory runs out. A NULL platform is this machine's.
 */

/**
 * What cache's install stores: the catalog item `id` as catalog.read answered it, at `version`, for `platform`,
 * with what the call knows of the `servers` of its files, or NULL.
 */
typedef struct runtime_cache_install_request {
    const char *cache;
    const char *id;
    const cJSON *item;
    const char *version;
    const char *platform;
    /** Has it end early, as runtime_cache_install_version says; NULL for none. */
    download_cancel *stop;
    runtime_failing_servers *servers;
} runtime_cache_install_request;

/**
 * cache's install: stores every file the item's version lists for
 * platform at cache/bundles/id/version/, or for a library at
 * cache/libraries/id/version/platform/, and answers {id, version, directory, fetched, cached}. A file
 * already stored with its hash is not fetched again.
 *
 * @implNote Every destination is checked before anything is written, and the completion marker
 * .stored.json is written last, so a refusal part way leaves no version anything runs; the next
 * install of the same version stores only what is still missing.
 *
 * Stops short of the completion marker, for runtime_cache_mark_installation to write once the caller's answer
 * stands; runtime_cache_finish_installation writes it at once. The request outlives the installation.
 */
runtime_cache_installation *runtime_cache_install_storing(const runtime_cache_install_request *request,
                                                          cJSON **refusal);

/**
 * cache's installed: answers {bundles, libraries}, each id's versions whose install
 * completed and whose recorded files are all present, read from the folder names and markers on disk
 * without re-hashing; libraries for platform.
 */
cJSON *runtime_cache_installed(const char *cache, const char *platform, cJSON **refusal);

/**
 * cache's check: answers, for an installed version's directory, {kind: absent} with no completion marker,
 * {kind: intact} when every
 * file the marker names still has its recorded hash, and {kind: damaged, detail, fix, file?} otherwise.
 * Local and network-free, so a host can afford it on every load.
 */
cJSON *runtime_cache_check(const char *directory, cJSON **refusal);

/**
 * cache's damaged: answers {damaged: [{id, version, detail, fix, file?}]}, every installed
 * bundle version and every library version for platform that a start would
 * refuse on its sizes or whose files no longer carry their hashes. Local and network-free, but it hashes
 * every installed file, so status runs it and a start does not.
 */
cJSON *runtime_cache_damaged(const char *cache, const char *platform, cJSON **refusal);

/**
 * cache's locate: answers {located, problems}: for each plugins id at the version it maps
 * to, in id order, where that version is installed with its plugin.json and the entry it names, or the
 * problem that stops it running (files not at their recorded sizes, or plugin.json naming another
 * version). A version that is not installed is in neither. Checks sizes only, so a start can afford it.
 */
cJSON *runtime_cache_locate(const char *cache, const cJSON *plugins, cJSON **refusal);

/**
 * cache's sweep: deletes every bundle version, and every library version per platform,
 * that no reference file under state/bundles, no live run record under state/bundles/runs and no boot
 * hint under cache/hosts names, keeping each id's newest installed version as the rollback, and
 * answers {removed}.
 *
 * @implNote Runs under the registry lock. A version with no completion marker is left alone while
 * anything in it changed within the last day, since another host sharing the cache may be installing
 * it; older, it is a failed install. A version that cannot be removed is skipped for the next sweep.
 */
cJSON *runtime_cache_sweep(const char *cache, const char *state, cJSON **refusal);

#endif
