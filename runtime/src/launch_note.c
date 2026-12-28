#include "launch_note.h"

#include <string.h>

#include "environment_names.h"
#include "json_members.h"
#include "paths.h"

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

static const cJSON *change_of(const cJSON *changed, const char *name) {
    const cJSON *change;
    cJSON_ArrayForEach(change, changed) {
        if (spisor_environment_names_match(RUNTIME_HOST_IS_WINDOWS, change->string, name)) {
            return change;
        }
    }
    return NULL;
}

/**
 * Whether value is what the launch left, where an empty variable and none are one: a system may pass on the first as
 * the second.
 */
static int is_as_launched(const cJSON *change, const char *value) {
    const char *set = cJSON_GetStringValue(member(change, "set"));
    return strcmp(set == NULL ? "" : set, value == NULL ? "" : value) == 0;
}

/** Adds what the user set themselves, inside the launch or around it untouched; 0 when memory runs out. */
static int add_untouched(cJSON *users, const cJSON *environment, const cJSON *changed) {
    const cJSON *variable;
    cJSON_ArrayForEach(variable, environment) {
        const cJSON *change = change_of(changed, variable->string);
        int is_note = spisor_environment_names_match(RUNTIME_HOST_IS_WINDOWS, variable->string, RUNTIME_LAUNCH_NOTE);
        if (!is_note && (change == NULL || !is_as_launched(change, variable->valuestring)) &&
            cJSON_AddStringToObject(users, variable->string, variable->valuestring) == NULL) {
            return 0;
        }
    }
    return 1;
}

/** Adds what the user had where the launch put something else that still stands; 0 when memory runs out. */
static int add_replaced(cJSON *users, const cJSON *environment, const cJSON *changed) {
    const cJSON *change;
    cJSON_ArrayForEach(change, changed) {
        const char *before = cJSON_GetStringValue(member(change, "before"));
        if (before != NULL && is_as_launched(change, value_in(environment, change->string)) &&
            cJSON_AddStringToObject(users, change->string, before) == NULL) {
            return 0;
        }
    }
    return 1;
}

cJSON *runtime_users_environment(const cJSON *environment) {
    cJSON *note = runtime_launch_note_in(environment);
    const cJSON *changed = member(note, "changed");
    cJSON *users = cJSON_CreateObject();
    if (users != NULL && !(add_untouched(users, environment, changed) && add_replaced(users, environment, changed))) {
        cJSON_Delete(users);
        users = NULL;
    }
    cJSON_Delete(note);
    return users;
}

static int add_change(cJSON *changed, const char *name, const char *set, const char *before) {
    cJSON *change = cJSON_AddObjectToObject(changed, name);
    return change != NULL && runtime_json_add_text(change, "set", set) &&
           runtime_json_add_text(change, "before", before);
}

/** Adds every variable in which environment differs from before; 0 when memory runs out. */
static int add_changes(cJSON *changed, const cJSON *environment, const cJSON *before) {
    const cJSON *variable;
    cJSON_ArrayForEach(variable, environment) {
        const char *own = value_in(before, variable->string);
        if ((own == NULL || strcmp(own, variable->valuestring) != 0) &&
            !add_change(changed, variable->string, variable->valuestring, own)) {
            return 0;
        }
    }
    cJSON_ArrayForEach(variable, before) {
        if (value_in(environment, variable->string) == NULL &&
            !add_change(changed, variable->string, NULL, variable->valuestring)) {
            return 0;
        }
    }
    return 1;
}

int runtime_add_launch_note(cJSON *environment, const cJSON *before, const char *loader_id) {
    cJSON_DeleteItemFromObject(environment, RUNTIME_LAUNCH_NOTE);
    cJSON *note = cJSON_CreateObject();
    cJSON *changed = cJSON_AddObjectToObject(note, "changed");
    int is_whole = changed != NULL && add_changes(changed, environment, before) &&
                   cJSON_AddStringToObject(note, "loader", loader_id) != NULL;
    char *text = is_whole ? cJSON_PrintUnformatted(note) : NULL;
    int added = text != NULL && cJSON_AddStringToObject(environment, RUNTIME_LAUNCH_NOTE, text) != NULL;
    cJSON_free(text);
    cJSON_Delete(note);
    return added;
}
