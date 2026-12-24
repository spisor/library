#ifndef RUNTIME_SESSION_LIST_H
#define RUNTIME_SESSION_LIST_H

#include "cJSON.h"

/**
 * @file
 * What a session was to run, kept with the session in `<state>/wire/<host_id>.plugins` and not with a run of it, since
 * a front door that is replaced reads settings the user may have changed beside an open window. The first launch writes
 * it, every later one of the session and every run takes it over, and it ends with the last window.
 *
 * It is {planned: {id: {language, provides} | {unread}}, missing: {id: true}}: `planned` what each plugin provides,
 * capabilities and services alike, or why that cannot be told, and `missing` those that were enabled and not installed. A
 * list that plans nothing is none, since every session runs its front door.
 *
 * @implNote Written under the loader's launch lock, which a launch holds while the runs it starts plan themselves.
 */

/** The list of host_id's session; NULL when there is none or it is not of that shape, or with *out_of_memory set. */
cJSON *runtime_session_list(const char *state, const char *host_id, int *out_of_memory);

/**
 * Writes list, trying again until half a second passed when something stands in its way; 0 with *refusal set when it
 * cannot be written, or with it NULL when memory runs out.
 */
int runtime_write_session_list(const char *state, const char *host_id, const cJSON *list, cJSON **refusal);

/**
 * Removes the lists of host_id's sessions kept under `<host_id>.<pid>-<start>`, those of front doors inside an
 * application, whose process ended.
 */
void runtime_forget_ended_lists(const char *state, const char *host_id);

/**
 * The list of a session that begins now under places, {state, cache, portable}: what host_id's settings enable; NULL with
 * *refusal set when they cannot be read, or with it NULL when memory runs out.
 */
cJSON *runtime_new_session_list(const cJSON *places, const char *host_id, cJSON **refusal);

/**
 * Begins host_id's session anew, writing its list; *is_other is whether it is another than what was kept of the session
 * before. 0 as runtime_new_session_list, or as the writing answers.
 */
int runtime_begin_session_list(const cJSON *places, const char *host_id, int *is_other, cJSON **refusal);

/**
 * Adds the plugins of run, {id: version}, that list does not have, since a session keeps whatever it once ran; *is_longer
 * is whether there was one. 0 when memory runs out.
 */
int runtime_extend_session_list(cJSON *list, const char *cache, const cJSON *run, int *is_longer);

/**
 * {id: {language, provides}} of the plugins in run, {id: version}, in the order of their ids; {id: {unread}} of one whose
 * bundle is damaged or gone, saying how, when chosen, {id: true} or NULL, says that it is a plugin, since a run records
 * its hosts and libraries beside its plugins. NULL when memory runs out.
 */
cJSON *runtime_session_describe(const char *cache, const cJSON *run, const cJSON *chosen);

/**
 * What the plugin id provides in the last of its versions in `installed` (runtime_cache_installed_bundles), as
 * runtime_session_describe tells it; NULL for one that is not installed, or with *out_of_memory set.
 */
cJSON *runtime_describe_installed(const char *cache, const cJSON *installed, const char *id, int *out_of_memory);

/** {id: true} of the plugins settings enable; NULL when memory runs out. */
cJSON *runtime_chosen_plugins(const cJSON *settings);

/** Whether entry, one of `planned`, provides the capability or service. */
int runtime_session_provides(const cJSON *entry, const char *service);

#endif
