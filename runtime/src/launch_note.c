#include "launch_note.h"

#include <string.h>

#include "environment_names.h"
#include "json_members.h"
#include "node_json_file.h"
#include "paths.h"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static const char *value_in(const cJSON *environment, const char *name) {
    return spisor_environment_variable(environment, name, RUNTIME_HOST_IS_WINDOWS);
}

/** The note environment carries; NULL for none or one that is no JSON, or with *out_of_memory set. */
static cJSON *read_note(const cJSON *environment, int *out_of_memory) {
    const char *text = value_in(environment, RUNTIME_LAUNCH_NOTE);
    *out_of_memory = 0;
    return text == NULL ? NULL : runtime_parse_node_json((const uint8_t *)text, strlen(text), out_of_memory);
}

cJSON *runtime_launch_note_in(const cJSON *environment) {
    int out_of_memory = 0;
    return read_note(environment, &out_of_memory);
}

/** What note says was changed, NULL for one of another shape, as any program may have written it. */
static const cJSON *changed_in(const cJSON *note) {
    const cJSON *changed = member(note, "changed");
    return cJSON_IsObject(changed) ? changed : NULL;
}

static int is_secret(const cJSON *change) {
    return cJSON_IsTrue(member(change, "secret"));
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
        if (!is_note && (change == NULL || is_secret(change) || !is_as_launched(change, variable->valuestring)) &&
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
        if (before != NULL && !is_secret(change) && is_as_launched(change, value_in(environment, change->string)) &&
            cJSON_AddStringToObject(users, change->string, before) == NULL) {
            return 0;
        }
    }
    return 1;
}

static int add_name_alone(cJSON *changed, const char *name) {
    return cJSON_AddTrueToObject(cJSON_AddObjectToObject(changed, name), "secret") != NULL;
}

/** Adds the name of each secret that `noted` has and changed does not; 0 when memory runs out. */
static int add_secret_names(cJSON *changed, const cJSON *noted) {
    const cJSON *change;
    cJSON_ArrayForEach(change, noted) {
        if (is_secret(change) && change_of(changed, change->string) == NULL && !add_name_alone(changed, change->string)) {
            return 0;
        }
    }
    return 1;
}

static int add_note_text(cJSON *environment, const cJSON *note) {
    char *text = cJSON_PrintUnformatted(note);
    int added = text != NULL && cJSON_AddStringToObject(environment, RUNTIME_LAUNCH_NOTE, text) != NULL;
    cJSON_free(text);
    return added;
}

/** Adds a note of the secrets alone that `noted` has, none for none; 0 when memory runs out. */
static int add_note_of_secrets(cJSON *users, const cJSON *noted) {
    cJSON *note = cJSON_CreateObject();
    cJSON *changed = cJSON_AddObjectToObject(note, "changed");
    int added = changed != NULL && add_secret_names(changed, noted) &&
                (changed->child == NULL || add_note_text(users, note));
    cJSON_Delete(note);
    return added;
}

cJSON *runtime_users_environment(const cJSON *environment) {
    int out_of_memory = 0;
    cJSON *note = read_note(environment, &out_of_memory);
    const cJSON *changed = changed_in(note);
    cJSON *users = out_of_memory ? NULL : cJSON_CreateObject();
    if (users != NULL && !(add_untouched(users, environment, changed) && add_replaced(users, environment, changed) &&
                           add_note_of_secrets(users, changed))) {
        cJSON_Delete(users);
        users = NULL;
    }
    cJSON_Delete(note);
    return users;
}

cJSON *runtime_unrestored_names(const cJSON *environment) {
    int out_of_memory = 0;
    cJSON *note = read_note(environment, &out_of_memory);
    cJSON *names = out_of_memory ? NULL : cJSON_CreateArray();
    const cJSON *change;
    cJSON_ArrayForEach(change, changed_in(note)) {
        cJSON *name = is_secret(change) ? cJSON_CreateString(change->string) : NULL;
        if (is_secret(change) && !cJSON_AddItemToArray(names, name)) {
            cJSON_Delete(name);
            cJSON_Delete(names);
            names = NULL;
            break;
        }
    }
    cJSON_Delete(note);
    return names;
}

static int names_variable(const cJSON *names, const char *variable) {
    const cJSON *name;
    cJSON_ArrayForEach(name, names) {
        if (spisor_environment_names_match(RUNTIME_HOST_IS_WINDOWS, name->valuestring, variable)) {
            return 1;
        }
    }
    return 0;
}

static int add_change(cJSON *changed, const cJSON *secrets, const char *name, const char *set, const char *before) {
    int is_note = spisor_environment_names_match(RUNTIME_HOST_IS_WINDOWS, name, RUNTIME_LAUNCH_NOTE);
    if (is_note || is_secret(change_of(changed, name))) {
        return 1;
    }
    if (names_variable(secrets, name)) {
        return add_name_alone(changed, name);
    }
    cJSON *change = cJSON_AddObjectToObject(changed, name);
    return change != NULL && runtime_json_add_text(change, "set", set) &&
           runtime_json_add_text(change, "before", before);
}

/** Adds every variable in which environment differs from before; 0 when memory runs out. */
static int add_changes(cJSON *changed, const cJSON *environment, const cJSON *before, const cJSON *secrets) {
    const cJSON *variable;
    cJSON_ArrayForEach(variable, environment) {
        const char *own = value_in(before, variable->string);
        if ((own == NULL || strcmp(own, variable->valuestring) != 0) &&
            !add_change(changed, secrets, variable->string, variable->valuestring, own)) {
            return 0;
        }
    }
    cJSON_ArrayForEach(variable, before) {
        if (value_in(environment, variable->string) == NULL &&
            !add_change(changed, secrets, variable->string, NULL, variable->valuestring)) {
            return 0;
        }
    }
    return 1;
}

/** Adds the names of the secrets the note environment carries has; 0 when memory runs out. */
static int add_secrets_around(cJSON *changed, const cJSON *environment) {
    int out_of_memory = 0;
    cJSON *note = read_note(environment, &out_of_memory);
    int added = !out_of_memory && add_secret_names(changed, changed_in(note));
    cJSON_Delete(note);
    return added;
}

int runtime_add_launch_note(cJSON *environment, const cJSON *before, const cJSON *secrets, const char *loader_id) {
    cJSON *note = cJSON_CreateObject();
    cJSON *changed = cJSON_AddObjectToObject(note, "changed");
    int is_whole = changed != NULL && add_secrets_around(changed, before) && add_secrets_around(changed, environment) &&
                   add_changes(changed, environment, before, secrets) &&
                   cJSON_AddStringToObject(note, "loader", loader_id) != NULL;
    cJSON_DeleteItemFromObject(environment, RUNTIME_LAUNCH_NOTE);
    int added = is_whole && add_note_text(environment, note);
    cJSON_Delete(note);
    return added;
}
