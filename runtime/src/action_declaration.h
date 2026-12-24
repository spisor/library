#ifndef RUNTIME_ACTION_DECLARATION_H
#define RUNTIME_ACTION_DECLARATION_H

#include "action_inputs.h"

/**
 * Whether every action of description, a manifest, declares its inputs as runtime_are_action_inputs has it and what an
 * interface reads beside them in the shape CONTENT.md gives: `confirm`, `tone`, `answers`, `item`, `states`,
 * `setting` and `ready`; 0 with fault filled for the first that does not.
 */
int runtime_are_actions(const cJSON *description, runtime_action_input_fault *fault);

/** Why `value` is no `ready` of the action, a static text; NULL when it is one. */
const char *runtime_ready_problem(const cJSON *action, const cJSON *value);

/** Whether the action declares an input of the name that is no secret. */
int runtime_is_shown_input(const cJSON *action, const char *name);

/** The `setting` member action declares, {key, add} or {key, remove}, borrowed; NULL when it declares none. */
const cJSON *runtime_action_setting(const cJSON *description, const char *action);

#endif
