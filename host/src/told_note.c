#include "told_note.h"

#include <stdio.h>
#include <string.h>

#include "json_members.h"
#include "launch_note.h"
#include "spisor/allocation.h"

#define TOLD_BYTE_LIMIT 4096

/** The first of the lines that fit TOLD_BYTE_LIMIT, with how many more there are; NULL when memory runs out. */
static cJSON *noted_lines(const cJSON *told) {
    cJSON *lines = cJSON_CreateArray();
    size_t bytes = 0;
    int left = cJSON_GetArraySize(told);
    const cJSON *line;
    int added = lines != NULL;
    cJSON_ArrayForEach(line, told) {
        bytes += strlen(line->valuestring);
        if (!added || bytes > TOLD_BYTE_LIMIT) {
            break;
        }
        added = cJSON_AddItemToArray(lines, cJSON_CreateString(line->valuestring));
        left--;
    }
    if (added && left > 0) {
        char more[48];
        snprintf(more, sizeof more, "spisor: and %d more\n", left);
        added = cJSON_AddItemToArray(lines, cJSON_CreateString(more));
    }
    if (!added) {
        cJSON_Delete(lines);
        return NULL;
    }
    return lines;
}

int host_add_told_lines(cJSON *environment, const cJSON *told) {
    cJSON *note = runtime_launch_note_in(environment);
    cJSON *lines = note == NULL ? NULL : noted_lines(told);
    int has_lines = lines != NULL && cJSON_AddItemToObject(note, "told", lines);
    char *text = has_lines ? cJSON_PrintUnformatted(note) : NULL;
    cJSON *variable = text == NULL ? NULL : cJSON_CreateString(text);
    int added = variable != NULL && cJSON_ReplaceItemInObjectCaseSensitive(environment, RUNTIME_LAUNCH_NOTE, variable);
    if (!added) {
        cJSON_Delete(variable);
    }
    if (!has_lines) {
        cJSON_Delete(lines);
    }
    cJSON_free(text);
    cJSON_Delete(note);
    return added;
}

char *host_told_at_launch(const cJSON *environment, const char *loader_id) {
    cJSON *note = runtime_launch_note_in(environment);
    const char *noted = runtime_json_text(note, "loader");
    const cJSON *lines = noted != NULL && strcmp(noted, loader_id) == 0
                         ? cJSON_GetObjectItemCaseSensitive(note, "told") : NULL;
    char *told = NULL;
    const cJSON *line;
    cJSON_ArrayForEach(line, lines) {
        const char *parts[2] = {told == NULL ? "" : told, cJSON_GetStringValue(line)};
        char *longer = parts[1] == NULL ? NULL : spisor_joined_text(parts, 2);
        if (longer != NULL) {
            spisor_memory_release(told);
            told = longer;
        }
    }
    cJSON_Delete(note);
    return told;
}
