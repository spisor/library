#include "exposed_input.h"

#include <stdint.h>
#include <string.h>

#include "ascii.h"
#include "action_declaration.h"
#include "action_inputs.h"
#include "allocation.h"
#include "refusal_json.h"
#include "json_members.h"
#include "json_service.h"
#include "naula/json.h"

#define EXPOSED_FIX                                                                                                \
    "leave it out: spisor-host action asks for it on the terminal without showing it, or reads it from its standard " \
    "input when that is no terminal. If it was typed as part of a command, the shell's history may hold it, so replace it"

cJSON *runtime_input_object(const char *text, cJSON **refusal) {
    cJSON *input = NULL;
    int out_of_memory = naula_json_parse_keeping_last_value((const uint8_t *)text, strlen(text), &input,
                                                            &(const char *){NULL}) == NAULA_OUT_OF_MEMORY;
    if (!cJSON_IsObject(input)) {
        cJSON_Delete(input);
        *refusal = out_of_memory ? NULL
                                 : runtime_refusal("the action's input is no JSON object",
                                                   "give the action's inputs as one JSON object, each input's name to "
                                                   "its value");
        return NULL;
    }
    return input;
}

static int declares(const cJSON *description, const char *action) {
    const cJSON *actions = cJSON_GetObjectItemCaseSensitive(description, "actions");
    return cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(actions, action));
}

static const char *plugin_of(const cJSON *description) {
    const char *id = runtime_json_text(description, "id");
    return id == NULL ? "the plugin" : id;
}

static cJSON *fault_refusal(const cJSON *description, const runtime_action_input_fault *fault) {
    const char *parts[7] = {plugin_of(description), " declares the action ", fault->action,
                            fault->input == NULL ? "" : "'s input ", fault->input == NULL ? "" : fault->input, " ",
                            fault->problem};
    return spisor_refusal_json(parts, 7, fault->fix);
}

static cJSON *undeclared_action_refusal(const cJSON *description, const char *action) {
    const char *parts[3] = {plugin_of(description), " declares no action ", action};
    return spisor_refusal_json(parts, 3, "run an action the plugin lists under actions");
}

static cJSON *secret_refusal(const cJSON *description, const char *action, const char *input) {
    const char *parts[6] = {"the input ", input, " of ", plugin_of(description), "'s ", action};
    char *named = spisor_joined_text(parts, 6);
    const char *message[2] = {named, " is a secret, which a command line would show to every program of this user"};
    cJSON *refusal = named == NULL ? NULL : spisor_refusal_json(message, 2, EXPOSED_FIX);
    spisor_memory_release(named);
    return refusal;
}

static cJSON *undeclared_input_refusal(const cJSON *description, const char *action, const char *input) {
    const char *parts[5] = {plugin_of(description), "'s ", action, " declares no input ", input};
    return spisor_refusal_json(parts, 5, "give only the inputs the action declares in the plugin's manifest");
}

/** Why member, one of the inputs given, cannot be on a command line; NULL when it can, or with *out_of_memory set. */
static cJSON *member_refusal(const cJSON *description, const char *action, const cJSON *member, int *out_of_memory) {
    const cJSON *inputs = runtime_action_inputs(description, action);
    const cJSON *declaration = cJSON_GetObjectItemCaseSensitive(inputs, member->string);
    int secret = runtime_is_secret_input(declaration);
    int undeclared = inputs != NULL && declaration == NULL;
    cJSON *refusal = secret       ? secret_refusal(description, action, member->string)
                     : undeclared ? undeclared_input_refusal(description, action, member->string)
                                  : NULL;
    *out_of_memory = refusal == NULL && (secret || undeclared);
    return refusal;
}

cJSON *runtime_exposed_input_refusal(const cJSON *description, const char *action, const cJSON *input,
                                     int *out_of_memory) {
    runtime_action_input_fault fault;
    int readable = runtime_are_actions(description, &fault);
    int declared = declares(description, action);
    cJSON *refusal = NULL;
    *out_of_memory = 0;
    if (!readable || !declared) {
        refusal = readable ? undeclared_action_refusal(description, action) : fault_refusal(description, &fault);
        *out_of_memory = refusal == NULL;
        return refusal;
    }
    const cJSON *member;
    cJSON_ArrayForEach(member, input) {
        refusal = member_refusal(description, action, member, out_of_memory);
        if (refusal != NULL || *out_of_memory) {
            return refusal;
        }
    }
    return NULL;
}

static cJSON *text_needed_refusal(const char *const parts[5], const char *input) {
    const char *fix_parts[3] = {"run it again with --input ", input, "=<value>"};
    char *fix = spisor_joined_text(fix_parts, 3);
    cJSON *refusal = fix == NULL ? NULL : spisor_refusal_json(parts, 5, fix);
    spisor_memory_release(fix);
    return refusal;
}

static cJSON *needs_refusal(const cJSON *description, const char *action, const cJSON *declaration) {
    const char *parts[5] = {plugin_of(description), "'s ", action, " needs the input ", declaration->string};
    return runtime_is_secret_input(declaration)
               ? spisor_refusal_json(parts, 5, "give the secret with the action's other inputs")
               : text_needed_refusal(parts, declaration->string);
}

/** The argument the action's own call declares, which an input is laid over; NULL when it declares none. */
static const cJSON *own_argument(const cJSON *description, const char *action) {
    const cJSON *actions = cJSON_GetObjectItemCaseSensitive(description, "actions");
    const cJSON *call = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(actions, action), "call");
    return cJSON_GetObjectItemCaseSensitive(call, "argument");
}

static int is_given(const cJSON *declaration, const cJSON *input, const cJSON *own) {
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(input, declaration->string);
    if (value == NULL) {
        return cJSON_GetObjectItemCaseSensitive(own, declaration->string) != NULL;
    }
    return !cJSON_IsString(value) || (runtime_is_secret_input(declaration) ? !spisor_is_blank(value->valuestring)
                                                                          : value->valuestring[0] != 0);
}

cJSON *runtime_missing_input_refusal(const cJSON *description, const char *action, const cJSON *input, int with_secrets,
                                     int *out_of_memory) {
    const cJSON *own = own_argument(description, action);
    const cJSON *declaration;
    *out_of_memory = 0;
    cJSON_ArrayForEach(declaration, runtime_action_inputs(description, action)) {
        int looked_at = with_secrets || !runtime_is_secret_input(declaration);
        if (looked_at && !is_given(declaration, input, own) && !runtime_is_optional_input(declaration)) {
            cJSON *refusal = needs_refusal(description, action, declaration);
            *out_of_memory = refusal == NULL;
            return refusal;
        }
    }
    return NULL;
}
