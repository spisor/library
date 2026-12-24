#include <stdlib.h>
#include <string.h>

#include "active_set.h"
#include "boot_hint.h"
#include "install_run.h"
#include "allocation.h"
#include "boot_resolve.h"
#include "cache_refusal.h"
#include "catalog_answer.h"
#include "host_references.h"
#include "json_service.h"
#include "registry.h"
#include "updates.h"
#include "updates_target.h"
#include "version_map.h"

static cJSON *no_rollback(const char *item) {
    const char *parts[3] = {"no version of ", item, " is kept for rollback, since no start switched it"};
    const char *fix_parts[3] = {"pin the version to run with plugins.", item, ".pin in the settings"};
    char *fix = runtime_cache_text(fix_parts, 3);
    cJSON *refusal = fix == NULL ? NULL : runtime_cache_refusal(parts, 3, fix);
    spisor_memory_release(fix);
    return refusal;
}

/**
 * Whether item is a host of the set and not a plugin: spisor-host, the target itself or one the set boots; -1 out of
 * memory.
 */
static int is_host(const runtime_updates_target *target, const char *item) {
    int out_of_memory = 0;
    cJSON *hint = runtime_read_boot_hint(target->cache, item, &out_of_memory);
    int host = strcmp(item, RUNTIME_ECOSYSTEM_HOST_ID) == 0 || strcmp(item, target->host_id) == 0 || hint != NULL;
    cJSON_Delete(hint);
    return out_of_memory ? -1 : host;
}

static cJSON *host_alone(const char *item) {
    const char *parts[2] = {item, " is a host, which is only taken back with its whole set"};
    return runtime_cache_refusal(parts, 2,
                                 "close every window, then install again from the catalog that set came from");
}

static cJSON *not_intact(const char *item, const char *version) {
    const char *parts[4] = {item, "@", version, " is not installed intact, so it cannot be rolled back to"};
    return runtime_cache_refusal(parts, 4, RUNTIME_REINSTALL_FIX);
}

/**
 * Swaps item's run and rollback versions in references, and records the version it moves away from in
 * rolled_back_from, so no check schedules it again while it is still the catalog's latest; a next naming
 * that version is dropped, or the next start would switch straight back to it.
 */
static int swap(runtime_host_references *references, const char *item, const char *version) {
    const char *current = runtime_map_version(references->run, item);
    char *switched_from = NULL;
    if (current != NULL) {
        const char *parts[1] = {current};
        switched_from = runtime_cache_text(parts, 1);
    }
    cJSON_DeleteItemFromObjectCaseSensitive(references->rollback, item);
    const char *scheduled = runtime_map_version(references->next, item);
    if (scheduled != NULL && current != NULL && strcmp(scheduled, current) == 0) {
        cJSON_DeleteItemFromObjectCaseSensitive(references->next, item);
    }
    if (switched_from != NULL && references->rolled_back_from == NULL) {
        references->rolled_back_from = cJSON_CreateObject();
    }
    int swapped = (current == NULL || switched_from != NULL) && runtime_map_set(references->run, item, version) &&
                  (switched_from == NULL ||
                   (runtime_map_set(references->rollback, item, switched_from) &&
                    references->rolled_back_from != NULL &&
                    runtime_map_set(references->rolled_back_from, item, switched_from)));
    spisor_memory_release(switched_from);
    return swapped;
}

static cJSON *rolled_answer(const runtime_host_references *references) {
    cJSON *answer = cJSON_CreateObject();
    int built = answer != NULL && runtime_add_owned(answer, "run", cJSON_Duplicate(references->run, 1)) &&
                runtime_add_owned(answer, "next", cJSON_Duplicate(references->next, 1)) &&
                runtime_add_owned(answer, "rollback", cJSON_Duplicate(references->rollback, 1));
    if (!built) {
        cJSON_Delete(answer);
        return NULL;
    }
    return answer;
}

/** A rollback for a target, `fill` copying its answer for a consumer before anything is written, NULL for none. */
typedef struct rollback_call {
    const runtime_updates_target *target;
    runtime_updates_precommit fill;
    void *context;
} rollback_call;

/** The version the host keeps as item's rollback now, freed; NULL when it keeps none, *refusal is set or memory runs out. */
static char *kept_version(const rollback_call *request, const char *item, int *out_of_memory, cJSON **refusal) {
    const runtime_updates_target *target = request->target;
    runtime_host_references recorded = runtime_read_host_references(target->state, target->host_id, refusal);
    const char *kept = recorded.rollback == NULL ? NULL : runtime_map_version(recorded.rollback, item);
    const char *parts[1] = {kept};
    char *version = kept == NULL ? NULL : runtime_cache_text(parts, 1);
    *out_of_memory = recorded.run == NULL || (kept != NULL && version == NULL);
    runtime_free_host_references(&recorded);
    return version;
}

/** The answer and the undo of a rollback, both built before it is recorded; 0 with *refusal set or out of memory. */
static int prepare_rollback(const rollback_call *request, const runtime_host_references *rolled,
                            const runtime_host_references *before, cJSON **answer, runtime_references_draft *undo,
                            cJSON **refusal) {
    char *problem = NULL;
    *answer = rolled_answer(rolled);
    const runtime_updates_target *target = request->target;
    if (*answer == NULL || !runtime_draft_host_references(target->state, target->host_id, before, undo, &problem)) {
        *refusal = problem == NULL ? NULL : runtime_updates_unrecorded(problem);
        cJSON_Delete(*answer);
        *answer = NULL;
        return 0;
    }
    if (request->fill != NULL && !request->fill(*answer, request->context)) {
        runtime_free_references_draft(undo);
        cJSON_Delete(*answer);
        *answer = NULL;
        return 0;
    }
    return 1;
}

/**
 * Records `rolled` over what the host recorded, then has the active set hold item at version, writing back
 * what it recorded before when that cannot be written: the answer, or NULL with *refusal set, or NULL out of memory.
 *
 * @implNote The answer, the consumer's copy of it and the undo's text are all built before the references are
 * recorded, so memory running out never follows a rollback that stands, and a retry never rolls back twice.
 */
static cJSON *record_rollback(const rollback_call *request, const char *item, const char *version,
                              const runtime_host_references *rolled, const runtime_host_references *before,
                              cJSON **refusal) {
    char *problem = NULL;
    cJSON *answer = NULL;
    runtime_references_draft undo;
    memset(&undo, 0, sizeof undo);
    if (!prepare_rollback(request, rolled, before, &answer, &undo, refusal)) {
        return NULL;
    }
    if (!runtime_record_host_references(request->target->state, request->target->host_id, rolled, &problem)) {
        *refusal = runtime_updates_unrecorded(problem);
        cJSON_Delete(answer);
        answer = NULL;
    } else {
        spisor_status activated = runtime_activate_bundle(request->target->cache, item, version);
        if (activated != SPISOR_OK) {
            cJSON_Delete(answer);
            answer = NULL;
        }
        if (activated != SPISOR_OK && runtime_write_references_draft(&undo) && activated == SPISOR_REFUSED) {
            const char *parts[3] = {"the record of what is in use could not be written to hold ", item,
                                    " at that version"};
            *refusal = runtime_updates_unrecorded(runtime_cache_text(parts, 3));
        }
    }
    runtime_free_references_draft(&undo);
    return answer;
}

/**
 * Rolls item back to the version kept for it, verified is that version when its every file was hashed
 * intact before the lock was taken, else NULL.
 *
 * @implNote Under the lock only the sizes are checked again, so the lock never waits on hashing; a kept
 * version that changed after the hashing is refused as not intact rather than hashed under the lock.
 */
static cJSON *roll_back(const rollback_call *request, const char *item, const char *verified,
                        cJSON **refusal) {
    const runtime_updates_target *target = request->target;
    cJSON *unread = NULL;
    runtime_host_references recorded = runtime_read_host_references(target->state, target->host_id, refusal);
    runtime_host_references before = runtime_read_host_references(target->state, target->host_id, &unread);
    cJSON_Delete(unread);
    const char *kept = recorded.rollback == NULL ? NULL : runtime_map_version(recorded.rollback, item);
    const char *parts[1] = {kept};
    char *version = kept == NULL ? NULL : runtime_cache_text(parts, 1);
    int out_of_memory = recorded.run == NULL || before.run == NULL || (kept != NULL && version == NULL);
    cJSON *answer = NULL;
    if (!out_of_memory && kept == NULL) {
        *refusal = no_rollback(item);
    } else if (!out_of_memory &&
               (verified == NULL || strcmp(verified, version) != 0 ||
                !runtime_bundle_is_sized(target->cache, item, version, &out_of_memory))) {
        *refusal = out_of_memory ? NULL : not_intact(item, version);
    } else if (!out_of_memory && swap(&recorded, item, version)) {
        answer = record_rollback(request, item, version, &recorded, &before, refusal);
    }
    spisor_memory_release(version);
    runtime_free_host_references(&before);
    runtime_free_host_references(&recorded);
    return answer;
}

cJSON *runtime_updates_rollback(const runtime_updates_target *target, const char *item,
                                runtime_updates_precommit fill, void *context, cJSON **refusal) {
    rollback_call call = {target, fill, context};
    int out_of_memory = 0;
    *refusal = NULL;
    if (item == NULL || item[0] == 0) {
        const char *parts[1] = {"the call carries no item"};
        *refusal = runtime_cache_refusal(parts, 1, "pass item, the id of the bundle to roll back");
        return NULL;
    }
    int host = is_host(target, item);
    if (host != 0) {
        *refusal = host == 1 ? host_alone(item) : NULL;
        return NULL;
    }
    char *kept = kept_version(&call, item, &out_of_memory, refusal);
    if (kept != NULL && !runtime_bundle_is_intact(target->cache, item, kept, &out_of_memory)) {
        spisor_memory_release(kept);
        kept = NULL;
    }
    spisor_lock *guard = out_of_memory ? NULL : runtime_updates_lock_registered(target, refusal);
    cJSON *answer = guard == NULL ? NULL : roll_back(&call, item, kept, refusal);
    spisor_unlock(guard);
    spisor_memory_release(kept);
    return answer;
}
