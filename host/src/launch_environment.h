#ifndef HOST_LAUNCH_ENVIRONMENT_H
#define HOST_LAUNCH_ENVIRONMENT_H

#include "cJSON.h"
#include "front_door_models.h"
#include "launch_session.h"
#include "layers_session.h"
#include "loader_start.h"

/**
 * The models that can answer the application of a launch: those of `mapped`, whose ids hold the ones that answer the
 * tiers when the user mapped none, the sizes `known` of them, the front
 * door's address for people, `base_url`, and `asked_url`, the one it answers at, which may hold the session's secret
 * (session_entry.h) and is never shown, both freed, NULL when it was not asked, the variables `handed` that name it to
 * the application (host_front_door_variables), whether it had listed every one of them, and whether tiers were
 * left to it as a provider was awaited, whose models are then known only once it joined (session_tiers.h).
 */
typedef struct launch_models {
    runtime_mapped_models mapped;
    cJSON *known;
    char *base_url;
    char *asked_url;
    cJSON *handed;
    int is_whole;
    int is_open;
} launch_models;

/**
 * The environment the application of the session's loader starts with once its front door is ready: the user's own
 * (runtime_users_environment), with its own login kept, the models of the front door's map handed, the tiers that map
 * leaves out (host_add_unmapped_tiers), the session's variables (host_add_session_variables) and the launch's note
 * (launch_note.h), each fault told to the user. Fills *models, ended with host_end_launch_models; NULL with *refusal
 * set as runtime_front_door_models refuses, or as host_front_door_variables does, or when the front door asks for a secret there is none of, or with it NULL when memory runs out.
 */
cJSON *host_launch_environment(launch_session *session, const loader_start *loader, launch_models *models,
                               cJSON **refusal);

/**
 * host_launch_environment for an open session, returning once the user was told every fault: said while the application
 * starts, or after a refusal is printed, it would stand on the application's screen or below what it explains.
 */
cJSON *host_session_environment(runtime_layers_session *session, const loader_start *loader, launch_models *models,
                                cJSON **refusal);

/**
 * Asks the front door once more, while the session still holds it, for the size of a model it had not listed when the
 * application started, and keeps it for the next start; nothing when it had listed them all.
 */
void host_learn_sizes(const launch_session *session, const loader_start *loader, launch_models *models);

void host_end_launch_models(launch_models *models);

#endif
