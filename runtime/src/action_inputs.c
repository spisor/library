#include "action_inputs.h"

#include <string.h>

#include "config_conversion.h"
#include "json_members.h"

#define TEXT_TYPE "text"
#define SECRET_TYPE "secret"
#define CHOICE_TYPE "choice"
#define LIST_TYPE "list"

static int fault_of(runtime_action_input_fault *fault, const char *action, const char *input, const char *problem,
                    const char *fix) {
    runtime_action_input_fault found = {action, input, problem, fix};
    *fault = found;
    return 0;
}

static int is_input_type(const cJSON *type) {
    static const char *const types[] = {TEXT_TYPE, SECRET_TYPE, CHOICE_TYPE, LIST_TYPE};
    for (size_t index = 0; index < sizeof types / sizeof *types; index++) {
        if (cJSON_IsString(type) && strcmp(type->valuestring, types[index]) == 0) {
            return 1;
        }
    }
    return 0;
}

static int is_of_type(const cJSON *declaration, const char *wanted) {
    const char *type = runtime_json_text(declaration, "type");
    return type != NULL && strcmp(type, wanted) == 0;
}

/** Whether a choice, and nothing else, lists the texts it may be. */
static int has_its_choices(const cJSON *declaration) {
    const cJSON *choices = cJSON_GetObjectItemCaseSensitive(declaration, "choices");
    return is_of_type(declaration, CHOICE_TYPE) ? cJSON_GetArraySize(choices) > 0 && runtime_are_setting_choices(choices)
                                                : choices == NULL;
}

static int is_input_declaration(const cJSON *declaration, const char *action, runtime_action_input_fault *fault) {
    const cJSON *label = cJSON_GetObjectItemCaseSensitive(declaration, "label");
    const cJSON *help = cJSON_GetObjectItemCaseSensitive(declaration, "help");
    const cJSON *optional = cJSON_GetObjectItemCaseSensitive(declaration, "optional");
    const cJSON *asked = cJSON_GetObjectItemCaseSensitive(declaration, "asked");
    if (!cJSON_IsObject(declaration)) {
        return fault_of(fault, action, declaration->string, "as something other than a record",
                        "declare each input as a record, such as {\"type\": \"secret\"}");
    }
    if (!is_input_type(cJSON_GetObjectItemCaseSensitive(declaration, "type"))) {
        return fault_of(fault, action, declaration->string, "with a type that is none of text, secret, choice and list",
                        "declare the input's type as text, secret, choice or list");
    }
    if (!has_its_choices(declaration)) {
        return fault_of(fault, action, declaration->string, "with choices that are not a choice's list of texts",
                        "list the texts a choice may be as its choices, and none on any other type");
    }
    if (help != NULL && !cJSON_IsString(help)) {
        return fault_of(fault, action, declaration->string, "with a help that is not text",
                        "declare the input's help as text, or leave it out");
    }
    if (label != NULL && !cJSON_IsString(label)) {
        return fault_of(fault, action, declaration->string, "with a label that is not text",
                        "declare the input's label as text, or leave it out");
    }
    if (asked != NULL && !cJSON_IsBool(asked)) {
        return fault_of(fault, action, declaration->string, "with an asked that is neither true nor false",
                        "declare the input's asked as true when the action's own answer asks for it, or leave it out");
    }
    if (optional != NULL && !cJSON_IsBool(optional)) {
        return fault_of(fault, action, declaration->string, "with an optional that is neither true nor false",
                        "declare the input's optional as true, or leave it out for an input the action needs");
    }
    return 1;
}

static int are_inputs(const cJSON *action, runtime_action_input_fault *fault) {
    const cJSON *inputs = cJSON_GetObjectItemCaseSensitive(action, "inputs");
    const cJSON *declaration;
    if (inputs != NULL && !cJSON_IsObject(inputs)) {
        return fault_of(fault, action->string, NULL, "with inputs that are not a record",
                        "declare inputs as a record of each input's name to its declaration, or leave it out");
    }
    cJSON_ArrayForEach(declaration, inputs) {
        if (!is_input_declaration(declaration, action->string, fault)) {
            return 0;
        }
    }
    return 1;
}

int runtime_are_action_inputs(const cJSON *description, runtime_action_input_fault *fault) {
    const cJSON *action;
    cJSON_ArrayForEach(action, cJSON_GetObjectItemCaseSensitive(description, "actions")) {
        if (!are_inputs(action, fault)) {
            return 0;
        }
    }
    return 1;
}

static const cJSON *declared_action(const cJSON *description, const char *action) {
    return cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(description, "actions"), action);
}

const cJSON *runtime_action_inputs(const cJSON *description, const char *action) {
    return cJSON_GetObjectItemCaseSensitive(declared_action(description, action), "inputs");
}

int runtime_is_secret_input(const cJSON *declaration) {
    return is_of_type(declaration, SECRET_TYPE);
}

int runtime_is_blank(const char *text) {
    return text[strspn(text, " \t")] == 0;
}

int runtime_is_optional_input(const cJSON *declaration) {
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(declaration, "optional")) ||
           cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(declaration, "asked"));
}

int runtime_takes_secrets(const cJSON *description, const char *action) {
    const cJSON *declaration;
    cJSON_ArrayForEach(declaration, runtime_action_inputs(description, action)) {
        if (runtime_is_secret_input(declaration)) {
            return 1;
        }
    }
    return 0;
}

cJSON *runtime_take_secret_inputs(const cJSON *description, const char *action, cJSON *input) {
    cJSON *secrets = cJSON_CreateObject();
    const cJSON *declaration;
    cJSON_ArrayForEach(declaration, runtime_action_inputs(description, action)) {
        cJSON *given = runtime_is_secret_input(declaration)
                           ? cJSON_DetachItemFromObjectCaseSensitive(input, declaration->string)
                           : NULL;
        if (given != NULL && !cJSON_AddItemToObject(secrets, declaration->string, given)) {
            cJSON_Delete(given);
            cJSON_Delete(secrets);
            return NULL;
        }
    }
    return secrets;
}
