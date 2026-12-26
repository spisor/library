#ifndef RUNTIME_ACTION_SETTING_H
#define RUNTIME_ACTION_SETTING_H

#include "cJSON.h"
#include "lock_wait.h"
#include "spisor/lock.h"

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
    /** Held from runtime_make_action_change to runtime_end_action_change by a run that asks its question, NULL until then. */
    spisor_lock *asking;
} runtime_action_change;

/**
 * What of the places the plugin may reach the change adds or takes out, in *reach, freed: the values in the records it
 * changes that an access entry of the manifest reads, with commas between them, NULL for a change of a setting that
 * no access entry names. 0 as runtime_make_action_change, and for an address to add that no request could go to, so
 * nobody is asked to allow one.
 */
int runtime_action_reach(const runtime_action_change *change, char **reach, cJSON **refusal);

/**
 * Makes the change, to be ended with runtime_end_action_change once the action ran; 1, also for an action that declares none, or 0 with *refusal set when the setting cannot be read or
 * written, or not before `wait` is over, the change is one of what the plugin may reach that the user did not approve, it already holds the record to add, by the first member `add` lists compared ignoring case, or holds none to
 * remove, or with it NULL when memory runs out.
 *
 * While the input its `until` names is missing, the record goes to the setting that names, for the run alone. One run of a
 * plugin asks at a time, and another is refused meanwhile, so no record changes under the run it is for. Whatever stands in
 * such a setting while no run asks was left by a killed one, and goes with the next change of any of the plugin's actions,
 * which is refused while it cannot be taken out: the plugin could reach what it names.
 */
int runtime_make_action_change(runtime_action_change *change, const runtime_lock_wait *wait, cJSON **refusal);

/**
 * Ends the change after its action ran. Takes back what an `add` put in for the run alone, or for an action that is not
 * done, whose call failed or asks for more; a `remove` is left as it is, since its call only follows it. 1, or 0 when it could
 * not be taken back and stands in the list still, *refusal then saying where, why and what to do, or NULL when memory ran out.
 *
 * @implNote Waits for its locks as long as lock_wait.h says, whatever stopped the run: what is left is a right to reach more.
 */
int runtime_end_action_change(runtime_action_change *change, int is_done, cJSON **refusal);

/** Whether what an action answered asks its user for one more input, {"ask": {...}}. */
int runtime_is_question(const cJSON *answered);

#endif
