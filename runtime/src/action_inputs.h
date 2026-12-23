#ifndef RUNTIME_ACTION_INPUTS_H
#define RUNTIME_ACTION_INPUTS_H

#include <stddef.h>

#include "cJSON.h"

/** What is wrong with the `inputs` an action of a manifest declares, `problem` following the action and input named. */
typedef struct runtime_action_input_fault {
    const char *action;
    const char *input;
    const char *problem;
    const char *fix;
} runtime_action_input_fault;

/**
 * Whether every action of description, a manifest, declares its `inputs` as a record of each input's name to
 * {type, label?, help?, optional?, choices?}, the type `text`, `secret`, `choice` or `list`, or declares none; 0 with fault filled for the first that does not.
 *
 * @implNote A misspelt `secret` read as plain text would put the secret on a command line, so an unknown type is
 * refused.
 */
int runtime_are_action_inputs(const cJSON *description, runtime_action_input_fault *fault);

/** The inputs action declares, a record in the order declared, borrowed; NULL when it declares none. */
const cJSON *runtime_action_inputs(const cJSON *description, const char *action);

/** Whether declaration, one member of an action's inputs, is a secret. */
int runtime_is_secret_input(const cJSON *declaration);

/** Whether text holds nothing but spaces and tabs, which is no secret. */
int runtime_is_blank(const char *text);

/** Whether declaration, one member of an action's inputs, may be left out. */
int runtime_is_optional_input(const cJSON *declaration);

/** Whether action declares an input that is a secret. */
int runtime_takes_secrets(const cJSON *description, const char *action);

/** Moves every secret action declares from input into a new object, in the order declared; NULL out of memory. */
cJSON *runtime_take_secret_inputs(const cJSON *description, const char *action, cJSON *input);

#endif
