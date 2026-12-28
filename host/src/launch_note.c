#include "launch_note.h"

#include <stdio.h>
#include <string.h>

#include "refusal_json.h"
#include "json_members.h"
#include "paths.h"
#include "spisor/allocation.h"
#include "environment_names.h"

#define TOLD_BYTE_LIMIT 4096

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static const char *value_in(const cJSON *environment, const char *name) {
    return spisor_environment_variable(environment, name, RUNTIME_HOST_IS_WINDOWS);
}

static cJSON *note_in(const cJSON *environment) {
    const char *text = value_in(environment, HOST_LAUNCH_NOTE);
    return text == NULL ? NULL : cJSON_Parse(text);
}

static int still_holds(const cJSON *variable, const cJSON *set) {
    const cJSON *noted;
    cJSON_ArrayForEach(noted, set) {
        if (spisor_environment_names_match(RUNTIME_HOST_IS_WINDOWS, noted->string, variable->string)) {
            return cJSON_IsString(noted) && strcmp(noted->valuestring, variable->valuestring) == 0;
        }
    }
    return 0;
}

cJSON *host_users_environment(const cJSON *environment) {
    cJSON *note = note_in(environment);
    const cJSON *set = member(note, "set");
    cJSON *users = cJSON_CreateObject();
    const cJSON *variable;
    cJSON_ArrayForEach(variable, environment) {
        int is_note = spisor_environment_names_match(RUNTIME_HOST_IS_WINDOWS, variable->string, HOST_LAUNCH_NOTE);
        if (!is_note && !still_holds(variable, set) &&
            cJSON_AddStringToObject(users, variable->string, variable->valuestring) == NULL) {
            cJSON_Delete(users);
            users = NULL;
            break;
        }
    }
    cJSON_Delete(note);
    return users;
}

/** {name: value} of every variable environment holds that before does not, or holds with another value. */
static cJSON *set_since(const cJSON *environment, const cJSON *before) {
    cJSON *set = cJSON_CreateObject();
    const cJSON *variable;
    cJSON_ArrayForEach(variable, environment) {
        const char *own = value_in(before, variable->string);
        int is_new = own == NULL || strcmp(own, variable->valuestring) != 0;
        if (is_new && cJSON_AddStringToObject(set, variable->string, variable->valuestring) == NULL) {
            cJSON_Delete(set);
            return NULL;
        }
    }
    return set;
}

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

int host_add_launch_note(cJSON *environment, const cJSON *before, const char *loader_id, const cJSON *told) {
    cJSON *set = set_since(environment, before);
    cJSON *lines = noted_lines(told);
    cJSON *note = cJSON_CreateObject();
    int has_set = set != NULL && cJSON_AddItemToObject(note, "set", set);
    int has_told = lines != NULL && cJSON_AddItemToObject(note, "told", lines);
    char *text = has_set && has_told && cJSON_AddStringToObject(note, "loader", loader_id) != NULL
                     ? cJSON_PrintUnformatted(note)
                     : NULL;
    int added = text != NULL && cJSON_AddStringToObject(environment, HOST_LAUNCH_NOTE, text) != NULL;
    cJSON_free(text);
    cJSON_Delete(note);
    if (!has_set) {
        cJSON_Delete(set);
    }
    if (!has_told) {
        cJSON_Delete(lines);
    }
    return added;
}

char *host_told_at_launch(const cJSON *environment, const char *loader_id) {
    cJSON *note = note_in(environment);
    const char *noted = runtime_json_text(note, "loader");
    const cJSON *lines = noted != NULL && strcmp(noted, loader_id) == 0 ? member(note, "told") : NULL;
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
