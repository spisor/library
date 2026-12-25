#include "cache_references.h"
#include "active_set.h"
#include "allocation.h"

#include <stdlib.h>
#include <string.h>

#include "boot_hint.h"
#include "cache_folders.h"
#include "cache_refusal.h"
#include "host_references.h"
#include "install_holds.h"
#include "install_run.h"
#include "kept_format.h"
#include "node_json_file.h"
#include "run_records.h"
#include "host_path.h"


static int add_reference(cJSON *referenced, const char *id, const char *version) {
    const char *parts[3] = {id, "@", version};
    char *name = runtime_cache_text(parts, 3);
    int added = name != NULL && (cJSON_GetObjectItemCaseSensitive(referenced, name) != NULL ||
                                 cJSON_AddTrueToObject(referenced, name) != NULL);
    spisor_memory_release(name);
    return added;
}

static int add_version_map(cJSON *referenced, const cJSON *versions) {
    int added = 1;
    for (const cJSON *member = versions == NULL ? NULL : versions->child; added && member != NULL; member = member->next) {
        added = !cJSON_IsString(member) || add_reference(referenced, member->string, member->valuestring);
    }
    return added;
}

static int add_hinted_libraries(cJSON *referenced, const cJSON *libraries) {
    int added = 1;
    for (const cJSON *library = libraries->child; added && library != NULL; library = library->next) {
        const cJSON *version = cJSON_GetObjectItemCaseSensitive(library, "version");
        added = add_reference(referenced, library->string, version->valuestring);
    }
    return added;
}

static cJSON *read_entry(const char *folder, const char *name, int *out_of_memory) {
    const char *segments[2] = {folder, name};
    char *path = runtime_joined_segments(segments, 2);
    *out_of_memory = path == NULL;
    cJSON *value = path == NULL ? NULL : runtime_read_node_json(path, out_of_memory);
    spisor_memory_release(path);
    return value;
}

static int add_hint(cJSON *referenced, const char *id, const cJSON *recorded) {
    int out_of_memory = 0;
    cJSON *hint = runtime_boot_hint_of(recorded, &out_of_memory);
    const cJSON *host = cJSON_GetObjectItemCaseSensitive(hint, "host");
    int added = !out_of_memory &&
                (hint == NULL || add_hinted_libraries(referenced, cJSON_GetObjectItemCaseSensitive(hint, "libraries"))) &&
                (!cJSON_IsString(host) || add_reference(referenced, id, host->valuestring));
    cJSON_Delete(hint);
    return added;
}

static int add_items(cJSON *referenced, const cJSON *items) {
    int added = 1;
    const cJSON *item;
    cJSON_ArrayForEach(item, items) {
        const char *version = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "version"));
        added = added && (version == NULL || add_reference(referenced, item->string, version));
    }
    return added;
}

/** Adds what the set in use names and the set before it, which stays until another takes this one's place. */
static int add_active_set(cJSON *referenced, const char *cache) {
    int out_of_memory = 0;
    cJSON *set = runtime_read_active_set(cache, &out_of_memory);
    int added = !out_of_memory && add_hint(referenced, RUNTIME_ECOSYSTEM_HOST_ID, set) &&
                add_items(referenced, cJSON_GetObjectItemCaseSensitive(set, "items")) &&
                add_items(referenced, cJSON_GetObjectItemCaseSensitive(set, "previous"));
    const cJSON *host;
    cJSON_ArrayForEach(host, cJSON_GetObjectItemCaseSensitive(set, "hosts")) {
        added = added && add_hint(referenced, host->string, host);
    }
    cJSON_Delete(set);
    return added;
}

static int add_host_references(cJSON *referenced, const char *folder, const char *name, int *has_newer) {
    int out_of_memory;
    cJSON *recorded = read_entry(folder, name, &out_of_memory);
    const cJSON *run = NULL;
    const cJSON *next = NULL;
    const cJSON *rollback = NULL;
    int added = !out_of_memory;
    *has_newer = *has_newer || !runtime_is_known_format(recorded);
    if (added && runtime_host_references_of(recorded, &run, &next, &rollback)) {
        added = add_version_map(referenced, run) && add_version_map(referenced, next) &&
                add_version_map(referenced, rollback);
    }
    cJSON_Delete(recorded);
    return added;
}

static int add_references(cJSON *referenced, const char *state, int *has_newer) {
    const char *segments[2] = {state, "bundles"};
    char *folder = runtime_joined_segments(segments, 2);
    cJSON *names = folder == NULL ? NULL : runtime_cache_json_names(segments, 2);
    int added = names != NULL;
    for (const cJSON *name = added ? names->child : NULL; added && name != NULL; name = name->next) {
        added = add_host_references(referenced, folder, name->valuestring, has_newer);
    }
    cJSON_Delete(names);
    spisor_memory_release(folder);
    return added;
}

static int add_live_runs(cJSON *referenced, const char *state, double now, int *has_newer) {
    int has_newer_run = 0;
    cJSON *runs = runtime_live_runs(state, now, &has_newer_run);
    *has_newer = *has_newer || has_newer_run;
    int added = runs != NULL;
    for (const cJSON *run = added ? runs->child : NULL; added && run != NULL; run = run->next) {
        added = add_version_map(referenced, run);
    }
    cJSON_Delete(runs);
    return added;
}

static int add_installs(cJSON *referenced, const char *state, double now, int *has_newer) {
    int has_newer_hold = 0;
    cJSON *installs = runtime_held_versions(state, now, &has_newer_hold);
    *has_newer = *has_newer || has_newer_hold;
    int added = installs != NULL;
    const cJSON *held;
    cJSON_ArrayForEach(held, installs) {
        added = added && add_version_map(referenced, held);
    }
    cJSON_Delete(installs);
    return added;
}

cJSON *runtime_cache_referenced(const char *cache, const char *state, double now, int *has_newer) {
    cJSON *referenced = cJSON_CreateObject();
    *has_newer = 0;
    if (referenced == NULL || !add_active_set(referenced, cache) || !add_references(referenced, state, has_newer) ||
        !add_live_runs(referenced, state, now, has_newer) ||
        !add_installs(referenced, state, now, has_newer)) {
        cJSON_Delete(referenced);
        return NULL;
    }
    return referenced;
}
