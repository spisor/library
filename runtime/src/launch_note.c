#include "launch_note.h"

#include <string.h>

#include "paths.h"
#include "environment_names.h"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static const char *value_in(const cJSON *environment, const char *name) {
    return spisor_environment_variable(environment, name, RUNTIME_HOST_IS_WINDOWS);
}

cJSON *runtime_launch_note_in(const cJSON *environment) {
    const char *text = value_in(environment, RUNTIME_LAUNCH_NOTE);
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

cJSON *runtime_users_environment(const cJSON *environment) {
    cJSON *note = runtime_launch_note_in(environment);
    const cJSON *set = member(note, "set");
    cJSON *users = cJSON_CreateObject();
    const cJSON *variable;
    cJSON_ArrayForEach(variable, environment) {
        int is_note = spisor_environment_names_match(RUNTIME_HOST_IS_WINDOWS, variable->string, RUNTIME_LAUNCH_NOTE);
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

int runtime_add_launch_note(cJSON *environment, const cJSON *before, const char *loader_id) {
    cJSON *set = set_since(environment, before);
    cJSON *note = cJSON_CreateObject();
    int has_set = set != NULL && cJSON_AddItemToObject(note, "set", set);
    int is_whole = has_set && cJSON_AddStringToObject(note, "loader", loader_id) != NULL;
    char *text = is_whole ? cJSON_PrintUnformatted(note) : NULL;
    int added = text != NULL && cJSON_AddStringToObject(environment, RUNTIME_LAUNCH_NOTE, text) != NULL;
    cJSON_free(text);
    cJSON_Delete(note);
    if (!has_set) {
        cJSON_Delete(set);
    }
    return added;
}
