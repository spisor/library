#include "runtime/changes.h"

#include "answer_storage.h"
#include "change_kinds.h"
#include "active_set.h"
#include "changes.h"
#include "changes_settle.h"
#include "definition_support.h"
#include "entry_places.h"
#include "changes_definition.h"
#include "hosts_lock.h"
#include "registry.h"
#include "unfinished.h"
#include "json_service.h"
#include "native_host.h"
#include "spisor/json_value.h"
#include "paths.h"
#include "json_members.h"

#define CHANGE_SHAPE SPISOR_SHAPE_THROUGH(runtime_change, shell)
#define APPLY_SHAPE SPISOR_SHAPE_THROUGH(runtime_changes_apply_argument, change)
#define REVERSE_SHAPE SPISOR_SHAPE_THROUGH(runtime_changes_reverse_argument, host)
#define SETTLE_SHAPE SPISOR_SHAPE_THROUGH(runtime_changes_settle_argument, version)
#define SETTLE_ANSWER_SHAPE SPISOR_SHAPE_THROUGH(runtime_changes_settle_answer, storage)
#define APPLY_ANSWER_SHAPE SPISOR_SHAPE_THROUGH(runtime_changes_apply_answer, sequence)
#define REVERSE_ANSWER_SHAPE SPISOR_SHAPE_THROUGH(runtime_changes_reverse_answer, storage)

#define CHANGE_FIX                                                                                                \
    "send a change of a known kind with the fields that kind names: a file's path and content, a directory's " \
    "path, a json-key's file, key and value, a profile-line's file and line, or a path-entry's directory and home"

static const char *const KIND_NAMES[] = {NULL, "file", "directory", "json-key", "profile-line", "path-entry"};

static spisor_status refuse_host(spisor_refusal *refusal) {
    return spisor_refuse_as(refusal, SPISOR_MALFORMED, "the argument carries no host",
                             "send host as the id the host registered with");
}

static spisor_status refuse_change(spisor_refusal *refusal, const char *detail) {
    return spisor_refuse_as(refusal, SPISOR_MALFORMED, detail, CHANGE_FIX);
}

static int add_flag(cJSON *object, const char *name, uint32_t flag) {
    return flag == 0 || cJSON_AddTrueToObject(object, name) != NULL;
}

/** The key's segments as a JSON array, leaving no key out; MALFORMED for a count without segments or a NULL one. */
static spisor_status add_key(cJSON *object, const runtime_change *change) {
    cJSON *key;
    if (change->key_count == 0) {
        return SPISOR_OK;
    }
    if (change->key == NULL) {
        return SPISOR_MALFORMED;
    }
    key = cJSON_AddArrayToObject(object, "key");
    for (size_t index = 0; key != NULL && index < change->key_count; index++) {
        cJSON *segment;
        if (change->key[index] == NULL) {
            return SPISOR_MALFORMED;
        }
        segment = cJSON_CreateString(change->key[index]);
        if (segment == NULL || !cJSON_AddItemToArray(key, segment)) {
            cJSON_Delete(segment);
            return SPISOR_OUT_OF_MEMORY;
        }
    }
    return key == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
}

static spisor_status add_value(cJSON *object, const spisor_value *value) {
    cJSON *json = NULL;
    spisor_status status = value == NULL ? SPISOR_OK : spisor_json_of_value(value, &json);
    if (status == SPISOR_OK && json != NULL && !cJSON_AddItemToObject(object, "value", json)) {
        cJSON_Delete(json);
        status = SPISOR_OUT_OF_MEMORY;
    }
    return status;
}

static const char *place_of(const runtime_change *change) {
    return spisor_has_shape(change->size, SPISOR_SHAPE_THROUGH(runtime_change, place)) ? change->place : NULL;
}

static int add_texts(cJSON *json, const runtime_change *change) {
    return runtime_json_add_text(json, "kind", KIND_NAMES[change->kind]) &&
           runtime_json_add_text(json, "path", change->path) &&
           runtime_json_add_text(json, "content", change->content) &&
           add_flag(json, "executable", change->executable) && runtime_json_add_text(json, "file", change->file) &&
           add_flag(json, "create", change->create) && runtime_json_add_text(json, "line", change->line) &&
           runtime_json_add_text(json, "directory", change->directory) &&
           runtime_json_add_text(json, "home", change->home) && runtime_json_add_text(json, "source", change->source) &&
           runtime_json_add_text(json, "shell", change->shell) && runtime_json_add_text(json, "place", place_of(change));
}

/** The change as the JSON record the change kinds read; NULL unless the answer is OK. */
static spisor_status change_json(const runtime_change *change, cJSON **json) {
    spisor_status status;
    *json = NULL;
    if (change->kind < RUNTIME_CHANGE_KIND_FILE || change->kind > RUNTIME_CHANGE_KIND_PATH_ENTRY) {
        return SPISOR_MALFORMED;
    }
    *json = cJSON_CreateObject();
    status = *json != NULL && add_texts(*json, change) ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
    if (status == SPISOR_OK) {
        status = add_key(*json, change);
    }
    if (status == SPISOR_OK) {
        status = add_value(*json, change->value);
    }
    if (status != SPISOR_OK) {
        cJSON_Delete(*json);
        *json = NULL;
    }
    return status;
}

/** The change as JSON once runtime_change_defect accepts it, refusing it as MALFORMED otherwise. */
static spisor_status usable_change(const runtime_change *change, cJSON **json, spisor_refusal *refusal) {
    const char *defect;
    spisor_status status;
    if (change == NULL || !spisor_has_shape(change->size, CHANGE_SHAPE)) {
        return refuse_change(refusal, "the change is absent or short of its first shape");
    }
    status = change_json(change, json);
    if (status == SPISOR_MALFORMED) {
        return refuse_change(refusal, "the change's kind, key or value is unusable");
    }
    defect = status == SPISOR_OK ? runtime_change_defect(*json) : NULL;
    if (defect != NULL) {
        cJSON_Delete(*json);
        *json = NULL;
        return refuse_change(refusal, defect);
    }
    return status;
}

static spisor_status status_of_outcome(const runtime_changes_outcome *outcome, runtime_changes_apply_answer *answer,
                                       spisor_refusal *refusal) {
    switch (outcome->answer) {
    case RUNTIME_CHANGES_RECORDED:
    case RUNTIME_CHANGES_UNNEEDED:
        answer->recorded = outcome->answer == RUNTIME_CHANGES_RECORDED ? 1 : 0;
        answer->sequence = outcome->sequence > 0 ? (uint64_t)outcome->sequence : 0;
        return SPISOR_OK;
    case RUNTIME_CHANGES_REFUSED:
        return spisor_refuse_as(refusal, SPISOR_REFUSED, outcome->reason, "nothing was changed or recorded");
    case RUNTIME_CHANGES_FAILED:
        return spisor_refuse_as(refusal, SPISOR_REFUSED, outcome->reason,
                                 "nothing was recorded; fix the cause and apply the change again");
    default:
        return SPISOR_OUT_OF_MEMORY;
    }
}

static spisor_status apply(void *context, const runtime_changes_apply_argument *argument,
                           runtime_changes_apply_answer *answer, spisor_refusal *refusal) {
    runtime_changes_outcome outcome;
    cJSON *change = NULL;
    spisor_status status;
    (void)context;
    if (argument == NULL || !spisor_has_shape(argument->size, APPLY_SHAPE) || answer == NULL ||
        !spisor_has_shape(answer->size, APPLY_ANSWER_SHAPE)) {
        return spisor_refuse_shape(refusal, "changes' apply");
    }
    if (!runtime_is_usable_home(argument->state)) {
        return runtime_refuse_place(refusal, "state");
    }
    if (argument->host == NULL) {
        return refuse_host(refusal);
    }
    status = usable_change(argument->change, &change, refusal);
    if (status != SPISOR_OK) {
        return status;
    }
    outcome = runtime_changes_apply(argument->state, argument->host, change);
    cJSON_Delete(change);
    return status_of_outcome(&outcome, answer, refusal);
}

spisor_status runtime_fill_drifted(void **storage, const cJSON *drifted, const runtime_change_drift **out,
                                  size_t *count) {
    runtime_change_drift *filled;
    const cJSON *entry;
    size_t index = 0;
    if (!runtime_storage_take_array(storage, (size_t)cJSON_GetArraySize(drifted), sizeof *filled, (void **)&filled)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    cJSON_ArrayForEach(entry, drifted) {
        const cJSON *sequence = cJSON_GetObjectItemCaseSensitive(entry, "sequence");
        filled[index].sequence = cJSON_IsNumber(sequence) ? (uint64_t)sequence->valuedouble : 0;
        if (!runtime_storage_copy(storage, cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "kind")),
                                  &filled[index].kind) ||
            !runtime_storage_copy(storage, cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "detail")),
                                  &filled[index].detail)) {
            return SPISOR_OUT_OF_MEMORY;
        }
        index++;
    }
    *out = filled;
    *count = index;
    return SPISOR_OK;
}

static spisor_status fill_reversed(const cJSON *reversed, runtime_changes_reverse_answer *answer) {
    const cJSON *count = cJSON_GetObjectItemCaseSensitive(reversed, "reversed");
    spisor_status status = runtime_fill_drifted(&answer->storage, cJSON_GetObjectItemCaseSensitive(reversed, "drifted"),
                                                &answer->drifted, &answer->drifted_count);
    if (status != SPISOR_OK) {
        runtime_release_stored_answer(answer, REVERSE_ANSWER_SHAPE);
        return status;
    }
    answer->reversed = cJSON_IsNumber(count) ? (uint64_t)count->valuedouble : 0;
    return SPISOR_OK;
}

static spisor_status reverse(void *context, const runtime_changes_reverse_argument *argument,
                             runtime_changes_reverse_answer *answer, spisor_refusal *refusal) {
    cJSON *operation_refusal = NULL;
    cJSON *reversed;
    spisor_status status;
    (void)context;
    if (argument == NULL || !spisor_has_shape(argument->size, REVERSE_SHAPE) ||
        !SPISOR_IS_EMPTY_COUNTED_ANSWER(answer, REVERSE_ANSWER_SHAPE, answer->drifted_count)) {
        return spisor_refuse_shape(refusal, "changes' reverse");
    }
    if (!runtime_is_usable_home(argument->state)) {
        return runtime_refuse_place(refusal, "state");
    }
    if (argument->host == NULL) {
        return refuse_host(refusal);
    }
    reversed = runtime_changes_reverse(argument->state, argument->host, &operation_refusal);
    status = reversed == NULL ? runtime_refuse_json(refusal, operation_refusal) : fill_reversed(reversed, answer);
    cJSON_Delete(reversed);
    return status;
}

static void release_reverse_answer(void *context, runtime_changes_reverse_answer *answer) {
    (void)context;
    runtime_release_stored_answer(answer, REVERSE_ANSWER_SHAPE);
}

/** Every change of the entry as JSON, freed; NULL unless the answer is OK, the first unusable one refused. */
static spisor_status usable_entry(const runtime_changes_settle_argument *argument, cJSON **entry,
                                  spisor_refusal *refusal) {
    spisor_status status = SPISOR_OK;
    *entry = cJSON_CreateArray();
    for (size_t index = 0; *entry != NULL && status == SPISOR_OK && index < argument->change_count; index++) {
        cJSON *change = NULL;
        status = usable_change(argument->changes[index].change, &change, refusal);
        if (status == SPISOR_OK && !cJSON_AddItemToArray(*entry, change)) {
            cJSON_Delete(change);
            status = SPISOR_OUT_OF_MEMORY;
        }
    }
    if (*entry == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    const char *conflict = status == SPISOR_OK ? runtime_entry_conflict(*entry) : NULL;
    if (conflict != NULL) {
        status = spisor_refuse_as(refusal, SPISOR_MALFORMED, conflict, RUNTIME_ENTRY_CONFLICT_FIX);
    }
    if (status != SPISOR_OK) {
        cJSON_Delete(*entry);
        *entry = NULL;
    }
    return status;
}

static spisor_status fill_left(void **storage, const cJSON *paths, const char *reason, const char *fix,
                               runtime_change_left *left) {
    const cJSON *path;
    cJSON_ArrayForEach(path, paths) {
        const char *named = reason == NULL ? runtime_json_text(path, "path") : path->valuestring;
        const char *own = reason == NULL ? runtime_json_text(path, "reason") : reason;
        const char *mend = fix == NULL ? runtime_json_text(path, "fix") : fix;
        if (!runtime_storage_copy(storage, named, &left->path) || !runtime_storage_copy(storage, own, &left->reason) ||
            !runtime_storage_copy(storage, mend, &left->fix)) {
            return SPISOR_OUT_OF_MEMORY;
        }
        left++;
    }
    return SPISOR_OK;
}

/** What is named for one reason and what to do about it, or each for its own with both NULL. */
typedef struct left_group {
    const cJSON *paths;
    const char *reason;
    const char *fix;
} left_group;

#define LEFT_GROUPS 4

static spisor_status fill_settled(const runtime_changes_settling *settling, runtime_changes_settle_answer *answer) {
    const left_group groups[LEFT_GROUPS] = {
        {settling->named.told, NULL, NULL},
        {settling->named.asides, RUNTIME_LEFT_ASIDE_REASON, RUNTIME_LEFT_ASIDE_FIX},
        {settling->leftovers.paths, RUNTIME_LEFT_STUCK_REASON, RUNTIME_LEFT_STUCK_FIX RUNTIME_REINSTALL_FIX},
        {settling->leftovers.changed, RUNTIME_LEFT_CHANGED_REASON, RUNTIME_LEFT_CHANGED_FIX RUNTIME_REINSTALL_FIX}};
    runtime_change_left *left = NULL;
    size_t count = 0;
    for (size_t group = 0; group < LEFT_GROUPS; group++) {
        count += (size_t)cJSON_GetArraySize(groups[group].paths);
    }
    if (count == 0) {
        return SPISOR_OK;
    }
    if (!runtime_storage_take_array(&answer->storage, count, sizeof *left, (void **)&left)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    spisor_status status = SPISOR_OK;
    runtime_change_left *next = left;
    for (size_t group = 0; status == SPISOR_OK && group < LEFT_GROUPS; group++) {
        status = fill_left(&answer->storage, groups[group].paths, groups[group].reason, groups[group].fix, next);
        next += cJSON_GetArraySize(groups[group].paths);
    }
    if (status != SPISOR_OK) {
        runtime_release_stored_answer(answer, SETTLE_ANSWER_SHAPE);
        return status;
    }
    answer->left = left;
    answer->left_count = count;
    return SPISOR_OK;
}

static cJSON *unregistered(void) {
    return runtime_refusal("the host is not registered at the version that writes its entry",
                           "register it first, then write its entry");
}

/** Whether the host is registered at the version that calls; 0 with *refusal set, or NULL when memory runs out. */
static int is_registered(const runtime_changes_settle_argument *argument, cJSON **refusal) {
    cJSON *registration = NULL;
    runtime_registry_answer loaded = runtime_registry_load(argument->state, argument->host, &registration);
    const char *version = runtime_json_text(registration, "version");
    int is_current = version != NULL && strcmp(version, argument->version) == 0;
    *refusal = is_current || loaded == RUNTIME_REGISTRY_OUT_OF_MEMORY ? NULL : unregistered();
    cJSON_Delete(registration);
    return is_current;
}

/** Whether nobody replaced the version that calls, so that it writes over nothing newer than itself. */
static int may_write(const runtime_changes_settle_argument *argument, cJSON **refusal) {
    return argument->cache == NULL
               ? runtime_may_name_no_folders(argument->host, refusal)
               : runtime_is_version_in_use(argument->cache, argument->host, argument->version, refusal) &&
                     is_registered(argument, refusal);
}

static int finish_registration(const runtime_changes_settle_argument *argument, cJSON **refusal) {
    return argument->cache == NULL || runtime_finish_native_row_held(argument->cache, argument->host, refusal);
}

static spisor_status look_held(const runtime_changes_settle_argument *argument, const cJSON *entry,
                               spisor_refusal *refusal) {
    cJSON *reason = NULL;
    int is_free = runtime_changes_settle_look(argument->state, argument->host, argument->root, entry, &reason);
    return is_free ? SPISOR_OK : runtime_refuse_json(refusal, reason);
}

static spisor_status settle_held(const runtime_changes_settle_argument *argument, const cJSON *entry,
                                 runtime_changes_settle_answer *answer, spisor_refusal *refusal) {
    runtime_changes_settling settling = {
        .state = argument->state, .host = argument->host, .root = argument->root, .changes = entry};
    cJSON *reason = NULL;
    spisor_status status;
    if (!may_write(argument, &reason) || !runtime_changes_settle_start(&settling, &reason)) {
        status = runtime_refuse_json(refusal, reason);
    } else if (!runtime_changes_settle_sweep(&settling)) {
        status = SPISOR_OUT_OF_MEMORY;
    } else if (!finish_registration(argument, &reason)) {
        status = runtime_refuse_json(refusal, reason);
    } else {
        status = fill_settled(&settling, answer);
    }
    runtime_changes_settle_end(&settling);
    return status;
}

/** Settles entry, or only looks what stands in its way when answer is NULL. */
static spisor_status settle_locked(const runtime_changes_settle_argument *argument, const cJSON *entry,
                                   runtime_changes_settle_answer *answer, spisor_refusal *refusal) {
    spisor_lock *guard = NULL;
    spisor_status locked = runtime_hosts_lock(argument->state, &guard);
    if (locked == SPISOR_OUT_OF_MEMORY) {
        return SPISOR_OUT_OF_MEMORY;
    }
    if (locked != SPISOR_OK) {
        return spisor_refuse_as(refusal, SPISOR_REFUSED, "the registry lock under the state place could not be taken",
                                "check that the hosts directory under the state place can be written");
    }
    spisor_status status = answer == NULL ? look_held(argument, entry, refusal)
                                          : settle_held(argument, entry, answer, refusal);
    spisor_unlock(guard);
    return status;
}

static int has_settle_shape(const runtime_changes_settle_argument *argument) {
    return argument != NULL && spisor_has_shape(argument->size, SETTLE_SHAPE) &&
           (argument->changes != NULL || argument->change_count == 0);
}

/** Checks what argument says, then settles or looks as settle_locked. */
static spisor_status settle_checked(const runtime_changes_settle_argument *argument,
                                    runtime_changes_settle_answer *answer, spisor_refusal *refusal) {
    cJSON *entry = NULL;
    if (!runtime_is_usable_home(argument->state)) {
        return runtime_refuse_place(refusal, "state");
    }
    if (argument->cache != NULL && !runtime_is_usable_home(argument->cache)) {
        return runtime_refuse_place(refusal, "cache");
    }
    if (argument->cache != NULL && argument->version == NULL) {
        return spisor_refuse_as(refusal, SPISOR_MALFORMED, "the call names a cache and no version of the host",
                                "send the version of the host that is calling, as its host.json has it");
    }
    if (argument->root != NULL && !runtime_is_usable_home(argument->root)) {
        return spisor_refuse_as(refusal, SPISOR_MALFORMED, "the root of the entry is not an absolute directory",
                                "send root as the absolute folder that belongs to the entry alone, or NULL for none");
    }
    if (argument->host == NULL) {
        return refuse_host(refusal);
    }
    spisor_status status = usable_entry(argument, &entry, refusal);
    if (status == SPISOR_OK) {
        status = settle_locked(argument, entry, answer, refusal);
    }
    cJSON_Delete(entry);
    return status;
}

static spisor_status settle(void *context, const runtime_changes_settle_argument *argument,
                            runtime_changes_settle_answer *answer, spisor_refusal *refusal) {
    (void)context;
    return has_settle_shape(argument) && SPISOR_IS_EMPTY_COUNTED_ANSWER(answer, SETTLE_ANSWER_SHAPE, answer->left_count)
               ? settle_checked(argument, answer, refusal)
               : spisor_refuse_shape(refusal, "changes' settle");
}

static spisor_status look(void *context, const runtime_changes_settle_argument *argument, spisor_refusal *refusal) {
    (void)context;
    return has_settle_shape(argument) ? settle_checked(argument, NULL, refusal)
                                      : spisor_refuse_shape(refusal, "changes' look");
}

static void release_settle_answer(void *context, runtime_changes_settle_answer *answer) {
    (void)context;
    runtime_release_stored_answer(answer, SETTLE_ANSWER_SHAPE);
}

static const runtime_changes_definition definition = {
    sizeof(runtime_changes_definition), NULL, apply, reverse, release_reverse_answer, spisor_release_refusal,
    settle, release_settle_answer, look,
};

RUNTIME_DEFINITION_API const void *runtime_changes_definition_of(void) {
    return &definition;
}
