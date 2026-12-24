#ifndef RUNTIME_ACTION_SETTING_H
#define RUNTIME_ACTION_SETTING_H

#include "cJSON.h"

/** What the user can do about a change of what a plugin may reach that nobody agreed to. */
#define RUNTIME_ALLOW_FIX "run it on a terminal and answer its question, or give the address with --allow"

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
    /** What the user agreed to have changed of what the plugin may reach, as runtime_action_reach names it, or NULL. */
    const char *approved;
} runtime_action_change;

/**
 * What of the places the plugin may reach the change adds or takes out, in *reach, freed: the values in the records it
 * changes that an access entry of the manifest reads, with commas between them, NULL for a change of a setting that
 * no access entry names. 0 as runtime_make_action_change, and for an address to add that no request could go to, so
 * nobody is asked to allow one.
 */
int runtime_action_reach(const runtime_action_change *change, char **reach, cJSON **refusal);

/**
 * Makes the change; 1, also for an action that declares none, or 0 with *refusal set when the setting cannot be read or
 * written, the change is one of what the plugin may reach that the user did not approve, it already holds the record to add, by the first member `add` lists compared ignoring case, or holds none to
 * remove, or with it NULL when memory runs out.
 */
int runtime_make_action_change(const runtime_action_change *change, cJSON **refusal);

/**
 * Whether the change was made for its run alone: the input its `until` names is missing, so the record went to the setting
 * that names, replacing one a killed run left there, and is to be taken back however the run ends.
 */
int runtime_is_change_for_the_run(const runtime_action_change *change);

/**
 * Takes back what an `add` put in, for an action whose call failed or asks for more before it can finish; a `remove` is left as it is, since its call only
 * follows it. What refuses is left too: the record stands in the list for the user to see and remove.
 */
void runtime_undo_action_change(const runtime_action_change *change);

/** Whether what an action answered asks its user for one more input, {"ask": {...}}. */
int runtime_is_question(const cJSON *answered);

#endif
