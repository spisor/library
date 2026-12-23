#ifndef RUNTIME_ACTION_SETTING_H
#define RUNTIME_ACTION_SETTING_H

#include "cJSON.h"

/**
 * The change an action declares in one of its plugin's settings, a list of records: `add` puts a record made of the
 * action's inputs at its end, `remove` takes the records out whose members are the inputs given. It is the user's own
 * change, made on the user's word before the action's call, since a plugin may not write a setting that says what it
 * may reach.
 */
typedef struct runtime_action_change {
    const cJSON *environment;
    const char *host_id;
    const cJSON *description;
    const char *action;
    /** The inputs given, their lists split and without their secrets. */
    const cJSON *input;
} runtime_action_change;

/**
 * Makes the change; 1, also for an action that declares none, or 0 with *refusal set when the setting cannot be read or
 * written, already holds the record to add, by the first member `add` lists compared ignoring case, or holds none to
 * remove, or with it NULL when memory runs out.
 */
int runtime_make_action_change(const runtime_action_change *change, cJSON **refusal);

/**
 * Takes back what an `add` put in, for an action whose call failed; a `remove` is left as it is, since its call only
 * follows it. What refuses is left too: the record stands in the list for the user to see and remove.
 */
void runtime_undo_action_change(const runtime_action_change *change);

#endif
