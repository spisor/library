#ifndef RUNTIME_TEST_CHANGES_CALL_H
#define RUNTIME_TEST_CHANGES_CALL_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spisor/allocation.h"
#include "cJSON.h"
#include "check.h"
#include "runtime/changes.h"
#include "spisor/status.h"
#include "spisor/value.h"
#include "vector_reader.h"
#include "json_members.h"

/**
 * @file
 * Calls the changes definition with a change a test writes as JSON, in the shape the record stores, and answers what
 * the definition answered as JSON a test reads: {recorded, sequence?} for apply, {reversed, drifted: [{sequence, kind,
 * detail}]} for reverse. Test code only: the JSON is the test's data, never the boundary.
 */

/** What a call answered: its status, the answer as JSON (NULL unless OK), and the refusal's texts. */
typedef struct changes_result {
    spisor_status status;
    cJSON *tree;
    char detail[1024];
    char fix[1024];
} changes_result;

static inline uint32_t changes_kind_of(const char *kind) {
    static const char *const names[] = {"file", "directory", "json-key", "profile-line", "path-entry"};
    for (uint32_t index = 0; kind != NULL && index < 5; index++) {
        if (strcmp(kind, names[index]) == 0) {
            return index + 1;
        }
    }
    return 0;
}

static inline void changes_keep_refusal(changes_result *result, const spisor_refusal *refusal) {
    snprintf(result->detail, sizeof result->detail, "%s", refusal->detail == NULL ? "" : refusal->detail);
    snprintf(result->fix, sizeof result->fix, "%s", refusal->fix == NULL ? "" : refusal->fix);
}

/** A change as the definition takes it, read from a test's JSON, which it borrows; changes_release_read releases it. */
typedef struct changes_read {
    runtime_change change;
    spisor_value_tree value;
    const char **segments;
} changes_read;

static inline void changes_read_json(const cJSON *json, changes_read *read) {
    const cJSON *key = cJSON_GetObjectItemCaseSensitive(json, "key");
    const char **segments = spisor_memory_allocate_zeroed((size_t)cJSON_GetArraySize(key) + 1, sizeof *segments);
    runtime_change change = SPISOR_INIT(runtime_change);
    spisor_value_tree value = SPISOR_INIT(spisor_value_tree);
    read->value = value;
    read->segments = segments;
    change.kind = changes_kind_of(runtime_json_text(json, "kind"));
    change.path = runtime_json_text(json, "path");
    change.content = runtime_json_text(json, "content");
    change.executable = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json, "executable"));
    change.file = runtime_json_text(json, "file");
    for (const cJSON *segment = key == NULL ? NULL : key->child; segment != NULL; segment = segment->next) {
        segments[change.key_count++] = cJSON_GetStringValue(segment);
    }
    change.key = segments;
    if (cJSON_GetObjectItemCaseSensitive(json, "value") != NULL) {
        CHECK(spisor_vector_value(json, "value", &read->value));
        change.value = &read->value.root;
    }
    change.create = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json, "create"));
    change.line = runtime_json_text(json, "line");
    change.directory = runtime_json_text(json, "directory");
    change.home = runtime_json_text(json, "home");
    change.source = runtime_json_text(json, "source");
    change.shell = runtime_json_text(json, "shell");
    change.place = runtime_json_text(json, "place");
    read->change = change;
}

static inline void changes_release_read(changes_read *read) {
    spisor_value_release(&read->value);
    spisor_memory_release(read->segments);
}

/** Applies the change a test wrote for host in state, deleting the change. */
static inline changes_result changes_apply_call(const char *state, const char *host, cJSON *json) {
    const runtime_changes_definition *changes = runtime_changes_definition_of();
    changes_read read;
    runtime_changes_apply_argument argument = SPISOR_INIT(runtime_changes_apply_argument);
    runtime_changes_apply_answer answer = SPISOR_INIT(runtime_changes_apply_answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    changes_result result;
    memset(&result, 0, sizeof result);
    changes_read_json(json, &read);
    argument.state = state;
    argument.host = host;
    argument.change = &read.change;
    result.status = changes->apply(changes->context, &argument, &answer, &refusal);
    if (result.status == SPISOR_OK) {
        result.tree = cJSON_CreateObject();
        cJSON_AddBoolToObject(result.tree, "recorded", answer.recorded != 0);
        if (answer.sequence > 0) {
            cJSON_AddNumberToObject(result.tree, "sequence", (double)answer.sequence);
        }
    }
    changes_keep_refusal(&result, &refusal);
    changes->release_refusal(changes->context, &refusal);
    changes_release_read(&read);
    cJSON_Delete(json);
    return result;
}

static inline cJSON *changes_left_json(const runtime_changes_settle_answer *answer) {
    cJSON *left = cJSON_CreateArray();
    for (size_t index = 0; index < answer->left_count; index++) {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "path", answer->left[index].path);
        cJSON_AddStringToObject(item, "reason", answer->left[index].reason);
        cJSON_AddStringToObject(item, "fix", answer->left[index].fix);
        cJSON_AddItemToArray(left, item);
    }
    return left;
}

/**
 * Settles the entry a test wrote as an array of changes for host in state and, unless NULL, the cache of its set,
 * deleting it; the tree is what was left.
 */
static inline changes_result changes_settle_in_call(const char *state, const char *cache, const char *host,
                                                    const char *version, const char *root, cJSON *entry) {
    const runtime_changes_definition *changes = runtime_changes_definition_of();
    size_t count = (size_t)cJSON_GetArraySize(entry);
    changes_read *read = spisor_memory_allocate_zeroed(count + 1, sizeof *read);
    runtime_settled_change *settled = spisor_memory_allocate_zeroed(count + 1, sizeof *settled);
    runtime_changes_settle_argument argument = SPISOR_INIT(runtime_changes_settle_argument);
    runtime_changes_settle_answer answer = SPISOR_INIT(runtime_changes_settle_answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    changes_result result;
    memset(&result, 0, sizeof result);
    for (size_t index = 0; index < count; index++) {
        changes_read_json(cJSON_GetArrayItem(entry, (int)index), &read[index]);
        settled[index].change = &read[index].change;
    }
    argument.state = state;
    argument.host = host;
    argument.root = root;
    argument.changes = settled;
    argument.change_count = count;
    argument.cache = cache;
    argument.version = version;
    result.status = changes->settle(changes->context, &argument, &answer, &refusal);
    result.tree = result.status == SPISOR_OK ? changes_left_json(&answer) : NULL;
    changes_keep_refusal(&result, &refusal);
    changes->release_settle_answer(changes->context, &answer);
    changes->release_refusal(changes->context, &refusal);
    for (size_t index = 0; index < count; index++) {
        changes_release_read(&read[index]);
    }
    spisor_memory_release(settled);
    spisor_memory_release(read);
    cJSON_Delete(entry);
    return result;
}

static inline changes_result changes_settle_call(const char *state, const char *host, const char *root,
                                                 cJSON *entry) {
    return changes_settle_in_call(state, NULL, host, NULL, root, entry);
}

/** Looks whether the entry a test wrote as an array of changes could be settled for host in state, deleting it. */
static inline changes_result changes_look_call(const char *state, const char *host, const char *root, cJSON *entry) {
    const runtime_changes_definition *changes = runtime_changes_definition_of();
    size_t count = (size_t)cJSON_GetArraySize(entry);
    changes_read *read = spisor_memory_allocate_zeroed(count + 1, sizeof *read);
    runtime_settled_change *asked = spisor_memory_allocate_zeroed(count + 1, sizeof *asked);
    runtime_changes_settle_argument argument = SPISOR_INIT(runtime_changes_settle_argument);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    changes_result result;
    memset(&result, 0, sizeof result);
    for (size_t index = 0; index < count; index++) {
        changes_read_json(cJSON_GetArrayItem(entry, (int)index), &read[index]);
        asked[index].change = &read[index].change;
    }
    argument.state = state;
    argument.host = host;
    argument.root = root;
    argument.changes = asked;
    argument.change_count = count;
    result.status = changes->look(changes->context, &argument, &refusal);
    changes_keep_refusal(&result, &refusal);
    changes->release_refusal(changes->context, &refusal);
    for (size_t index = 0; index < count; index++) {
        changes_release_read(&read[index]);
    }
    spisor_memory_release(asked);
    spisor_memory_release(read);
    cJSON_Delete(entry);
    return result;
}

/** Reverses every change of host in state. */
static inline changes_result changes_reverse_call(const char *state, const char *host) {
    const runtime_changes_definition *changes = runtime_changes_definition_of();
    runtime_changes_reverse_argument argument = SPISOR_INIT(runtime_changes_reverse_argument);
    runtime_changes_reverse_answer answer = SPISOR_INIT(runtime_changes_reverse_answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    changes_result result;
    memset(&result, 0, sizeof result);
    argument.state = state;
    argument.host = host;
    result.status = changes->reverse(changes->context, &argument, &answer, &refusal);
    if (result.status == SPISOR_OK) {
        cJSON *drifted;
        result.tree = cJSON_CreateObject();
        cJSON_AddNumberToObject(result.tree, "reversed", (double)answer.reversed);
        drifted = cJSON_AddArrayToObject(result.tree, "drifted");
        for (size_t index = 0; index < answer.drifted_count; index++) {
            cJSON *entry = cJSON_CreateObject();
            cJSON_AddNumberToObject(entry, "sequence", (double)answer.drifted[index].sequence);
            cJSON_AddStringToObject(entry, "kind", answer.drifted[index].kind);
            cJSON_AddStringToObject(entry, "detail", answer.drifted[index].detail);
            cJSON_AddItemToArray(drifted, entry);
        }
    }
    changes_keep_refusal(&result, &refusal);
    changes->release_reverse_answer(changes->context, &answer);
    changes->release_refusal(changes->context, &refusal);
    return result;
}

#endif
