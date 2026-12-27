#include "native_answer.h"

#include <string.h>

#include "allocation.h"
#include "install_support.h"
#include "json_members.h"
#include "json_service.h"
#include "text_builder.h"

#define BETWEEN "; "

/** What is to be told of a host and how to mend it, each a list in one text. */
typedef struct told_texts {
    spisor_text message;
    spisor_text fix;
} told_texts;

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static void add_part(spisor_text *list, const char *part) {
    if (part == NULL || part[0] == 0) {
        return;
    }
    if (list->length > 0) {
        spisor_text_add(list, BETWEEN);
    }
    spisor_text_add(list, part);
}

/** add_part unless the list has it already, since most files left ask for the same. */
static void add_fix(spisor_text *list, const char *fix) {
    if (fix != NULL && (list->length == 0 || strstr(list->bytes, fix) == NULL)) {
        add_part(list, fix);
    }
}

static void tell_missing(told_texts *told, const cJSON *missing) {
    add_part(&told->message, runtime_json_text(missing, "message"));
    add_fix(&told->fix, runtime_json_text(missing, "fix"));
}

static void tell_left(told_texts *told, const cJSON *left) {
    const cJSON *row;
    cJSON_ArrayForEach(row, left) {
        const char *path = runtime_json_text(row, "path");
        const char *reason = runtime_json_text(row, "reason");
        if (path == NULL || reason == NULL) {
            continue;
        }
        const char *parts[3] = {path, ": ", reason};
        char *line = spisor_joined_text(parts, 3);
        told->message.failed = told->message.failed || line == NULL;
        add_part(&told->message, line);
        add_fix(&told->fix, runtime_json_text(row, "fix"));
        spisor_memory_release(line);
    }
}

static void tell_said(told_texts *told, const cJSON *said) {
    const cJSON *row;
    cJSON_ArrayForEach(row, said) {
        add_part(&told->message, runtime_json_text(row, "message"));
        add_fix(&told->fix, runtime_json_text(row, "fix"));
    }
}

/** Adds the text list holds under name, or nothing for an empty one; 0 when memory runs out. */
static int add_told(cJSON *entry, const char *name, spisor_text *list) {
    int is_empty = list->length == 0 && !list->failed;
    char *text = is_empty ? NULL : spisor_text_finish(list);
    int added = is_empty || (text != NULL && cJSON_AddStringToObject(entry, name, text) != NULL);
    spisor_memory_release(text);
    return added;
}

static cJSON *entry_of(const cJSON *answered) {
    told_texts told;
    const cJSON *entry = member(answered, "entry");
    cJSON *shown = cJSON_CreateObject();
    spisor_text_start(&told.message);
    spisor_text_start(&told.fix);
    tell_missing(&told, member(answered, "missing"));
    tell_left(&told, member(entry, "left"));
    tell_said(&told, member(answered, "said"));
    int built = shown != NULL && cJSON_AddBoolToObject(shown, "written", cJSON_IsTrue(member(entry, "written"))) != NULL &&
                add_told(shown, "message", &told.message) && add_told(shown, "fix", &told.fix);
    spisor_text_discard(&told.fix);
    spisor_text_discard(&told.message);
    if (!built) {
        cJSON_Delete(shown);
        return NULL;
    }
    return shown;
}

cJSON *runtime_native_answer_row(const char *id, const char *label, const cJSON *answered) {
    cJSON *row = cJSON_CreateObject();
    int built = row != NULL && cJSON_AddStringToObject(row, "id", id) != NULL &&
                cJSON_AddStringToObject(row, "label", label) != NULL &&
                runtime_json_add_text(row, "home", runtime_json_text(answered, "home")) &&
                runtime_install_copy_into(row, "commands", member(answered, "commands")) &&
                runtime_install_copy_into(row, "refusedCommands", member(answered, "refusedCommands")) &&
                runtime_add_owned(row, "entry", entry_of(answered));
    if (!built) {
        cJSON_Delete(row);
        return NULL;
    }
    return row;
}
