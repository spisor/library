#include "action_declaration.h"

#include <string.h>

#include "json_members.h"

#define FILE_ENDING ".json"

typedef const char *(*member_rule)(const cJSON *description, const cJSON *action, const cJSON *value);

typedef struct member_check {
    const char *name;
    member_rule rule;
    const char *fix;
} member_check;

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static const char *confirm_problem(const cJSON *description, const cJSON *action, const cJSON *value) {
    (void)description;
    (void)action;
    return runtime_json_is_nonempty_text(value) ? NULL : "with a confirm that is not the question to ask";
}

static const char *tone_problem(const cJSON *description, const cJSON *action, const cJSON *value) {
    (void)description;
    (void)action;
    return cJSON_IsString(value) && strcmp(value->valuestring, "danger") == 0 ? NULL : "with a tone that is not danger";
}

static const char *answers_problem(const cJSON *description, const cJSON *action, const cJSON *value) {
    (void)description;
    (void)action;
    return cJSON_IsString(value) && strcmp(value->valuestring, "items") == 0 ? NULL
                                                                             : "with an answers that is not items";
}

int runtime_is_shown_input(const cJSON *action, const char *name) {
    const cJSON *declaration = member(member(action, "inputs"), name);
    return declaration != NULL && !runtime_is_secret_input(declaration);
}

static int is_shown_input(const cJSON *action, const cJSON *name) {
    return cJSON_IsString(name) && runtime_is_shown_input(action, name->valuestring);
}

static const char *item_problem(const cJSON *description, const cJSON *action, const cJSON *value) {
    (void)description;
    return is_shown_input(action, value) ? NULL : "with an item that names none of its inputs, or a secret one";
}

static const char *states_problem(const cJSON *description, const cJSON *action, const cJSON *value) {
    const cJSON *state;
    (void)description;
    if (!cJSON_IsArray(value) || value->child == NULL || member(action, "item") == NULL) {
        return "with states that are no list of an item's states";
    }
    cJSON_ArrayForEach(state, value) {
        if (!runtime_json_is_nonempty_text(state)) {
            return "with a state that is not text";
        }
    }
    return NULL;
}

/** Whether members names inputs of action alone, at least one. */
static int maps_inputs(const cJSON *action, const cJSON *members) {
    const cJSON *input;
    if (!cJSON_IsObject(members) || members->child == NULL) {
        return 0;
    }
    cJSON_ArrayForEach(input, members) {
        if (!is_shown_input(action, input)) {
            return 0;
        }
    }
    return 1;
}

/** Whether one of members takes the action's item, whose value is the plugin's own and none the user typed. */
static int takes_item(const cJSON *action, const cJSON *members) {
    const cJSON *item = member(action, "item");
    const cJSON *input;
    cJSON_ArrayForEach(input, members) {
        if (item != NULL && strcmp(input->valuestring, item->valuestring) == 0) {
            return 1;
        }
    }
    return 0;
}

/** Whether a setting that adds a record names in `until`, where it has one, an input and the setting it waits in. */
static int is_until(const cJSON *description, const cJSON *action, const cJSON *setting) {
    const cJSON *until = member(setting, "until");
    const char *key = runtime_json_text(until, "key");
    return until == NULL ||
           (member(setting, "add") != NULL && is_shown_input(action, member(until, "input")) && key != NULL &&
            strcmp(key, runtime_json_text(setting, "key")) != 0 && member(member(description, "settings"), key) != NULL);
}

/** @implNote A secret is refused in a setting, since a settings file is no place for one. */
static const char *setting_problem(const cJSON *description, const cJSON *action, const cJSON *value) {
    const char *key = runtime_json_text(value, "key");
    const cJSON *add = member(value, "add");
    const cJSON *remove = member(value, "remove");
    if (key == NULL || member(member(description, "settings"), key) == NULL) {
        return "with a setting whose key is none of the plugin's settings";
    }
    if ((add == NULL) == (remove == NULL)) {
        return "with a setting that does not say either what it adds or what it removes";
    }
    if (!is_until(description, action, value)) {
        return "with a setting whose until names no input that is asked for and no other setting to wait in";
    }
    if (!maps_inputs(action, add == NULL ? remove : add)) {
        return "with a setting whose members do not each name an input of the action that is no secret";
    }
    return add != NULL && takes_item(action, add)
               ? "with a setting that adds the item it runs on, which the plugin names and not the user"
               : NULL;
}

/** Whether name is a JSON file right beside the manifest, on every system. */
static int is_plain_file(const char *name) {
    size_t length = name == NULL ? 0 : strlen(name);
    size_t ending = sizeof FILE_ENDING - 1;
    return length > ending && name[0] != '.' && strcmp(name + length - ending, FILE_ENDING) == 0 &&
           strspn(name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") == length;
}

const char *runtime_ready_problem(const cJSON *action, const cJSON *value) {
    if (!is_plain_file(runtime_json_text(value, "file"))) {
        return "with a ready that names no JSON file beside the manifest";
    }
    return is_shown_input(action, member(value, "input"))
               ? NULL
               : "with a ready whose input is none of its inputs, or a secret one";
}

static const char *ready_problem(const cJSON *description, const cJSON *action, const cJSON *value) {
    (void)description;
    return runtime_ready_problem(action, value);
}

static const member_check CHECKS[] = {
    {"confirm", confirm_problem, "write confirm as the question the user answers before the action runs"},
    {"tone", tone_problem, "write tone as danger for an action that destroys something, or leave it out"},
    {"answers", answers_problem, "write answers as items for the action that lists the plugin's items, or leave it out"},
    {"item", item_problem, "name in item the input that takes the id of the item the action runs on"},
    {"states", states_problem, "list in states the states of an item the action is offered for, beside an item"},
    {"setting", setting_problem,
     "declare setting as {\"key\": <a setting that is a list>, \"add\" or \"remove\": {<member>: <input>}}"},
    {"ready", ready_problem, "declare ready as {\"file\": <a .json file beside the manifest>, \"input\": <an input>}"},
};

static int is_action(const cJSON *description, const cJSON *action, runtime_action_input_fault *fault) {
    for (size_t index = 0; index < sizeof CHECKS / sizeof *CHECKS; index++) {
        const cJSON *value = member(action, CHECKS[index].name);
        const char *problem = value == NULL ? NULL : CHECKS[index].rule(description, action, value);
        if (problem != NULL) {
            runtime_action_input_fault found = {action->string, NULL, problem, CHECKS[index].fix};
            *fault = found;
            return 0;
        }
    }
    return 1;
}

int runtime_are_actions(const cJSON *description, runtime_action_input_fault *fault) {
    const cJSON *action;
    if (!runtime_are_action_inputs(description, fault)) {
        return 0;
    }
    cJSON_ArrayForEach(action, member(description, "actions")) {
        if (!is_action(description, action, fault)) {
            return 0;
        }
    }
    return 1;
}

const cJSON *runtime_action_setting(const cJSON *description, const char *action) {
    return member(member(member(description, "actions"), action), "setting");
}
