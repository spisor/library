#include "cache_sweep.h"
#include "active_set.h"
#include "allocation.h"

#include <stdlib.h>
#include <string.h>

#include "boot_stub.h"
#include "cache_folders.h"
#include "cache_installed.h"
#include "cache_marker.h"
#include "cache_place.h"
#include "cache_references.h"
#include "refusal_json.h"
#include "catalog_semver.h"
#include "directory_tree.h"
#include "file_times.h"
#include "holders.h"
#include "identity.h"
#include "run_result.h"
#include "host_path.h"
#include "spisor/file.h"

#define ABANDONED_AFTER_MILLISECONDS (24.0 * 3600000.0)

/** What one sweep reads and dooms, and whether memory ran out while it judged a version, which keeps every one. */
typedef struct sweep_scope {
    const char *cache;
    const cJSON *referenced;
    double now;
    cJSON *doomed;
    int out_of_memory;
} sweep_scope;

static int is_referenced(sweep_scope *scope, const char *id, const char *version) {
    const char *parts[3] = {id, "@", version};
    char *name = spisor_joined_text(parts, 3);
    scope->out_of_memory |= name == NULL;
    int referenced = name == NULL || cJSON_GetObjectItemCaseSensitive(scope->referenced, name) != NULL;
    spisor_memory_release(name);
    return referenced;
}

/** Records id@version (for platform, when given) as one to remove; 0 when memory runs out. */
static int doom(sweep_scope *scope, const char *id, const char *version, const char *platform) {
    cJSON *entry = cJSON_CreateArray();
    int added = entry != NULL && cJSON_AddItemToArray(entry, cJSON_CreateString(id)) &&
                cJSON_AddItemToArray(entry, cJSON_CreateString(version)) &&
                (platform == NULL || cJSON_AddItemToArray(entry, cJSON_CreateString(platform)));
    if (!added || !cJSON_AddItemToArray(scope->doomed, entry)) {
        cJSON_Delete(entry);
        return 0;
    }
    return 1;
}

/** semver's newest; of versions that compare equal, the last listed wins. */
static const char *newest_of(const cJSON *versions) {
    const char *newest = NULL;
    for (const cJSON *version = versions->child; version != NULL; version = version->next) {
        if (newest == NULL || runtime_catalog_compare_versions(version->valuestring, newest) >= 0) {
            newest = version->valuestring;
        }
    }
    return newest;
}

static int doom_unkept(sweep_scope *scope, const cJSON *installed, const char *platform) {
    int doomed = installed != NULL;
    for (const cJSON *id = doomed ? installed->child : NULL; doomed && id != NULL; id = id->next) {
        const char *rollback = newest_of(id);
        for (const cJSON *version = id->child; doomed && version != NULL; version = version->next) {
            if (strcmp(version->valuestring, rollback) != 0 && !is_referenced(scope, id->string, version->valuestring)) {
                doomed = doom(scope, id->string, version->valuestring, platform);
            }
        }
    }
    return doomed;
}

static int is_abandoned(sweep_scope *scope, const char *const *segments, size_t count) {
    char *directory = runtime_joined_segments(segments, count);
    runtime_cache_presence presence = directory == NULL ? RUNTIME_CACHE_PRESENCE_OUT_OF_MEMORY
                                                        : runtime_cache_has_marker(directory);
    scope->out_of_memory |= presence == RUNTIME_CACHE_PRESENCE_OUT_OF_MEMORY;
    double newest = 0;
    int abandoned = presence == RUNTIME_CACHE_NOT_PRESENT &&
                    runtime_newest_change(directory, &newest) && scope->now - newest > ABANDONED_AFTER_MILLISECONDS;
    spisor_memory_release(directory);
    return abandoned;
}

/** Dooms each unmarked folder under the segments a day untouched and not referenced; depth 2 for bundles, 3 for libraries. */
static int doom_abandoned(sweep_scope *scope, const char **segments, size_t count, size_t depth) {
    cJSON *names = runtime_cache_folder_names(segments, count);
    int doomed = names != NULL;
    for (const cJSON *name = doomed ? names->child : NULL; doomed && name != NULL; name = name->next) {
        segments[count] = name->valuestring;
        if (count + 1 < depth + 2) {
            doomed = doom_abandoned(scope, segments, count + 1, depth);
        } else if (is_abandoned(scope, segments, count + 1)) {
            char *key = runtime_item_key_of_folder(segments[2]);
            doomed = key != NULL && (is_referenced(scope, key, segments[3]) ||
                                     doom(scope, key, segments[3], depth == 3 ? segments[4] : NULL));
            spisor_memory_release(key);
        }
    }
    cJSON_Delete(names);
    return doomed;
}

static int doom_bundles(sweep_scope *scope) {
    cJSON *installed = runtime_cache_marked_bundles(scope->cache);
    int doomed = doom_unkept(scope, installed, NULL);
    cJSON_Delete(installed);
    const char *segments[5] = {scope->cache, "bundles", NULL, NULL, NULL};
    return doomed && doom_abandoned(scope, segments, 2, 2);
}

static int doom_libraries(sweep_scope *scope) {
    cJSON *platforms = runtime_cache_library_platforms(scope->cache);
    int doomed = platforms != NULL;
    for (const cJSON *platform = doomed ? platforms->child : NULL; doomed && platform != NULL; platform = platform->next) {
        cJSON *installed = runtime_cache_marked_libraries(scope->cache, platform->valuestring);
        doomed = doom_unkept(scope, installed, platform->valuestring);
        cJSON_Delete(installed);
    }
    cJSON_Delete(platforms);
    const char *segments[5] = {scope->cache, "libraries", NULL, NULL, NULL};
    return doomed && doom_abandoned(scope, segments, 2, 3);
}

/** Resolves each step from root, checking each lies strictly inside the one before; NULL when one escapes. */
static char *contained(const char *root, const char *const *steps, size_t count, char **parent) {
    char *at = runtime_cache_resolve(root, NULL, 0);
    *parent = NULL;
    for (size_t index = 0; at != NULL && index < count; index++) {
        char *next = runtime_cache_resolve(at, &steps[index], 1);
        int inside = next != NULL && runtime_cache_is_strictly_inside(at, next);
        spisor_memory_release(*parent);
        *parent = at;
        at = inside ? next : NULL;
        if (!inside) {
            spisor_memory_release(next);
        }
    }
    return at;
}

/** @implNote A version that cannot be removed (a file another process holds open on Windows) is skipped for the next sweep. */
static spisor_status remove_doomed(const char *cache, const cJSON *entry) {
    int unfit = 0;
    char *folder = runtime_item_folder(cJSON_GetArrayItem(entry, 0)->valuestring, &unfit);
    const char *steps[3] = {folder, cJSON_GetArrayItem(entry, 1)->valuestring,
                            cJSON_GetArraySize(entry) == 3 ? cJSON_GetArrayItem(entry, 2)->valuestring : NULL};
    size_t count = steps[2] == NULL ? 2 : 3;
    const char *root_segments[2] = {cache, count == 3 ? "libraries" : "bundles"};
    char *root = runtime_joined_segments(root_segments, 2);
    char *parent = NULL;
    char *directory = root == NULL || folder == NULL ? NULL : contained(root, steps, count, &parent);
    spisor_status removed = directory == NULL ? SPISOR_OUT_OF_MEMORY : runtime_remove_tree(directory);
    if (removed == SPISOR_OK && count == 3 &&
        runtime_remove_empty_directory(parent) == RUNTIME_ENTRY_OUT_OF_MEMORY) {
        removed = SPISOR_OUT_OF_MEMORY;
    }
    spisor_memory_release(directory);
    spisor_memory_release(parent);
    spisor_memory_release(root);
    spisor_memory_release(folder);
    return removed;
}

static cJSON *removed_name(const cJSON *entry) {
    const char *parts[5] = {cJSON_GetArrayItem(entry, 0)->valuestring, "@", cJSON_GetArrayItem(entry, 1)->valuestring,
                            " for ", cJSON_GetArraySize(entry) == 3 ? cJSON_GetArrayItem(entry, 2)->valuestring : ""};
    char *name = spisor_joined_text(parts, cJSON_GetArraySize(entry) == 3 ? 5 : 3);
    cJSON *removed = name == NULL ? NULL : cJSON_CreateString(name);
    spisor_memory_release(name);
    return removed;
}

static cJSON *remove_all(const char *cache, const cJSON *doomed) {
    cJSON *removed = cJSON_CreateArray();
    for (const cJSON *entry = removed == NULL ? NULL : doomed->child; entry != NULL; entry = entry->next) {
        spisor_status status = remove_doomed(cache, entry);
        if (status == SPISOR_OUT_OF_MEMORY ||
            (status == SPISOR_OK && !cJSON_AddItemToArray(removed, removed_name(entry)))) {
            cJSON_Delete(removed);
            return NULL;
        }
    }
    return removed;
}

/** Whether a file of that name is one of a results folder, each of which is over once it was read. */
static int is_any_file(const char *name) {
    return name[0] != 0;
}

/** Whether a file of that name is one that who takes a lock in the processes folder leaves when ended meanwhile. */
static int is_left_of_a_lock(const char *name) {
    const char *ending = strrchr(name, '.');
    return ending != NULL && (strcmp(ending, ".new") == 0 || strcmp(ending, ".stale") == 0);
}

static int is_abandoned_file(const char *path, double now, int *out_of_memory) {
    double changed = 0;
    return runtime_own_change(path, &changed, out_of_memory) && now - changed > ABANDONED_AFTER_MILLISECONDS;
}

/**
 * Removes each file directly inside the folder of state whose name is_swept and a day untouched; 0 when memory runs out.
 *
 * @implNote A folder that is a link is left alone, so a sweep never deletes outside the state place.
 */
static int remove_abandoned_files(const char *state, const char *name, int (*is_swept)(const char *name), double now) {
    const char *segments[2] = {state, name};
    char *folder = runtime_joined_segments(segments, 2);
    runtime_entry_kind kind = folder == NULL ? RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY : runtime_probe_entry(folder);
    runtime_directory_listing listing = {NULL, 0};
    int listed = kind != RUNTIME_ENTRY_DIRECTORY || runtime_list_directory(folder, &listing) != SPISOR_OUT_OF_MEMORY;
    int swept = kind != RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY && listed;
    for (size_t index = 0; swept && index < listing.count; index++) {
        const char *file[2] = {folder, listing.entries[index].name};
        int concerns = listing.entries[index].is_file && is_swept(file[1]);
        char *path = concerns ? runtime_joined_segments(file, 2) : NULL;
        int out_of_memory = concerns && path == NULL;
        if (path != NULL && is_abandoned_file(path, now, &out_of_memory)) {
            out_of_memory = runtime_remove_file_entry(path) == RUNTIME_ENTRY_OUT_OF_MEMORY;
        }
        swept = !out_of_memory;
        spisor_memory_release(path);
    }
    runtime_free_directory_listing(&listing);
    spisor_memory_release(folder);
    return swept;
}

/** Whether the record of what is in use can tell which versions are; one that cannot be read tells of none. */
static int knows_what_is_in_use(const char *cache, int *out_of_memory) {
    cJSON *set = NULL;
    runtime_set_presence presence = runtime_open_active_set(cache, &set);
    cJSON_Delete(set);
    *out_of_memory = presence == RUNTIME_SET_OUT_OF_MEMORY;
    return presence == RUNTIME_SET_READ || presence == RUNTIME_SET_ABSENT;
}

/** Removes each spisor-boot an install set aside while it ran, but for one that still runs; 0 when memory runs out. */
static int remove_starters_set_aside(const char *cache) {
    char *starter = runtime_boot_stub_path(cache);
    if (starter != NULL) {
        spisor_remove_set_aside(starter);
    }
    spisor_memory_release(starter);
    return starter != NULL;
}

cJSON *runtime_cache_sweep_versions(const char *cache, const char *state, double now) {
    int out_of_memory = 0;
    if (!remove_starters_set_aside(cache)) {
        return NULL;
    }
    if (!knows_what_is_in_use(cache, &out_of_memory)) {
        return out_of_memory ? NULL : cJSON_CreateArray();
    }
    int has_newer = 0;
    cJSON *referenced = runtime_cache_referenced(cache, state, now, &has_newer);
    if (referenced != NULL && has_newer) {
        cJSON_Delete(referenced);
        return cJSON_CreateArray();
    }
    sweep_scope scope = {cache, referenced, now, cJSON_CreateArray(), 0};
    cJSON *removed = NULL;
    if (referenced != NULL && scope.doomed != NULL && doom_bundles(&scope) && doom_libraries(&scope) &&
        !scope.out_of_memory) {
        removed = remove_all(cache, scope.doomed);
    }
    if (removed != NULL && !(remove_abandoned_files(state, RUNTIME_RESULTS_FOLDER, is_any_file, now) &&
                             remove_abandoned_files(state, RUNTIME_PROCESSES_FOLDER, is_left_of_a_lock, now))) {
        cJSON_Delete(removed);
        removed = NULL;
    }
    cJSON_Delete(scope.doomed);
    cJSON_Delete(referenced);
    return removed;
}
