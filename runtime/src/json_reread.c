#include "json_reread.h"

#include <string.h>

#include "json_members.h"
#include "json_with_comments.h"
#include "spisor/allocation.h"

static const char *segment_at(const cJSON *key, int depth) {
    return cJSON_GetArrayItem(key, depth)->valuestring;
}

static cJSON *child_made(cJSON *object, const char *name) {
    cJSON *child = cJSON_GetObjectItemCaseSensitive(object, name);
    return child != NULL ? child : cJSON_AddObjectToObject(object, name);
}

/** Sets value at key in root; 0 when memory runs out or a key on the way is no object. */
static int set_member(cJSON *root, const cJSON *key, const cJSON *value) {
    int last = cJSON_GetArraySize(key) - 1;
    cJSON *object = root;
    for (int depth = 0; object != NULL && depth < last; depth++) {
        object = child_made(object, segment_at(key, depth));
    }
    cJSON *copy = object == NULL ? NULL : cJSON_Duplicate(value, 1);
    int is_set = copy != NULL && (cJSON_GetObjectItemCaseSensitive(object, segment_at(key, last)) != NULL
                                      ? cJSON_ReplaceItemInObjectCaseSensitive(object, segment_at(key, last), copy)
                                      : cJSON_AddItemToObject(object, segment_at(key, last), copy));
    if (!is_set) {
        cJSON_Delete(copy);
    }
    return is_set;
}

static void remove_member(cJSON *root, const cJSON *key, int depth) {
    cJSON_DeleteItemFromObjectCaseSensitive(runtime_json_object_at(root, key, depth), segment_at(key, depth));
}

static void remove_what_was_emptied(cJSON *root, const cJSON *key, int created_from, cJSON *now) {
    for (int depth = cJSON_GetArraySize(key) - 2; depth >= created_from && depth >= 0; depth--) {
        const cJSON *object = runtime_json_object_at(root, key, depth + 1);
        if (object != NULL && object->child == NULL && runtime_json_object_at(now, key, depth + 1) == NULL) {
            remove_member(root, key, depth);
        }
    }
}

/** @implNote Written out rather than compared by cJSON, for which a number past the greatest double is unequal to itself. */
static json_reread_answer is_same(const cJSON *expected, const cJSON *now) {
    char *left = cJSON_PrintUnformatted(expected);
    char *right = cJSON_PrintUnformatted(now);
    json_reread_answer answer = left == NULL || right == NULL ? JSON_REREAD_OUT_OF_MEMORY
                                : strcmp(left, right) == 0    ? JSON_REREAD_AS_ASKED
                                                              : JSON_REREAD_DIFFERENT;
    spisor_memory_release(left);
    spisor_memory_release(right);
    return answer;
}

json_reread_answer json_reread_set(const cJSON *before, const cJSON *key, const cJSON *value,
                                   const json_edit_text *edited) {
    json_text_state state;
    cJSON *now = json_read_with_comments(edited->bytes, edited->length, &state);
    if (now == NULL) {
        return state == JSON_TEXT_OUT_OF_MEMORY ? JSON_REREAD_OUT_OF_MEMORY : JSON_REREAD_DIFFERENT;
    }
    cJSON *expected = cJSON_Duplicate(before, 1);
    int is_made = expected != NULL && set_member(expected, key, value);
    json_reread_answer answer = is_made ? is_same(expected, now) : JSON_REREAD_OUT_OF_MEMORY;
    cJSON_Delete(expected);
    cJSON_Delete(now);
    return answer;
}

json_reread_answer json_reread_removal(const cJSON *before, const cJSON *key, int created_from,
                                       const json_edit_text *edited) {
    json_text_state state;
    cJSON *now = json_read_with_comments(edited->bytes, edited->length, &state);
    if (now == NULL) {
        return state == JSON_TEXT_OUT_OF_MEMORY ? JSON_REREAD_OUT_OF_MEMORY : JSON_REREAD_DIFFERENT;
    }
    cJSON *expected = cJSON_Duplicate(before, 1);
    json_reread_answer answer = JSON_REREAD_OUT_OF_MEMORY;
    if (expected != NULL) {
        remove_member(expected, key, cJSON_GetArraySize(key) - 1);
        remove_what_was_emptied(expected, key, created_from, now);
        answer = is_same(expected, now);
    }
    cJSON_Delete(expected);
    cJSON_Delete(now);
    return answer;
}
