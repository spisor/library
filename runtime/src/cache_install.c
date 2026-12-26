#include "cache_install.h"
#include "allocation.h"

#include <stdlib.h>
#include <string.h>

#include "cache_folders.h"
#include "cache_marker.h"
#include "cache_place.h"
#include "cache_plan.h"
#include "refusal_json.h"
#include "cache_store.h"
#include "install_run.h"
#include "prepared_undo.h"
#include "spisor/file.h"
#include "stopping.h"

#define UNWRITABLE_FIX "free the cached file or point SPISOR_CACHE at a writable directory, then try again"

#define GONE_FIX "install it again"

#define OTHER_FILES_FIX                                                                                                \
    "nothing was changed: install from the catalog it came from, or from one that gives the changed files a version "  \
    "number of their own"

typedef struct install_record {
    cJSON *fetched;
    cJSON *cached;
    cJSON *hashes;
    cJSON *sizes;
} install_record;

static int add_name(cJSON *names, const char *key) {
    cJSON *name = cJSON_CreateString(key);
    return name != NULL && cJSON_AddItemToArray(names, name);
}

/** The store's refusal with its message prefixed by the file and the item, so a caller can say which failed. */
static cJSON *file_refusal(const char *key, const char *id, const char *version, cJSON *stored) {
    const cJSON *message = cJSON_GetObjectItemCaseSensitive(stored, "message");
    const cJSON *fix = cJSON_GetObjectItemCaseSensitive(stored, "fix");
    const char *parts[8] = {"file ", key, " of ", id, "@", version, ": ",
                            cJSON_IsString(message) ? message->valuestring : "it could not be stored"};
    cJSON *refusal = spisor_refusal_json(parts, 8, cJSON_IsString(fix) ? fix->valuestring : UNWRITABLE_FIX);
    cJSON_Delete(stored);
    return refusal;
}

static int store_one(const runtime_cache_placement *placement, const char *id, const char *version,
                     download_cancel *stop, install_record *record, cJSON **refusal) {
    cJSON *stored = NULL;
    runtime_cache_stored outcome = runtime_cache_store_file(placement->reference, placement->destination, stop, &stored);
    if (outcome == RUNTIME_CACHE_REFUSED) {
        *refusal = file_refusal(placement->key, id, version, stored);
        return 0;
    }
    if (outcome == RUNTIME_CACHE_OUT_OF_MEMORY) {
        return 0;
    }
    const cJSON *sha256 = cJSON_GetObjectItemCaseSensitive(placement->reference, "sha256");
    const cJSON *size = cJSON_GetObjectItemCaseSensitive(placement->reference, "size");
    return add_name(outcome == RUNTIME_CACHE_CACHED ? record->cached : record->fetched, placement->key) &&
           cJSON_AddStringToObject(record->hashes, placement->key, sha256->valuestring) != NULL &&
           cJSON_AddNumberToObject(record->sizes, placement->key, size->valuedouble) != NULL;
}

/** Whether every file of plan still stands; 0 with *refusal set, or with it NULL when memory runs out. */
static int is_whole(const runtime_cache_plan *plan, const char *id, const char *version, cJSON **refusal) {
    for (size_t index = 0; index < plan->count; index++) {
        spisor_file_presence presence = spisor_probe_file(plan->placements[index].destination);
        if (presence == SPISOR_FILE_PRESENT) {
            continue;
        }
        const char *parts[7] = {"file ", plan->placements[index].key, " of ", id, "@", version,
                                " was taken away while the others were stored"};
        *refusal = presence == SPISOR_FILE_OUT_OF_MEMORY ? NULL : spisor_refusal_json(parts, 7, GONE_FIX);
        return 0;
    }
    return 1;
}

/**
 * @implNote Written only after every file is stored and verified, so a refusal midway leaves no runnable
 * version. The version directory is made here only for a version of no files: storing a file made it
 * already, so a directory gone by now was swept away under the install, and remaking it would write a
 * marker naming files that are no longer there. Each file is looked for once more, since another install of the same
 * version takes its own away when it is stopped, which this one may have found stored.
 */
static int mark_complete(const runtime_cache_plan *plan, const char *id, const char *version,
                         const install_record *record, cJSON **refusal) {
    if (!is_whole(plan, id, version, refusal)) {
        return 0;
    }
    spisor_status status = plan->count > 0 ? SPISOR_OK : spisor_make_directories(plan->directory);
    if (status == SPISOR_OK && strcmp(id, RUNTIME_ECOSYSTEM_HOST_ID) == 0) {
        status = runtime_cache_write_booted_marker(plan->directory, record->hashes, record->sizes);
    }
    if (status == SPISOR_OK) {
        status = runtime_cache_write_marker(plan->directory, record->hashes, record->sizes);
    }
    if (status != SPISOR_REFUSED) {
        return status == SPISOR_OK;
    }
    const char *parts[7] = {"file " RUNTIME_INSTALL_MARKER " of ", id, "@", version, ": the completion marker in ",
                            plan->directory, " could not be written"};
    *refusal = spisor_refusal_json(parts, 7, UNWRITABLE_FIX);
    return 0;
}

static cJSON *answer_of(const runtime_cache_plan *plan, const char *id, const char *version, install_record *record) {
    cJSON *answer = cJSON_CreateObject();
    int built = answer != NULL && cJSON_AddStringToObject(answer, "id", id) != NULL &&
                cJSON_AddStringToObject(answer, "version", version) != NULL &&
                cJSON_AddStringToObject(answer, "directory", plan->directory) != NULL &&
                cJSON_AddItemToObject(answer, "fetched", record->fetched);
    record->fetched = built ? NULL : record->fetched;
    built = built && cJSON_AddItemToObject(answer, "cached", record->cached);
    record->cached = built ? NULL : record->cached;
    if (!built) {
        cJSON_Delete(answer);
        return NULL;
    }
    return answer;
}

struct runtime_cache_installation {
    runtime_cache_plan plan;
    const char *id;
    const char *version;
    install_record record;
    cJSON *answer;
};

void runtime_cache_free_installation(runtime_cache_installation *installation) {
    if (installation == NULL) {
        return;
    }
    runtime_cache_free_plan(&installation->plan);
    cJSON_Delete(installation->record.fetched);
    cJSON_Delete(installation->record.cached);
    cJSON_Delete(installation->record.hashes);
    cJSON_Delete(installation->record.sizes);
    cJSON_Delete(installation->answer);
    spisor_memory_release(installation);
}

static int lists_the_files(const runtime_cache_plan *plan, const cJSON *hashes) {
    int listed = (size_t)cJSON_GetArraySize(hashes) == plan->count;
    for (size_t index = 0; listed && index < plan->count; index++) {
        const cJSON *installed = cJSON_GetObjectItemCaseSensitive(hashes, plan->placements[index].key);
        const cJSON *offered = cJSON_GetObjectItemCaseSensitive(plan->placements[index].reference, "sha256");
        listed = installed != NULL && strcmp(installed->valuestring, offered->valuestring) == 0;
    }
    return listed;
}

/** 0 with *refusal set when what plan places is installed with other files, or with it NULL when memory runs out. */
static int is_plan_as_installed(const runtime_cache_plan *plan, const char *id, const char *version, cJSON **refusal) {
    int out_of_memory = 0;
    cJSON *hashes = runtime_cache_installed_hashes(plan->directory, &out_of_memory);
    int same = !out_of_memory && (hashes == NULL || lists_the_files(plan, hashes));
    cJSON_Delete(hashes);
    if (!same && !out_of_memory) {
        const char *parts[5] = {"the catalog lists other files as ", id, "@", version, " than are installed as it"};
        *refusal = spisor_refusal_json(parts, 5, OTHER_FILES_FIX);
    }
    return same;
}

int runtime_cache_is_as_installed(const char *cache, const char *id, const cJSON *item, const char *version,
                                  const char *platform, cJSON **refusal) {
    runtime_cache_plan plan;
    *refusal = NULL;
    if (!runtime_cache_plan_install(cache, id, item, version, platform, &plan, refusal)) {
        int is_unplanned = *refusal != NULL;
        cJSON_Delete(*refusal);
        *refusal = NULL;
        return is_unplanned;
    }
    int same = is_plan_as_installed(&plan, id, version, refusal);
    runtime_cache_free_plan(&plan);
    return same;
}

/** Removes the file at destination, then the folders this leaves empty. */
static void take_file_back(const char *cache, const char *destination) {
    static const char *const above[] = {".."};
    char *folder = runtime_cache_resolve(destination, above, 1);
    spisor_remove_file_in_place(destination);
    if (folder != NULL) {
        runtime_cache_remove_empty_folders(cache, folder);
    }
    spisor_memory_release(folder);
}

static int has_text(const cJSON *texts, const char *text) {
    const cJSON *item;
    cJSON_ArrayForEach(item, texts) {
        if (strcmp(item->valuestring, text) == 0) {
            return 1;
        }
    }
    return 0;
}

/**
 * Removes what a stopped install fetched of a version nothing completed before.
 *
 * @implNote A version with a marker keeps them: they only mended it, and something may run it. A file that was not reached
 * is asked for too, since the folder of the one the stop fell on is there without it.
 */
static void take_back(const char *cache, const runtime_cache_installation *installation) {
    const runtime_cache_plan *plan = &installation->plan;
    if (runtime_cache_has_marker(plan->directory) != RUNTIME_CACHE_NOT_PRESENT) {
        return;
    }
    for (size_t index = 0; index < plan->count; index++) {
        const runtime_cache_placement *placement = &plan->placements[index];
        if (!has_text(installation->record.cached, placement->key)) {
            take_file_back(cache, placement->destination);
        }
    }
}

static int store_planned(runtime_cache_installation *installation, download_cancel *stop, cJSON **refusal) {
    install_record *record = &installation->record;
    *record = (install_record){cJSON_CreateArray(), cJSON_CreateArray(), cJSON_CreateObject(), cJSON_CreateObject()};
    int stored = record->fetched != NULL && record->cached != NULL && record->hashes != NULL && record->sizes != NULL;
    for (size_t index = 0; stored && index < installation->plan.count; index++) {
        stored = store_one(&installation->plan.placements[index], installation->id, installation->version, stop,
                           record, refusal);
    }
    installation->answer =
        stored ? answer_of(&installation->plan, installation->id, installation->version, record) : NULL;
    return installation->answer != NULL;
}

runtime_cache_installation *runtime_cache_store_version(const char *cache, const char *id, const cJSON *item,
                                                        const char *version, const char *platform,
                                                        download_cancel *stop, cJSON **refusal) {
    runtime_cache_installation *installation = spisor_memory_allocate_zeroed(1, sizeof *installation);
    if (installation == NULL) {
        return NULL;
    }
    installation->id = id;
    installation->version = version;
    if (!runtime_cache_plan_install(cache, id, item, version, platform, &installation->plan, refusal)) {
        spisor_memory_release(installation);
        return NULL;
    }
    int is_stored = is_plan_as_installed(&installation->plan, id, version, refusal) &&
                    store_planned(installation, stop, refusal);
    if (!is_stored && runtime_is_stopped(stop)) {
        take_back(cache, installation);
    }
    if (!is_stored) {
        runtime_cache_free_installation(installation);
        return NULL;
    }
    return installation;
}

const cJSON *runtime_cache_installation_answer(const runtime_cache_installation *installation) {
    return installation->answer;
}

int runtime_cache_mark_installation(const runtime_cache_installation *installation, cJSON **refusal) {
    return mark_complete(&installation->plan, installation->id, installation->version, &installation->record, refusal);
}

cJSON *runtime_cache_finish_installation(runtime_cache_installation *installation, cJSON **refusal) {
    cJSON *answer = NULL;
    if (installation != NULL && runtime_cache_mark_installation(installation, refusal)) {
        answer = installation->answer;
        installation->answer = NULL;
    }
    runtime_cache_free_installation(installation);
    return answer;
}

cJSON *runtime_cache_install_version(const char *cache, const char *id, const cJSON *item, const char *version,
                                     const char *platform, download_cancel *stop, cJSON **refusal) {
    return runtime_cache_finish_installation(
        runtime_cache_store_version(cache, id, item, version, platform, stop, refusal), refusal);
}
