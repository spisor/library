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

#ifdef SPISOR_INSTALL_TEST_HOOKS
#include "own_settings_hooks.h"

static void (*before_enabling)(void);

void runtime_own_settings_before_enabling(void (*meanwhile)(void)) {
    before_enabling = meanwhile;
}

static void let_a_test_look(void) {
    void (*meanwhile)(void) = before_enabling;
    before_enabling = NULL;
    if (meanwhile != NULL) {
        meanwhile();
    }
}
#else
static void let_a_test_look(void) {
}
#endif

static int find_places(const char *home, runtime_own_places *places) {
    places->folder = runtime_joined(home, "config");
    places->lock = places->folder == NULL ? NULL : runtime_joined(places->folder, ".settings.lock");
    places->file = places->lock == NULL ? NULL : runtime_joined(places->folder, "settings.json");
    return places->file != NULL;
}

static void forget_places(runtime_own_places *places) {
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

static cJSON *changes_for_places(const char *home, const runtime_own_places *places) {
    cJSON *changes = cJSON_CreateArray();
    if (changes == NULL || !add_folders(changes, home, places->folder) || !add_lock_file(changes, places->lock)) {
        cJSON_Delete(changes);
        return NULL;
    }
    return changes;
}

static cJSON *change_enabling(const runtime_own_places *places, const char *id) {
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

static cJSON *changes_enabling(const runtime_own_places *places, const cJSON *ids) {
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

/** Makes the places of held and records them; 0 with none made. */
static int make_places(runtime_held_settings *held, cJSON **refusal) {
    held->making = changes_for_places(held->settings.home, &held->places);
    held->made = (runtime_changes_settling){
        .state = held->settings.state, .host = held->settings.host, .changes = held->making};
    held->is_made = held->making != NULL && runtime_changes_settle_start(&held->made, refusal);
    return held->is_made;
}

static int lock_places(runtime_held_settings *held, const runtime_lock_wait *wait, cJSON **refusal) {
    spisor_status locked = runtime_take_lock(held->places.lock, wait, &held->guard);
    if (locked == SPISOR_NONE) {
        *refusal = runtime_held_lock_refusal(held->places.lock, "the settings folder");
    } else if (locked == SPISOR_REFUSED) {
        *refusal = runtime_refusal("the settings folder could not be locked for writing",
                                   "check that you may write to the settings folder and to .settings.lock in it, "
                                   "then try again");
    }
    return locked == SPISOR_OK;
}

int runtime_hold_own_settings(const runtime_own_settings *settings, const runtime_lock_wait *wait,
                              runtime_held_settings *held, cJSON **refusal) {
    *refusal = NULL;
    held->settings = *settings;
    return find_places(settings->home, &held->places) && make_places(held, refusal) &&
           lock_places(held, wait, refusal);
}

int runtime_enable_in_held_settings(runtime_held_settings *held, const cJSON *ids, cJSON **refusal) {
    cJSON *changes = changes_enabling(&held->places, ids);
    runtime_changes_settling settling = {
        .state = held->settings.state, .host = held->settings.host, .changes = changes, .is_asked_for = 1};
    *refusal = NULL;
    let_a_test_look();
    int is_enabled = changes != NULL && let_go_of_every_changed(&held->settings, changes) &&
                     runtime_changes_settle_start(&settling, refusal);
    held->is_used = held->is_used || is_enabled || settling.is_left;
    runtime_changes_settle_end(&settling);
    cJSON_Delete(changes);
    return is_enabled;
}

void runtime_let_go_of_own_settings(runtime_held_settings *held, cJSON **refusal) {
    spisor_unlock(held->guard);
    if (held->is_made && !held->is_used) {
        runtime_changes_settle_undo(&held->made, refusal);
    }
    runtime_changes_settle_end(&held->made);
    cJSON_Delete(held->making);
    forget_places(&held->places);
    memset(held, 0, sizeof *held);
}

/** @implNote The registry is waited for without an end, so the wait for the settings begins only now that it is held. */
static int hold_and_enable(const runtime_own_settings *settings, const cJSON *ids, runtime_held_settings *held,
                           cJSON **refusal) {
    const runtime_lock_wait wait = runtime_wait_for_locks(NULL);
    return runtime_hold_own_settings(settings, &wait, held, refusal) &&
           runtime_enable_in_held_settings(held, ids, refusal);
}

int runtime_enable_in_own_settings(const runtime_own_settings *settings, const cJSON *ids,
                                   const runtime_lock_condition *condition, cJSON **refusal) {
    runtime_held_settings held = {0};
    spisor_lock *registry = NULL;
    *refusal = NULL;
    if (cJSON_GetArraySize(ids) == 0) {
        return 1;
    }
    int is_enabled = runtime_hosts_lock_within(settings->state, NULL, &registry, refusal) &&
                     runtime_is_condition_met(condition, refusal) && hold_and_enable(settings, ids, &held, refusal);
    runtime_let_go_of_own_settings(&held, refusal);
    spisor_unlock(registry);
    return is_enabled;
}
