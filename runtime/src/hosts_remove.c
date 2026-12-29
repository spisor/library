#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "hosts.h"
#include "allocation.h"

#include <stdlib.h>

#include "boot_hint.h"
#include "cache_folders.h"
#include "refusal_json.h"
#include "changes.h"
#include "directory_tree.h"
#include "file_times.h"
#include "holders.h"
#include "holders_lock.h"
#include "host_references.h"
#include "hosts_lock.h"
#include "json_service.h"
#include "kept_file.h"
#include "paths.h"
#include "pause.h"
#include "record_head.h"
#include "registry.h"
#include "run_records.h"
#include "session_entry.h"
#include "thread.h"
#include "spisor/file.h"
#include "spisor/lock.h"
#include "cJSON.h"
#include "spisor/path.h"

#define STATE_FIX                                                                                    \
    "close whatever holds the host's files open, check that SPISOR_STATE names a writable folder, " \
    "then remove it again"

/** Longer than a launch takes whose layers all start as they should. */
#define LAUNCH_WAIT_MILLISECONDS 10000.0
#define LAUNCH_POLL_MILLISECONDS 10

typedef struct removal {
    const char *state;
    const char *cache;
    const char *id;
    runtime_hosts_before_forget before_forget;
    void *before_forget_context;
} removal;

static spisor_status removed_entry(runtime_entry_outcome removed) {
    if (removed == RUNTIME_ENTRY_OUT_OF_MEMORY) {
        return SPISOR_OUT_OF_MEMORY;
    }
    return removed == RUNTIME_ENTRY_DONE ? SPISOR_OK : SPISOR_REFUSED;
}

static spisor_status removed_under_lock(const char *lock, const char *path) {
    runtime_holders_guard *guard = NULL;
    spisor_status removed = runtime_lock_holders(lock, runtime_now_milliseconds(), &guard);
    if (removed == SPISOR_OK) {
        removed = removed_entry(runtime_remove_file_entry(path));
    }
    if (guard != NULL) {
        runtime_unlock_holders(guard);
    }
    return removed;
}

/**
 * Deletes the host's holders file under its holders lock, so no prune rewrites it as it goes: SPISOR_OK when none is
 * left, SPISOR_REFUSED when one is, SPISOR_OUT_OF_MEMORY when memory ran out.
 */
static spisor_status remove_holders(const removal *request) {
    char *path_problem = NULL;
    char *lock_problem = NULL;
    char *folder = runtime_processes_folder(request->state);
    char *path = runtime_holders_path(request->state, request->id, RUNTIME_JSON_EXTENSION, &path_problem);
    char *lock = runtime_holders_path(request->state, request->id, RUNTIME_HOLDERS_LOCK_EXTENSION, &lock_problem);
    int named = folder != NULL && path != NULL && lock != NULL;
    int unnamed_for_memory = (path == NULL && path_problem == NULL) || (lock == NULL && lock_problem == NULL);
    spisor_status removed = named ? SPISOR_OK : folder == NULL || unnamed_for_memory ? SPISOR_OUT_OF_MEMORY
                                                                                   : SPISOR_REFUSED;
    spisor_file_presence presence = named ? spisor_probe_file(folder) : SPISOR_FILE_MISSING;
    if (presence == SPISOR_FILE_OUT_OF_MEMORY) {
        removed = SPISOR_OUT_OF_MEMORY;
    } else if (presence == SPISOR_FILE_PRESENT) {
        removed = removed_under_lock(lock, path);
    }
    spisor_memory_release(lock_problem);
    spisor_memory_release(path_problem);
    spisor_memory_release(lock);
    spisor_memory_release(path);
    spisor_memory_release(folder);
    return removed;
}

/** Takes the host out of the active set, so the sweep no longer keeps the libraries it names; OK when none is left. */
static spisor_status remove_boot_hint(const removal *request) {
    char *problem = NULL;
    spisor_status removed = runtime_forget_boot_hint(request->cache, request->id, &problem) ? SPISOR_OK
                            : problem == NULL                                              ? SPISOR_OUT_OF_MEMORY
                                                                                           : SPISOR_REFUSED;
    spisor_memory_release(problem);
    return removed;
}

static cJSON *refuse_leftover(const removal *request, const char *what) {
    const char *parts[5] = {"the ", what, " of the host ", request->id,
                            " could not be deleted; its registration was left for another attempt"};
    return spisor_refusal_json(parts, 5, STATE_FIX);
}

/**
 * Adds the forget's flag, taken before the forget, under a constant key, which allocates nothing, so nothing can fail
 * once forgotten.
 */
static cJSON *forget_into(const removal *request, cJSON *answer, cJSON **refusal) {
    cJSON *flag = cJSON_CreateFalse();
    int forgotten = flag == NULL ? -1
                                 : runtime_registry_forget_reversed_locked(request->state, request->cache, request->id,
                                                                           refusal);
    if (flag == NULL) {
        *refusal = NULL;
    }
    if (forgotten < 0 || !cJSON_AddItemToObjectCS(answer, "forgotten", flag)) {
        cJSON_Delete(flag);
        cJSON_Delete(answer);
        return NULL;
    }
    cJSON_SetBoolValue(flag, forgotten);
    return answer;
}

/**
 * Deletes what the host recorded in state and cache and then its registration, all under one hold of the
 * registry lock.
 *
 * @implNote An update write refuses a host with no registration under the same lock, so a copy of the
 * host still running cannot record anything again between these deletions and the forget.
 */
static cJSON *remove_recorded_and_forget(const removal *request, cJSON *answer, cJSON **refusal) {
    spisor_lock *guard;
    spisor_status locked = runtime_hosts_lock(request->state, &guard);
    spisor_status references = locked == SPISOR_OK ? runtime_remove_host_references(request->state, request->id)
                                                   : SPISOR_OK;
    spisor_status hint = locked == SPISOR_OK && references == SPISOR_OK ? remove_boot_hint(request) : SPISOR_OK;
    if (locked == SPISOR_OUT_OF_MEMORY || references == SPISOR_OUT_OF_MEMORY || hint == SPISOR_OUT_OF_MEMORY) {
        *refusal = NULL;
    } else if (locked != SPISOR_OK) {
        *refusal = refuse_leftover(request, "references file, run records and boot hint");
    } else if (references != SPISOR_OK) {
        *refusal = refuse_leftover(request, "references file or a run record");
    } else if (hint != SPISOR_OK) {
        *refusal = refuse_leftover(request, "boot hint");
    } else if (request->before_forget != NULL && !request->before_forget(answer, request->before_forget_context)) {
        *refusal = NULL;
    } else {
        answer = forget_into(request, answer, refusal);
        spisor_unlock(guard);
        return answer;
    }
    spisor_unlock(guard);
    cJSON_Delete(answer);
    return NULL;
}

/** Whether what a newer version keeps of the host, its versions, would stay behind; as runtime_is_newer_file. */
static int has_newer_references(const removal *request, cJSON **refusal) {
    char *problem = NULL;
    char *path = runtime_host_references_path(request->state, request->id, &problem);
    int is_newer = path == NULL || runtime_is_newer_file(path, RUNTIME_REFERENCES_FILE, refusal);
    spisor_memory_release(problem);
    spisor_memory_release(path);
    return is_newer;
}

/** Whether nothing of a newer version stands against the removal; 0 with *refusal set, NULL when memory ran out. */
static int may_remove(const removal *request, cJSON **refusal) {
    if (runtime_is_newer_session_running(request->state, request->id, refusal) != 0) {
        return 0;
    }
    int has_newer_run = runtime_has_newer_run(request->state, request->id);
    if (has_newer_run != 0) {
        *refusal = has_newer_run > 0 ? runtime_newer_session_refusal(request->id) : NULL;
        return 0;
    }
    return !has_newer_references(request, refusal);
}

static spisor_status await_launch_lock(const char *path, spisor_lock **lock) {
    double deadline = runtime_clock_milliseconds() + LAUNCH_WAIT_MILLISECONDS;
    spisor_status status = spisor_try_lock_file(path, lock);
    while (status == SPISOR_NONE && runtime_clock_milliseconds() < deadline) {
        runtime_pause_milliseconds(LAUNCH_POLL_MILLISECONDS);
        status = spisor_try_lock_file(path, lock);
    }
    return status;
}

/** Keeps every launch of the host waiting until the lock is given back; NULL with *refusal set, or out of memory. */
static spisor_lock *hold_launches(const removal *request, cJSON **refusal) {
    char *problem = NULL;
    char *folder = runtime_processes_folder(request->state);
    char *path = runtime_holders_path(request->state, request->id, RUNTIME_LAUNCH_LOCK_EXTENSION, &problem);
    spisor_lock *lock = NULL;
    spisor_status status = folder == NULL || path == NULL ? SPISOR_OUT_OF_MEMORY : spisor_make_directories(folder);
    status = status == SPISOR_OK ? await_launch_lock(path, &lock) : status;
    if (status == SPISOR_NONE || status == SPISOR_REFUSED) {
        const char *busy[3] = {"a launch of ", request->id, " is still starting its layers"};
        const char *unusable[2] = {"the launch lock could not be taken at ", path};
        *refusal = status == SPISOR_NONE
                       ? spisor_refusal_json(busy, 3, "remove it again once that launch started its application")
                       : spisor_refusal_json(unusable, 2, STATE_FIX);
    }
    spisor_memory_release(problem);
    spisor_memory_release(path);
    spisor_memory_release(folder);
    return lock;
}

static cJSON *remove_held(const removal *request, cJSON **refusal) {
    cJSON *answer = runtime_changes_reverse(request->state, request->id, refusal);
    if (answer == NULL) {
        return NULL;
    }
    if (!runtime_remove_entries(request->state, request->id, refusal)) {
        cJSON_Delete(answer);
        return NULL;
    }
    spisor_status holders = remove_holders(request);
    if (holders != SPISOR_OK) {
        *refusal = holders == SPISOR_OUT_OF_MEMORY ? NULL : refuse_leftover(request, "holders file");
        cJSON_Delete(answer);
        return NULL;
    }
    return remove_recorded_and_forget(request, answer, refusal);
}

static cJSON *remove_host(const removal *request, cJSON **refusal) {
    spisor_lock *launches = hold_launches(request, refusal);
    cJSON *answer = launches != NULL && may_remove(request, refusal) ? remove_held(request, refusal) : NULL;
    spisor_unlock(launches);
    return answer;
}

cJSON *runtime_hosts_remove(const char *state, const char *cache, const char *id,
                            runtime_hosts_before_forget before_forget, void *context, cJSON **refusal) {
    *refusal = NULL;
    if (state == NULL || !spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, state) || cache == NULL ||
        !spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, cache) || id == NULL) {
        *refusal = runtime_refusal("the call carries no usable state place, cache place or id",
                                   "pass the state and cache places as absolute directories and the host's id");
        return NULL;
    }
    if (!runtime_is_plain_host_id(id)) {
        *refusal = runtime_refusal("the host id is not a plain file name, so it names no host to remove",
                                   RUNTIME_PLAIN_HOST_ID_FIX);
        return NULL;
    }
    removal request = {state, cache, id, before_forget, context};
    return remove_host(&request, refusal);
}
