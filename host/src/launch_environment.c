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
#include "session_awaited.h"
#include "session_look.h"
#include "session_ready.h"
#include "session_tiers.h"
#include "session_variables.h"
#include "session_vendor.h"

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

static void tell_warnings(const launch_session *session, const cJSON *warnings) {
    const cJSON *warning;
    cJSON_ArrayForEach(warning, warnings) {
        const char *parts[2] = {"spisor: ", warning->valuestring};
        host_tell(session, parts, 2);
    }
}

/**
 * Keeps the sizes the listing holds of the mapped models for later starts, and, once no provider is awaited, no other,
 * since a size kept of a model that is gone would count as that of one an awaited provider may offer; 0 when memory runs
 * out.
 */
static int keep_listed(const launch_session *session, const loader_start *loader, const cJSON *listing, int is_awaiting,
                       launch_models *models) {
    int is_changed = 0;
    if (!runtime_note_sizes(listing, member(variables_of(loader), "window"), models->mapped.ids, models->known, &is_changed,
                            &models->is_whole)) {
        return 0;
    }
    int forgot = listing != NULL && !is_awaiting && runtime_forget_other_sizes(models->known, models->mapped.ids);
    if (is_changed || forgot) {
        host_keep_sizes(session->context, session->loader_id, models->known);
    }
    return 1;
}

/**
 * Adds the session's limits and the tiers left out: the limits first where the user mapped models, since those alone set
 * them and what answers a tier is weighed against them, else the tiers, whose models set the limits then.
 */
static int add_limits_and_tiers(const loader_start *loader, const session_facts *facts, const char *asked_url,
                                session_models *answering, cJSON *environment, cJSON *warnings) {
    int is_mapped = answering->fallback != NULL;
    int is_listed = facts->sizes.listing != NULL;
    return (is_mapped || !is_listed ||
            (host_add_unmapped_tiers(environment, loader->standard, asked_url, &facts->sizes, answering) &&
             host_count_awaited_models(&facts->sizes, answering))) &&
           host_add_session_variables(environment, loader->standard, facts, warnings) &&
           (!is_mapped || !is_listed ||
            host_add_unmapped_tiers(environment, loader->standard, asked_url, &facts->sizes, answering)) &&
           host_warn_of_awaited(environment, loader->standard, facts, warnings);
}

/** The providers of the session as it stands (host_awaited_providers); 0 when memory runs out. */
static int read_providers(const launch_session *session, const loader_start *loader, session_providers *providers) {
    runtime_session_place place = host_session_place(session);
    int out_of_memory = 0;
    cJSON *wire = place.front_door == NULL ? NULL : runtime_session_wire(&place, &out_of_memory);
    int read = !out_of_memory && host_awaited_providers(session, loader, wire, providers);
    cJSON_Delete(wire);
    return read;
}

/** What the front door at asked_url lists, nothing when it is not asked; NULL when it did not answer or memory ran out. */
static cJSON *listing_of(const char *asked_url, const char *listing_path) {
    return asked_url == NULL ? cJSON_CreateObject()
                             : runtime_front_door_listing(asked_url, listing_path, LISTING_DEADLINE_MILLISECONDS);
}

/**
 * Adds what the front door is asked for: the tiers left out and the limits; 0 when memory runs out. It is not asked while
 * nothing is mapped and every provider is still awaited, since it then passes a question on, as it does without providers.
 */
static int add_asked(const launch_session *session, const loader_start *loader, cJSON *settings, launch_models *models,
                     cJSON *environment, cJSON *warnings) {
    const cJSON *variables = variables_of(loader);
    const char *listing_path = runtime_json_text(variables, "listing");
    const char *base_url = runtime_json_text(environment, runtime_json_text(proxy_of(loader), "baseUrlVariable"));
    int is_served = listing_path != NULL && base_url != NULL;
    session_providers providers = {NULL, 0};
    int read = read_providers(session, loader, &providers);
    session_models answering = {models->mapped.ids, runtime_fallback_model(&models->mapped, member(variables, "tiers")), 0,
                                providers.awaited, 0, 0, 0, models->mapped.own_login,
                                runtime_fallback_slot(&models->mapped, member(variables, "tiers"))};
    int is_alone = providers.awaited != NULL && !providers.has_ready && answering.fallback == NULL;
    const char *asked_url = is_alone ? NULL : base_url;
    cJSON *listing = is_served ? listing_of(asked_url, listing_path) : NULL;
    models->base_url = is_served ? spisor_memory_duplicate_text(base_url) : NULL;
    session_facts facts = {&answering, models->mapped.setting, {listing, models->known}, models->base_url, 1, settings,
                           host_is_handed_placeholder(environment, session->published, loader->standard)};
    int added = read && (!is_served || models->base_url != NULL) &&
                add_limits_and_tiers(loader, &facts, asked_url, &answering, environment, warnings) &&
                (!is_served || keep_listed(session, loader, listing, providers.awaited != NULL, models));
    models->is_open = answering.is_open;
    spisor_memory_release(providers.awaited);
    cJSON_Delete(listing);
    return added;
}

static int is_anything_mapped(const runtime_mapped_models *mapped) {
    return cJSON_GetArraySize(mapped->ids) > 0 || cJSON_GetArraySize(mapped->own_login) > 0;
}

/** Adds to environment what the standard declares for this session; 0 when memory runs out. */
static int add_session(const launch_session *session, const loader_start *loader, launch_models *models,
                       cJSON *environment, cJSON *warnings) {
    cJSON *refusal = NULL;
    cJSON *settings = host_settings_of(session->context, host_text(loader->registration, "home"), &refusal);
    session_models answering = {models->mapped.ids, NULL, 0, NULL, 0, 0, 0, models->mapped.own_login, NULL};
    session_facts without_provider = {&answering, NULL, {NULL, NULL}, NULL, 0, settings, 0};
    int has_provider = 0;
    int added = (settings != NULL || refusal != NULL) &&
                host_session_has_provider(session->context->cache, loader->plugins, loader->standard, &has_provider) &&
                (has_provider ? add_asked(session, loader, settings, models, environment, warnings)
                              : host_add_session_variables(environment, loader->standard, &without_provider, warnings)) &&
                host_warn_of_vendor(session, loader, settings, is_anything_mapped(&models->mapped), warnings) &&
                (!host_is_handed_placeholder(environment, session->published, loader->standard) ||
                 host_warn_of_missing_login(loader->standard, models->mapped.own_login, warnings));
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
    *models = (launch_models){{NULL, NULL, NULL, NULL}, host_known_sizes(session->context, session->loader_id), NULL, 1, 0};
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

/** Has the models that answer the tiers by now, whoever joined since included, be those of *models; 0 when memory runs out. */
static int ask_tiers_again(const loader_start *loader, const cJSON *listing, launch_models *models) {
    cJSON *ignored = cJSON_CreateObject();
    session_models answering = {cJSON_CreateArray(), NULL, 0, NULL, 0, 0, 0, models->mapped.own_login, NULL};
    runtime_model_sizes sizes = {listing, NULL};
    int asked = ignored != NULL && answering.ids != NULL &&
                host_add_unmapped_tiers(ignored, loader->standard, models->base_url, &sizes, &answering);
    cJSON_Delete(ignored);
    cJSON_Delete(models->mapped.ids);
    models->mapped.ids = answering.ids;
    return asked;
}

/** @implNote With no provider there the front door would pass the question on, so there is nobody to ask. */
void host_learn_sizes(const launch_session *session, const loader_start *loader, launch_models *models) {
    session_providers providers = {NULL, 0};
    if (models->base_url == NULL || (models->is_whole && !models->is_open)) {
        return;
    }
    cJSON *listing = read_providers(session, loader, &providers) && providers.has_ready
                         ? runtime_front_door_listing(models->base_url, runtime_json_text(variables_of(loader), "listing"),
                                                      LEARNING_DEADLINE_MILLISECONDS)
                         : NULL;
    if (listing != NULL && (!models->is_open || ask_tiers_again(loader, listing, models))) {
        (void)keep_listed(session, loader, listing, providers.awaited != NULL, models);
    }
    spisor_memory_release(providers.awaited);
    cJSON_Delete(listing);
}

void host_end_launch_models(launch_models *models) {
    spisor_memory_release(models->base_url);
    cJSON_Delete(models->known);
    runtime_mapped_models_end(&models->mapped);
}
