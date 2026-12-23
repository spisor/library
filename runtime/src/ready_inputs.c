#include "ready_inputs.h"

#include <string.h>

#include "action_inputs.h"
#include "allocation.h"
#include "cache_refusal.h"
#include "json_members.h"

static int is_of_type(const cJSON *declaration, const char *wanted) {
    const char *type = runtime_json_text(declaration, "type");
    return type != NULL && strcmp(type, wanted) == 0;
}

static int is_choice_of(const cJSON *declaration, const char *text) {
    const cJSON *choice;
    cJSON_ArrayForEach(choice, cJSON_GetObjectItemCaseSensitive(declaration, "choices")) {
        if (strcmp(choice->valuestring, text) == 0) {
            return 1;
        }
    }
    return 0;
}

static cJSON *choice_refusal(const cJSON *declaration, const char *text) {
    cJSON *choices = cJSON_GetObjectItemCaseSensitive(declaration, "choices");
    char *offered = cJSON_PrintUnformatted(choices);
    const char *parts[4] = {"the input ", declaration->string, " cannot be ", text};
    const char *fix_parts[2] = {"give it one of ", offered};
    char *fix = offered == NULL ? NULL : runtime_cache_text(fix_parts, 2);
    cJSON *refusal = fix == NULL ? NULL : runtime_cache_refusal(parts, 4, fix);
    spisor_memory_release(fix);
    cJSON_free(offered);
    return refusal;
}

/** Adds the length bytes at start to list, the blanks around them left out, unless nothing is left; 0 out of memory. */
static int add_entry(cJSON *list, const char *start, size_t length) {
    while (length > 0 && (*start == ' ' || *start == '\t')) {
        start++;
        length--;
    }
    while (length > 0 && (start[length - 1] == ' ' || start[length - 1] == '\t')) {
        length--;
    }
    if (length == 0) {
        return 1;
    }
    char *entry = spisor_memory_allocate(length + 1);
    if (entry == NULL) {
        return 0;
    }
    memcpy(entry, start, length);
    entry[length] = 0;
    cJSON *item = cJSON_CreateString(entry);
    spisor_memory_release(entry);
    if (item == NULL || !cJSON_AddItemToArray(list, item)) {
        cJSON_Delete(item);
        return 0;
    }
    return 1;
}

static cJSON *split_at_commas(const char *text) {
    cJSON *list = cJSON_CreateArray();
    while (list != NULL) {
        size_t length = strcspn(text, ",");
        if (!add_entry(list, text, length)) {
            cJSON_Delete(list);
            return NULL;
        }
        if (text[length] == 0) {
            break;
        }
        text += length + 1;
    }
    return list;
}

static int split_given_list(cJSON *input, const cJSON *declaration, const char *text) {
    cJSON *list = split_at_commas(text);
    if (list == NULL || !cJSON_ReplaceItemInObjectCaseSensitive(input, declaration->string, list)) {
        cJSON_Delete(list);
        return 0;
    }
    return 1;
}

int runtime_ready_inputs(const cJSON *description, const char *action, cJSON *input, cJSON **refusal) {
    const cJSON *declaration;
    cJSON_ArrayForEach(declaration, runtime_action_inputs(description, action)) {
        const char *text = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(input, declaration->string));
        if (text != NULL && is_of_type(declaration, "choice") && !is_choice_of(declaration, text)) {
            *refusal = choice_refusal(declaration, text);
            return 0;
        }
        if (text != NULL && is_of_type(declaration, "list") && !split_given_list(input, declaration, text)) {
            return 0;
        }
    }
    return 1;
}
