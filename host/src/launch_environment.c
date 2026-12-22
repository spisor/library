#include "launch_environment.h"

#include <string.h>

#include "allocation.h"
#include "front_door_listing.h"
#include "front_door_models.h"
#include "front_door_window.h"
#include "host_output.h"
#include "json_members.h"
#include "known_sizes.h"
#include "launch_note.h"
#include "session_look.h"
#include "session_ready.h"
#include "session_tiers.h"
#include "session_variables.h"

#define LISTING_DEADLINE_MILLISECONDS 10000
#define LEARNING_DEADLINE_MILLISECONDS 3000

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static const cJSON *proxy_of(const loader_start *loader) {
    return member(member(loader->standard, "application"), "proxy");
}

static const cJSON *variables_of(const loader_start *loader) {
    return member(proxy_of(loader), "modelVariables");
}

/** Tells the user each warning, what a name from elsewhere holds made visible. */
static void tell_warnings(const launch_session *session, const cJSON *warnings) {
    const cJSON *warning;
    cJSON_ArrayForEach(warning, warnings) {
        char *shown = host_printable(warning->valuestring);
        const char *parts[3] = {"spisor: ", shown == NULL ? "" : shown, "\n"};
        host_tell(session, parts, 3);
        spisor_memory_release(shown);
    }
}

/** Keeps the sizes the listing holds of the mapped models for later starts; 0 when memory runs out. */
static int keep_listed(const launch_session *session, const loader_start *loader, const cJSON *listing,
                       launch_models *models) {
    int is_changed = 0;
    if (!runtime_note_sizes(listing, member(variables_of(loader), "window"), models->mapped.ids, models->known, &is_changed,
                            &models->is_whole)) {
        return 0;
    }
    if (is_changed) {
        host_keep_sizes(session->context, session->loader_id, models->known);
    }
    return 1;
}

/**
 * Adds the session's limits and the tiers left out: the limits first where the user mapped models, since those alone set
 * them and what answers a tier is weighed against them, else the tiers, whose models set the limits then.
 */
static int add_limits_and_tiers(const loader_start *loader, const session_facts *facts, session_models *answering,
                                cJSON *environment, cJSON *warnings) {
    int is_mapped = answering->fallback != NULL;
    int is_listed = facts->sizes.listing != NULL;
    return (is_mapped || !is_listed ||
            host_add_unmapped_tiers(environment, loader->standard, facts->base_url, &facts->sizes, answering)) &&
           host_add_session_variables(environment, loader->standard, facts, warnings) &&
           (!is_mapped || !is_listed ||
            host_add_unmapped_tiers(environment, loader->standard, facts->base_url, &facts->sizes, answering));
}

/** Adds what the front door is asked for: the tiers left out and the limits; 0 when memory runs out. */
static int add_asked(const launch_session *session, const loader_start *loader, cJSON *settings, launch_models *models,
                     cJSON *environment, cJSON *warnings) {
    const char *listing_path = runtime_json_text(variables_of(loader), "listing");
    const char *base_url = runtime_json_text(environment, runtime_json_text(proxy_of(loader), "baseUrlVariable"));
    int is_asked = listing_path != NULL && base_url != NULL;
    cJSON *listing = is_asked ? runtime_front_door_listing(base_url, listing_path, LISTING_DEADLINE_MILLISECONDS) : NULL;
    models->base_url = is_asked ? spisor_memory_duplicate_text(base_url) : NULL;
    session_models answering = {models->mapped.ids,
                                runtime_fallback_model(&models->mapped, member(variables_of(loader), "tiers")), 0};
    session_facts facts = {&answering, models->mapped.setting, {listing, models->known}, models->base_url, 1, settings};
    int added = (!is_asked || models->base_url != NULL) &&
                add_limits_and_tiers(loader, &facts, &answering, environment, warnings) &&
                (!is_asked || keep_listed(session, loader, listing, models));
    cJSON_Delete(listing);
    return added;
}

/** Adds to environment what the standard declares for this session; 0 when memory runs out. */
static int add_session(const launch_session *session, const loader_start *loader, launch_models *models,
                       cJSON *environment, cJSON *warnings) {
    cJSON *refusal = NULL;
    cJSON *settings = host_settings_of(session->context, host_text(loader->registration, "home"), &refusal);
    session_models answering = {models->mapped.ids, NULL, 0};
    session_facts without_provider = {&answering, NULL, {NULL, NULL}, NULL, 0, settings};
    int has_provider = 0;
    int added = (settings != NULL || refusal != NULL) &&
                host_session_has_provider(session->context->cache, loader->plugins, loader->standard, &has_provider) &&
                (has_provider ? add_asked(session, loader, settings, models, environment, warnings)
                              : host_add_session_variables(environment, loader->standard, &without_provider, warnings));
    cJSON_Delete(refusal);
    cJSON_Delete(settings);
    return added;
}

/** The environment with the models of the front door's map handed over the user's own; NULL as the public function. */
static cJSON *with_mapped_models(const launch_session *session, const loader_start *loader, const cJSON *users,
                                 launch_models *models, cJSON *warnings, cJSON **refusal) {
    const host_context *context = session->context;
    runtime_front_door_places places = {context->cache, context->state, context->portable,
                                        host_text(loader->registration, "home")};
    cJSON *variables = cJSON_CreateObject();
    int handed = variables != NULL && runtime_front_door_models(&places, session->loader_id, loader->standard, variables,
                                                                &models->mapped, warnings, refusal);
    cJSON *environment =
        handed ? host_application_environment(users, session->published, variables, loader->standard) : NULL;
    cJSON_Delete(variables);
    return environment;
}

cJSON *host_launch_environment(launch_session *session, const loader_start *loader, launch_models *models,
                               cJSON **refusal) {
    cJSON *users = host_users_environment(session->context->environment);
    cJSON *warnings = cJSON_CreateArray();
    *models = (launch_models){{NULL, NULL, NULL}, host_known_sizes(session->context, session->loader_id), NULL, 1};
    int ready = users != NULL && warnings != NULL && models->known != NULL && runtime_mapped_models_init(&models->mapped);
    cJSON *environment = ready ? with_mapped_models(session, loader, users, models, warnings, refusal) : NULL;
    int added = environment != NULL && add_session(session, loader, models, environment, warnings);
    tell_warnings(session, warnings);
    if (!added || !host_add_launch_note(environment, users, session->loader_id, session->told_before)) {
        cJSON_Delete(environment);
        environment = NULL;
    }
    cJSON_Delete(warnings);
    cJSON_Delete(users);
    return environment;
}

void host_learn_sizes(const launch_session *session, const loader_start *loader, launch_models *models) {
    if (models->base_url == NULL || models->is_whole) {
        return;
    }
    cJSON *listing = runtime_front_door_listing(models->base_url, runtime_json_text(variables_of(loader), "listing"),
                                                LEARNING_DEADLINE_MILLISECONDS);
    if (listing != NULL) {
        (void)keep_listed(session, loader, listing, models);
    }
    cJSON_Delete(listing);
}

void host_end_launch_models(launch_models *models) {
    spisor_memory_release(models->base_url);
    cJSON_Delete(models->known);
    runtime_mapped_models_end(&models->mapped);
}
