#include "own_settings.h"

#include <string.h>

#include "allocation.h"
#include "changes.h"
#include "change_kinds.h"
#include "changes_settle.h"
#include "directory_tree.h"
#include "host_path.h"
#include "json_members.h"
#include "json_service.h"
#include "lock_wait.h"
#include "registry.h"
#include "spisor/lock.h"

/** What an enabling writes: the folder of the settings, the lock every writer of them takes, and their file. */
typedef struct settings_places {
    char *folder;
    char *lock;
    char *file;
} settings_places;

static int find_places(const char *home, settings_places *places) {
    places->folder = runtime_joined(home, "config");
    places->lock = places->folder == NULL ? NULL : runtime_joined(places->folder, ".settings.lock");
    places->file = places->lock == NULL ? NULL : runtime_joined(places->folder, "settings.json");
    return places->file != NULL;
}

static void forget_places(settings_places *places) {
    spisor_memory_release(places->file);
    spisor_memory_release(places->lock);
    spisor_memory_release(places->folder);
}

static cJSON *change_of_kind(const char *kind, const char *member, const char *path) {
    cJSON *change = cJSON_CreateObject();
    if (change == NULL || cJSON_AddStringToObject(change, "kind", kind) == NULL ||
        cJSON_AddStringToObject(change, member, path) == NULL) {
        cJSON_Delete(change);
        return NULL;
    }
    return change;
}

/**
 * Puts the folder at path before changes, *is_there then saying whether it is there already; 0 when memory runs out.
 *
 * @implNote A folder that is there is named too, since another host of the same home may have made it, and it then
 * goes with the last of them. One the user made is not recorded. A link to a folder is the user's, so it is passed by.
 */
static int put_folder_first(cJSON *changes, const char *path, int *is_there) {
    runtime_entry_kind found = runtime_probe_followed(path);
    runtime_entry_kind itself = runtime_probe_entry(path);
    *is_there = found == RUNTIME_ENTRY_DIRECTORY;
    if (found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY || itself == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY) {
        return 0;
    }
    if (*is_there && itself != RUNTIME_ENTRY_DIRECTORY) {
        return 1;
    }
    cJSON *change = change_of_kind("directory", "path", path);
    int is_put = change != NULL && cJSON_InsertItemInArray(changes, 0, change);
    if (!is_put) {
        cJSON_Delete(change);
    }
    return is_put;
}

/** Adds the folder of the settings, the home and each missing folder above it, the outermost first; 0 out of memory. */
static int add_folders(cJSON *changes, const char *home, const char *folder) {
    char *normal_home = runtime_change_normal_path(home);
    char *path = normal_home == NULL ? NULL : runtime_change_normal_path(folder);
    int is_added = path != NULL;
    int is_last = 0;
    while (is_added && !is_last) {
        int is_there = 0;
        is_added = put_folder_first(changes, path, &is_there);
        char *parent = is_added ? runtime_joined(path, "..") : NULL;
        is_added = parent != NULL;
        is_last = is_added && ((is_there && strlen(path) <= strlen(normal_home)) || strcmp(parent, path) == 0);
        spisor_memory_release(path);
        path = parent;
    }
    spisor_memory_release(path);
    spisor_memory_release(normal_home);
    return is_added;
}

/** Adds the lock file while there is none; one that is there may be the user's. 0 when memory runs out. */
static int add_lock_file(cJSON *changes, const char *lock) {
    runtime_entry_kind found = runtime_probe_entry(lock);
    if (found != RUNTIME_ENTRY_MISSING) {
        return found != RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY;
    }
    cJSON *change = change_of_kind("file", "path", lock);
    int is_added = change != NULL && cJSON_AddStringToObject(change, "content", "") != NULL &&
                   cJSON_AddTrueToObject(change, RUNTIME_CHANGE_IS_LOCK) != NULL &&
                   cJSON_AddItemToArray(changes, change);
    if (!is_added) {
        cJSON_Delete(change);
    }
    return is_added;
}

static cJSON *changes_for_places(const char *home, const settings_places *places) {
    cJSON *changes = cJSON_CreateArray();
    if (changes == NULL || !add_folders(changes, home, places->folder) || !add_lock_file(changes, places->lock)) {
        cJSON_Delete(changes);
        return NULL;
    }
    return changes;
}

static cJSON *change_enabling(const settings_places *places, const char *id) {
    const char *const segments[3] = {"plugins", id, "enabled"};
    cJSON *change = change_of_kind("json-key", "file", places->file);
    cJSON *key = cJSON_CreateStringArray(segments, 3);
    int is_named = change != NULL && key != NULL && cJSON_AddItemToObject(change, "key", key);
    if (!is_named) {
        cJSON_Delete(key);
    }
    if (!is_named || cJSON_AddTrueToObject(change, "value") == NULL ||
        cJSON_AddTrueToObject(change, "create") == NULL ||
        cJSON_AddStringToObject(change, "lock", places->lock) == NULL) {
        cJSON_Delete(change);
        return NULL;
    }
    return change;
}

static cJSON *changes_enabling(const settings_places *places, const cJSON *ids) {
    cJSON *changes = cJSON_CreateArray();
    const cJSON *id;
    cJSON_ArrayForEach(id, ids) {
        cJSON *change = changes == NULL ? NULL : change_enabling(places, id->valuestring);
        if (change == NULL || !cJSON_AddItemToArray(changes, change)) {
            cJSON_Delete(change);
            cJSON_Delete(changes);
            return NULL;
        }
    }
    return changes;
}

/** Whether record set what change sets, and the user has given that another value since; -1 when memory runs out. */
static int is_changed_since(const cJSON *record, const cJSON *change) {
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "reversed")) || !runtime_change_repeats(record, change)) {
        return 0;
    }
    int out_of_memory = 0;
    runtime_change_presence presence = runtime_change_is_on_disk(record);
    int is_taken_out = runtime_change_is_taken_out(record, &out_of_memory);
    return out_of_memory || presence == RUNTIME_CHANGE_PRESENCE_OUT_OF_MEMORY
               ? -1
               : presence == RUNTIME_CHANGE_ABSENT && !is_taken_out;
}

/**
 * Ends each record of the host for what the user has set otherwise since, so that change is made again and their value
 * is what it gives back; 0 when memory runs out.
 */
static int let_go_of_changed(const runtime_own_settings *settings, const cJSON *registration, const cJSON *change) {
    const cJSON *record;
    cJSON_ArrayForEach(record, cJSON_GetObjectItemCaseSensitive(registration, "changes")) {
        int is_changed = is_changed_since(record, change);
        double sequence = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(record, "sequence"));
        int out_of_memory = is_changed < 0;
        if (is_changed > 0) {
            runtime_changes_reverse_listed_held(settings->state, settings->host, &sequence, 1, &out_of_memory);
        }
        if (out_of_memory) {
            return 0;
        }
    }
    return 1;
}

static int let_go_of_every_changed(const runtime_own_settings *settings, const cJSON *changes) {
    cJSON *registration = NULL;
    int is_done = runtime_registry_load(settings->state, settings->host, &registration) !=
                  RUNTIME_REGISTRY_OUT_OF_MEMORY;
    const cJSON *change;
    cJSON_ArrayForEach(change, changes) {
        is_done = is_done && let_go_of_changed(settings, registration, change);
    }
    cJSON_Delete(registration);
    return is_done;
}

/** Makes changes to the settings file while no other writer can. */
static int enable_locked(const runtime_own_settings *settings, const char *lock, const cJSON *changes,
                         cJSON **refusal) {
    spisor_lock *guard = NULL;
    spisor_status locked = runtime_await_lock(lock, &guard);
    if (locked == SPISOR_NONE) {
        *refusal = runtime_lock_held_refusal(lock);
        return 0;
    }
    if (locked != SPISOR_OK) {
        *refusal = locked == SPISOR_OUT_OF_MEMORY
                       ? NULL
                       : runtime_refusal("the settings folder could not be locked for writing",
                                         "check that you may write to the settings folder and to .settings.lock in it, "
                                         "then try again");
        return 0;
    }
    runtime_changes_settling settling = {
        .state = settings->state, .host = settings->host, .changes = changes, .is_asked_for = 1};
    int is_enabled = let_go_of_every_changed(settings, changes) && runtime_changes_settle_start(&settling, refusal);
    runtime_changes_settle_end(&settling);
    spisor_unlock(guard);
    return is_enabled;
}

/** Makes the places, then the settings in them, and takes the places back when the settings are refused. */
static int enable_in(const runtime_own_settings *settings, const settings_places *places, const cJSON *ids,
                     cJSON **refusal) {
    cJSON *making = changes_for_places(settings->home, places);
    cJSON *enabling = making == NULL ? NULL : changes_enabling(places, ids);
    runtime_changes_settling settling = {.state = settings->state, .host = settings->host, .changes = making};
    int is_made = enabling != NULL && runtime_changes_settle_start(&settling, refusal);
    int is_enabled = is_made && enable_locked(settings, places->lock, enabling, refusal);
    if (is_made && !is_enabled) {
        runtime_changes_settle_undo(&settling, refusal);
    }
    runtime_changes_settle_end(&settling);
    cJSON_Delete(enabling);
    cJSON_Delete(making);
    return is_enabled;
}

int runtime_enable_in_own_settings(const runtime_own_settings *settings, const cJSON *ids,
                                   const runtime_lock_condition *condition, cJSON **refusal) {
    settings_places places = {NULL, NULL, NULL};
    spisor_lock *guard = NULL;
    *refusal = NULL;
    if (cJSON_GetArraySize(ids) == 0) {
        return 1;
    }
    spisor_status locked = find_places(settings->home, &places) ? runtime_hosts_lock(settings->state, &guard)
                                                                : SPISOR_OUT_OF_MEMORY;
    int is_enabled = locked == SPISOR_OK && runtime_is_condition_met(condition, refusal) &&
                     enable_in(settings, &places, ids, refusal);
    if (locked == SPISOR_REFUSED) {
        *refusal = runtime_refusal("the registry lock under the state place could not be taken",
                                   "check that the hosts directory under the state place can be written");
    }
    spisor_unlock(guard);
    forget_places(&places);
    return is_enabled;
}
