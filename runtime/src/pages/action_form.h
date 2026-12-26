#ifndef RUNTIME_PAGES_ACTION_FORM_H
#define RUNTIME_PAGES_ACTION_FORM_H

#include <stddef.h>

#include "cJSON.h"
#include "pages/field.h"

/**
 * What the user gives one action of a plugin, its declaration among the `actions` of `description`. `fields` are what is
 * asked for now, `given` what was given before the action asked for more, secrets among it. `say`, `url` and `asked` are
 * its last question, NULL for none, the texts and `choices` borrowed from `question`; `marks` says of each choice whether
 * it is picked. Freed with runtime_pages_form_end, every secret overwritten.
 */
typedef struct runtime_pages_form {
    const cJSON *description;
    const cJSON *action;
    runtime_pages_field *fields;
    size_t field_count;
    cJSON *given;
    cJSON *question;
    const char *say;
    const char *url;
    const char *asked;
    const cJSON *choices;
    unsigned char *marks;
} runtime_pages_form;

/** Starts the form of action, a member of description's `actions`, both outliving it; 0 when memory runs out. */
int runtime_pages_form_start(runtime_pages_form *form, const cJSON *description, const cJSON *action);

void runtime_pages_form_end(runtime_pages_form *form);

/** What the user calls the action. */
const char *runtime_pages_action_label(const cJSON *action);

runtime_pages_field *runtime_pages_form_field(const runtime_pages_form *form, const char *key);

/** Whether the field holds the pick of what the plugin has ready, whose choices are then runtime_pages_form_entries. */
int runtime_pages_form_picks(const runtime_pages_form *form, const runtime_pages_field *field);

/** What the plugin has ready to pick for the action, NULL for nothing. */
const cJSON *runtime_pages_form_entries(const runtime_pages_form *form);

/** The entry picked, NULL for none. */
const cJSON *runtime_pages_form_entry(const runtime_pages_form *form);

/** Whether the picked entry says itself what the field would, or has no use for it, so it is not asked for. */
int runtime_pages_form_is_settled(const runtime_pages_form *form, const runtime_pages_field *field);

/** Whether the choices are for a list, of which the user picks as many as they like. */
int runtime_pages_form_takes_several(const runtime_pages_form *form);

/**
 * All that is given so far as the action's input, *input a new object to be freed with runtime_pages_drop_secret_json.
 *
 * @return OK; REFUSED when a field is still missing or holds what it cannot, each such field then saying so; OUT_OF_MEMORY.
 */
spisor_status runtime_pages_form_input(runtime_pages_form *form, cJSON **input);

/** Picks the choice at index, one of `choices`, alone. */
void runtime_pages_form_pick(runtime_pages_form *form, int index);

/** What an answer asks for, its `ask`; NULL when it asks for nothing. */
const cJSON *runtime_pages_question_of(const cJSON *answered);

/**
 * Asks for what `question` names, keeping all that was given.
 *
 * @return OK; REFUSED, the form left as it was, for an input the action does not declare; OUT_OF_MEMORY.
 */
spisor_status runtime_pages_form_ask(runtime_pages_form *form, const cJSON *question);

/** Deletes a tree that may hold a secret, its texts overwritten first. */
void runtime_pages_drop_secret_json(cJSON *tree);

#endif
