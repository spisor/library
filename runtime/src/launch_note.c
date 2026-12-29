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

static int is_noted(const char *text) {
    return text != NULL && text[0] != '\0';
}

cJSON *runtime_launch_note_in(const cJSON *environment) {
    const char *text = value_in(environment, RUNTIME_LAUNCH_NOTE);
    int out_of_memory = 0;
    return is_noted(text) ? runtime_parse_node_json((const uint8_t *)text, strlen(text), &out_of_memory) : NULL;
}

/** What note says was changed, NULL for one of another shape, as any program may have written it. */
static const cJSON *changed_in(const cJSON *note) {
    const cJSON *changed = member(note, "changed");
    const cJSON *change;
    cJSON_ArrayForEach(change, changed) {
        if (!cJSON_IsObject(change)) {
            return NULL;
        }
    }
    return cJSON_IsObject(changed) ? changed : NULL;
}

/**
 * The note an environment carries. `is_unread` where one could not be read, here or in a launch around: which variables
 * hold a secret of a launch further out is then unknown. `is_unreadable` while no launch has told the user of it.
 */
typedef struct carried_note {
    cJSON *json;
    const cJSON *changed;
    int is_unreadable;
    int is_unread;
} carried_note;

/** Reads the note of environment into note, whose json the caller frees; 0 when memory runs out. */
static int read_note(const cJSON *environment, carried_note *note) {
    const char *text = value_in(environment, RUNTIME_LAUNCH_NOTE);
    int out_of_memory = 0;
    *note = (carried_note){0};
    if (is_noted(text)) {
        note->json = runtime_parse_node_json((const uint8_t *)text, strlen(text), &out_of_memory);
        note->changed = changed_in(note->json);
        note->is_unreadable = note->changed == NULL || cJSON_IsTrue(member(note->json, "unreadable"));
        note->is_unread = note->is_unreadable || cJSON_IsTrue(member(note->json, "unread"));
    }
    return !out_of_memory;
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

static int add_mark(cJSON *note, const char *name, int is_marked) {
    return !is_marked || cJSON_AddTrueToObject(note, name) != NULL;
}

/** Adds a note of what `carried` keeps from others: its secrets' names, and that it is unread; 0 when memory runs out. */
static int add_note_of_secrets(cJSON *users, const carried_note *carried) {
    cJSON *note = cJSON_CreateObject();
    cJSON *changed = cJSON_AddObjectToObject(note, "changed");
    int added = changed != NULL && add_secret_names(changed, carried->changed) && 
                add_mark(note, carried->is_unreadable ? "unreadable" : "unread", carried->is_unread) &&
                ((changed->child == NULL && !carried->is_unread) || add_note_text(users, note));
    cJSON_Delete(note);
    return added;
}

cJSON *runtime_users_environment(const cJSON *environment) {
    carried_note note;
    cJSON *users = read_note(environment, &note) ? cJSON_CreateObject() : NULL;
    if (users != NULL && !(add_untouched(users, environment, note.changed) &&
                           add_replaced(users, environment, note.changed) && add_note_of_secrets(users, &note))) {
        cJSON_Delete(users);
        users = NULL;
    }
    cJSON_Delete(note.json);
    return users;
}

static int append_name(cJSON *names, const char *name) {
    cJSON *text = cJSON_CreateString(name);
    if (cJSON_AddItemToArray(names, text)) {
        return 1;
    }
    cJSON_Delete(text);
    return 0;
}

cJSON *runtime_unrestored_names(const cJSON *environment) {
    carried_note note;
    cJSON *names = read_note(environment, &note) ? cJSON_CreateArray() : NULL;
    int added = names != NULL && (!note.is_unreadable || append_name(names, RUNTIME_LAUNCH_NOTE));
    const cJSON *change;
    cJSON_ArrayForEach(change, note.changed) {
        added = added && (!is_secret(change) || append_name(names, change->string));
    }
    cJSON_Delete(note.json);
    if (!added) {
        cJSON_Delete(names);
        return NULL;
    }
    return names;
}

/** The variables to note by their name alone: those `names` has, or with `are_all` every one. */
typedef struct secret_names {
    const cJSON *names;
    int are_all;
} secret_names;

static int names_variable(const secret_names *secrets, const char *variable) {
    const cJSON *name;
    if (secrets->are_all) {
        return 1;
    }
    cJSON_ArrayForEach(name, secrets->names) {
        if (spisor_environment_names_match(RUNTIME_HOST_IS_WINDOWS, name->valuestring, variable)) {
            return 1;
        }
    }
    return 0;
}

static int add_change(cJSON *changed, const secret_names *secrets, const char *name, const char *set, const char *before) {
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
static int add_changes(cJSON *changed, const cJSON *environment, const cJSON *before,
                       const secret_names *secrets) {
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

/** Adds the names of the secrets the note environment carries has, *is_unread set for one unread; 0 when memory runs out. */
static int add_secrets_around(cJSON *changed, const cJSON *environment, int *is_unread) {
    carried_note note;
    int added = read_note(environment, &note) && add_secret_names(changed, note.changed);
    *is_unread = *is_unread || note.is_unread;
    cJSON_Delete(note.json);
    return added;
}

int runtime_add_launch_note(cJSON *environment, const cJSON *before, const cJSON *secrets, const char *loader_id) {
    cJSON *note = cJSON_CreateObject();
    cJSON *changed = cJSON_AddObjectToObject(note, "changed");
    secret_names named = {secrets, 0};
    int is_whole = changed != NULL && add_secrets_around(changed, before, &named.are_all) &&
                   add_secrets_around(changed, environment, &named.are_all) &&
                   add_changes(changed, environment, before, &named) && 
                   add_mark(note, "unread", named.are_all) &&
                   cJSON_AddStringToObject(note, "loader", loader_id) != NULL;
    spisor_drop_environment_variable(environment, RUNTIME_LAUNCH_NOTE, RUNTIME_HOST_IS_WINDOWS);
    int added = is_whole && add_note_text(environment, note);
    cJSON_Delete(note);
    return added;
}
