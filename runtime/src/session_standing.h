#ifndef RUNTIME_SESSION_STANDING_H
#define RUNTIME_SESSION_STANDING_H

#include "cJSON.h"

/** @file How each plugin a session was to run stands, told from inside a run of the session. */

/**
 * What the run that tells knows of its session: the places its records are in, the loader's id, the `language` of the
 * run's own layer and of the `front_door`; `planned`, everything the session was to run (session_list.h), `absent` in an
 * entry saying why it takes no part whatever runs; `own`, {id: true} of the plugins this run was planned with;
 * `connected`, what the run published of itself (session_layers.h), NULL for a run that crosses nowhere; `is_active`,
 * whether its plugins were activated, and `failed`, {id: why} of those that were not, NULL for none; `chosen`, {id: true}
 * of what the settings enable now, NULL when that cannot be told.
 */
typedef struct runtime_session_view {
    const char *state;
    const char *cache;
    const char *loader_id;
    const char *language;
    const char *front_door;
    const cJSON *planned;
    const cJSON *own;
    const cJSON *connected;
    int is_active;
    const cJSON *failed;
    const cJSON *chosen;
} runtime_session_view;

/**
 * [{id, state, reason}] as runtime_session_ask answers it: the plugins of `planned` that provide service, and then those
 * of `enabled`, {id: version} of what a start would run now or NULL when that cannot be told, that `planned` does not
 * name. NULL with *refusal set when what a planned plugin provides could not be read, or one of another layer provides
 * the service and the session has no record, or with it NULL when memory runs out.
 */
cJSON *runtime_session_standing(const runtime_session_view *view, const cJSON *enabled, const char *service,
                                cJSON **refusal);

#endif
