#include "action_stays.h"

#include <string.h>

#include "action_setting.h"
#include "json_members.h"
#include "json_service.h"
#include "spisor/allocation.h"
#include "text_builder.h"

#define DONE "Done."

static size_t length_without_space_behind(const char *text) {
    size_t length = strlen(text);
    while (length > 0 && strchr(" \t\r\n", text[length - 1]) != NULL) {
        length--;
    }
    return length;
}

char *runtime_text_with_kept(const char *text, const char *kept) {
    size_t length = text == NULL ? 0 : length_without_space_behind(text);
    if (length == 0) {
        return spisor_memory_duplicate_text(kept);
    }
    char *before = spisor_memory_duplicate_text(text);
    if (before == NULL) {
        return NULL;
    }
    before[length] = '\0';
    const char *parts[] = {before, strchr(".!?", before[length - 1]) != NULL ? " But " : ". But ", kept};
    char *told = spisor_joined_text(parts, 3);
    spisor_memory_release(before);
    return told;
}

/** Has object hold text as name, in the place of what it holds there; 0 when memory runs out. */
static int put_text(cJSON *object, const char *name, const char *text) {
    cJSON *item = cJSON_CreateString(text);
    if (cJSON_GetObjectItemCaseSensitive(object, name) == NULL) {
        return runtime_add_owned(object, name, item);
    }
    if (item == NULL || !cJSON_ReplaceItemInObjectCaseSensitive(object, name, item)) {
        cJSON_Delete(item);
        return 0;
    }
    return 1;
}

/** What says of kept, in as little as can be said, what it speaks of. */
static const char *shortest_of(const char *kept) {
    if (strncmp(kept, RUNTIME_STILL_RUNS, sizeof RUNTIME_STILL_RUNS - 1) != 0) {
        return RUNTIME_STAYS;
    }
    return kept[sizeof RUNTIME_STILL_RUNS - 1] == '\0' ? RUNTIME_STILL_RUNS
                                                      : RUNTIME_STILL_RUNS RUNTIME_KEPT_JOINT RUNTIME_STAYS;
}

/** Puts kept behind the text object holds as name, or behind without where it holds none. */
static int tell_in(cJSON *object, const char *name, const char *without, const char *kept) {
    const char *text = runtime_json_nonempty_text(object, name);
    char *told = runtime_text_with_kept(text == NULL ? without : text, kept);
    int is_told = (told != NULL && put_text(object, name, told)) || put_text(object, name, shortest_of(kept));
    spisor_memory_release(told);
    return is_told;
}

/** The result of answer as an object that can say something, what it was before standing in it as `answer`. */
static cJSON *speaking_result(cJSON *answer) {
    cJSON *result = cJSON_GetObjectItemCaseSensitive(answer, "result");
    if (cJSON_IsObject(result)) {
        return result;
    }
    cJSON *speaking = cJSON_CreateObject();
    int is_nothing = result == NULL || cJSON_IsNull(result);
    if (speaking != NULL && !is_nothing && !runtime_add_owned(speaking, "answer", cJSON_Duplicate(result, 1))) {
        cJSON_Delete(speaking);
        return NULL;
    }
    cJSON_DeleteItemFromObjectCaseSensitive(answer, "result");
    return runtime_add_owned(answer, "result", speaking) ? speaking : NULL;
}

static int tell_success(cJSON *answer, const char *kept) {
    cJSON *result = cJSON_GetObjectItemCaseSensitive(answer, "result");
    if (cJSON_IsString(result)) {
        return tell_in(answer, "result", DONE, kept);
    }
    if (runtime_is_question(result)) {
        return tell_in(cJSON_GetObjectItemCaseSensitive(result, "ask"), "say", NULL, kept);
    }
    cJSON *speaking = speaking_result(answer);
    return speaking != NULL && tell_in(speaking, "said", DONE, kept);
}

int runtime_tell_kept(cJSON *answer) {
    cJSON *kept = cJSON_DetachItemFromObjectCaseSensitive(answer, "kept");
    if (kept == NULL) {
        return 1;
    }
    int is_told = cJSON_GetObjectItemCaseSensitive(answer, "failure") != NULL ? tell_in(answer, "failure", NULL, kept->valuestring)
                                                         : tell_success(answer, kept->valuestring);
    cJSON_Delete(kept);
    return is_told;
}
