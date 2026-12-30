#include "launch_environment.h"

#include <string.h>

#include "allocation.h"
#include "refusal_json.h"
#include "front_door_listing.h"
#include "front_door_models.h"
#include "front_door_window.h"
#include "host_output.h"
#include "json_members.h"
#include "environment_names.h"
#include "known_sizes.h"
#include "launch_note.h"
#include "paths.h"
#include "told_note.h"
#include "session_awaited.h"
#include "session_entry.h"
#include "session_look.h"
#include "session_ready.h"
#include "session_tiers.h"
#include "session_variables.h"
#include "session_vendor.h"

#define LISTING_DEADLINE_MILLISECONDS 10000
#define NO_ENTRY_FIX "close every window and start again"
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
        runtime_tell(session, parts, 2);
    }
}

/**
 * Keeps the sizes the listing holds of the mapped models for later starts, and, once no provider is awaited, no other,
 * since a size kept of a model that is gone would count as that of one an awaited provider may offer; 0 when memory
 * runs out.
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
        host_keep_sizes(session->place, session->loader_id, models->known);
    }
    return 1;
}

/**
 * Adds the session's limits and the tiers left out: the limits first where the user mapped models, since those alone
 * set them and what answers a tier is weighed against them, else the tiers, whose models set the limits then.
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
    runtime_session_place place = runtime_place_of_session(session);
    int out_of_memory = 0;
    cJSON *wire = place.front_door == NULL ? NULL : runtime_session_wire(&place, &out_of_memory);
    int read = !out_of_memory && host_awaited_providers(session, loader, wire, providers);
    cJSON_Delete(wire);
    return read;
}

/**
 * What the front door at asked_url lists, nothing when it is not asked; NULL when it did not answer or memory ran out.
 */
static cJSON *listing_of(const char *asked_url, const char *listing_path) {
    return asked_url == NULL ? cJSON_CreateObject()
                             : runtime_front_door_listing(asked_url, listing_path, LISTING_DEADLINE_MILLISECONDS);
}

static int is_anything_mapped(const runtime_mapped_models *mapped) {
    return cJSON_GetArraySize(mapped->ids) > 0 || cJSON_GetArraySize(mapped->own_login) > 0;
}

/**
 * Whether the application's own login answers, whoever provides: where a map can name it, which its label tells, it
 * does until the user maps a model.
 */
static int does_own_login_answer(const loader_start *loader, const launch_models *models) {
    return runtime_json_text(member(proxy_of(loader), "ownLogin"), "label") != NULL && !is_anything_mapped(&models->mapped);
}

/**
 * Adds what the front door is asked for: the tiers left out and the limits; 0 when memory runs out. It is not asked
 * while nothing is mapped and every provider is still awaited, since it then passes a question on, as it does without
 * providers.
 *
 * @implNote Nor while the own login answers, whose service knows the application's own names for its models and no
 * other.
 */
static int add_asked(const launch_session *session, const loader_start *loader, cJSON *settings, launch_models *models,
                     cJSON *environment, cJSON *warnings) {
    const cJSON *variables = variables_of(loader);
    const char *listing_path = runtime_json_text(variables, "listing");
    int is_own = does_own_login_answer(loader, models);
    int is_served = !is_own && listing_path != NULL && models->base_url != NULL;
    session_providers providers = {NULL, 0};
    int read = is_own || read_providers(session, loader, &providers);
    session_models answering = {models->mapped.ids, runtime_fallback_model(&models->mapped, member(variables, "tiers")), 0,
                                providers.awaited, 0, 0, 0, models->mapped.own_login,
                                runtime_fallback_slot(&models->mapped, member(variables, "tiers"))};
    int is_alone = providers.awaited != NULL && !providers.has_ready && answering.fallback == NULL;
    const char *asked_url = is_alone ? NULL : models->asked_url;
    cJSON *listing = is_served ? listing_of(asked_url, listing_path) : NULL;
    session_facts facts = {&answering, models->mapped.setting, {listing, models->known}, is_served ? models->base_url : NULL, 1, settings,
                           host_is_handed_placeholder(environment, models->handed, loader->standard)};
    int added = read && add_limits_and_tiers(loader, &facts, asked_url, &answering, environment, warnings) &&
                (!is_served || keep_listed(session, loader, listing, providers.awaited != NULL, models));
    models->is_open = answering.is_open;
    spisor_memory_release(providers.awaited);
    cJSON_Delete(listing);
    return added;
}

/** Adds to environment what the standard declares for this session; 0 when memory runs out. */
static int add_session(const launch_session *session, const loader_start *loader, launch_models *models,
                       cJSON *environment, cJSON *warnings) {
    cJSON *refusal = NULL;
    cJSON *settings = host_settings_of(session->place, host_text(loader->registration, "home"), &refusal);
    session_models answering = {models->mapped.ids, NULL, 0, NULL, 0, 0, 0, models->mapped.own_login, NULL};
    session_facts without_provider = {&answering, NULL, {NULL, NULL}, NULL, 0, settings, 0};
    int has_provider = 0;
    int added = (settings != NULL || refusal != NULL) &&
                host_session_has_provider(session->place->cache, loader->plugins, loader->standard, &has_provider) &&
                (has_provider ? add_asked(session, loader, settings, models, environment, warnings)
                              : host_add_session_variables(environment, loader->standard, &without_provider, warnings)) &&
                (does_own_login_answer(loader, models) ||
                 host_warn_of_vendor(session, loader, settings, is_anything_mapped(&models->mapped), warnings)) &&
                (!host_is_handed_placeholder(environment, models->handed, loader->standard) ||
                 host_warn_of_missing_login(loader->standard, models->mapped.own_login, warnings));
    cJSON_Delete(refusal);
    cJSON_Delete(settings);
    return added;
}

/** The environment with the models of the front door's map handed over the user's own; NULL as the public function. */
static cJSON *with_mapped_models(const launch_session *session, const loader_start *loader, const cJSON *users,
                                 launch_models *models, cJSON *warnings, cJSON **refusal) {
    const host_context *context = session->place;
    runtime_front_door_places places = {context->cache, context->state, context->portable,
                                        host_text(loader->registration, "home")};
    cJSON *variables = cJSON_CreateObject();
    int handed = variables != NULL && runtime_front_door_models(&places, session->loader_id,
                                                                runtime_json_text(loader->registration, "frontDoor"),
                                                                loader->standard, variables, &models->mapped, warnings,
                                                                refusal);
    cJSON *environment =
        handed ? host_application_environment(users, models->handed, variables, loader->standard) : NULL;
    cJSON_Delete(variables);
    return environment;
}

static cJSON *no_entry_refusal(const launch_session *session) {
    const char *parts[2] = {session->loader_id, "'s front door asks for the session's secret, and there is none to be read"};
    return spisor_refusal_json(parts, 2, NO_ENTRY_FIX);
}

/**
 * The address the front door answers at, freed; NULL with *refusal set when the secret it asks for is not there, or out
 * of memory.
 */
static char *asked_address(const launch_session *session, const char *address, cJSON **refusal) {
    int out_of_memory = 0;
    if (!session->asks_entry) {
        return spisor_memory_duplicate_text(address);
    }
    char *secret = runtime_read_entry(session->place->state, session->loader_id, &out_of_memory);
    char *asked = secret == NULL ? NULL : runtime_address_with_entry(address, secret);
    if (secret == NULL && !out_of_memory) {
        *refusal = no_entry_refusal(session);
    }
    runtime_free_entry(secret);
    return asked;
}

/** Without its address the application would send every prompt to its own service, whatever the user chose. */
static cJSON *no_front_door_refusal(const launch_session *session) {
    const char *problem = session->is_front_missing ? " is not running, so nothing was started"
                                                    : " listens on no port, so nothing was started";
    const char *parts[3] = {"the front door of ", session->loader_id, problem};
    return spisor_refusal_json(parts, 3, session->is_front_missing ? NO_ENTRY_FIX : HOST_REINSTALL_FIX);
}

/** Whether the session has a front door, running or not, that says no address its application is to be handed. */
static int lacks_address(const launch_session *session, const loader_start *loader) {
    return runtime_json_text(proxy_of(loader), "baseUrlVariable") != NULL &&
           (session->is_front_missing || cJSON_GetArraySize(session->layers) > 0);
}

/**
 * Fills the two addresses of the front door in *models and what they hand the application from what it published; 0 as
 * asked_address or host_front_door_variables.
 */
static int read_addresses(const launch_session *session, const loader_start *loader, launch_models *models,
                          cJSON **refusal) {
    const char *address = runtime_json_text(session->published, "address");
    if (address == NULL && lacks_address(session, loader)) {
        *refusal = no_front_door_refusal(session);
        return 0;
    }
    models->handed = host_front_door_variables(session->published, loader->registration, loader->standard, refusal);
    if (models->handed == NULL || address == NULL) {
        return models->handed != NULL;
    }
    models->base_url = spisor_memory_duplicate_text(address);
    models->asked_url = models->base_url == NULL ? NULL : asked_address(session, address, refusal);
    return models->asked_url != NULL;
}

/** Has environment name the address the front door answers at; 0 when memory runs out. */
static int hand_address(const loader_start *loader, const launch_models *models, cJSON *environment) {
    const char *name = runtime_json_text(proxy_of(loader), "baseUrlVariable");
    if (models->asked_url == NULL || name == NULL) {
        return 1;
    }
    cJSON *address = cJSON_CreateString(models->asked_url);
    if (address == NULL || !cJSON_ReplaceItemInObjectCaseSensitive(environment, name, address)) {
        cJSON_Delete(address);
        return 0;
    }
    return 1;
}

static int add_name(cJSON *names, const char *name) {
    cJSON *added = name == NULL ? NULL : cJSON_CreateString(name);
    if (name == NULL || cJSON_AddItemToArray(names, added)) {
        return 1;
    }
    cJSON_Delete(added);
    return 0;
}

/**
 * [name] of the variables that can hold a secret: the front door's address, which may have the session's in it, or a login
 * where it is the user's own, the token it is handed with, and what the application takes a login of the user's from; NULL out of memory.
 */
static cJSON *secret_variables(const loader_start *loader) {
    const cJSON *proxy = proxy_of(loader);
    cJSON *names = cJSON_CreateArray();
    int added = names != NULL && add_name(names, runtime_json_text(member(proxy, "placeholder"), "variable")) &&
                add_name(names, runtime_json_text(proxy, "baseUrlVariable"));
    const cJSON *login;
    cJSON_ArrayForEach(login, member(member(proxy, "ownLogin"), "variables")) {
        added = added && add_name(names, cJSON_GetStringValue(login));
    }
    if (!added) {
        cJSON_Delete(names);
        return NULL;
    }
    return names;
}

static int is_same_text(const char *left, const char *right) {
    return left != NULL && right != NULL && strcmp(left, right) == 0;
}

/** Whether environment has name as the launch around this one left it, and not since this one hands the same. */
static int is_left_as_found(const launch_session *session, const cJSON *environment, const cJSON *handed,
                            const char *name) {
    const char *found = spisor_environment_variable(session->place->environment, name, RUNTIME_HOST_IS_WINDOWS);
    const char *now = spisor_environment_variable(environment, name, RUNTIME_HOST_IS_WINDOWS);
    const char *given = spisor_environment_variable(handed, name, RUNTIME_HOST_IS_WINDOWS);
    return found == NULL ? now == NULL : is_same_text(found, now) && !is_same_text(given, now);
}

static void tell_unread_note(const launch_session *session) {
    const char *parts[1] = {"spisor: the note in " RUNTIME_LAUNCH_NOTE " of the application around this one cannot be read, "
                            "so what that one was given stays"};
    runtime_tell_with_fix(session, parts, 1, "set again what you need otherwise here, or start from a terminal outside of it");
}

/** Tells of each variable that a launch around this one changed and only named, and that stays so; 0 out of memory. */
static int tell_unrestored(const launch_session *session, const cJSON *environment, const cJSON *handed) {
    cJSON *names = runtime_unrestored_names(session->place->environment);
    int is_read = names != NULL;
    const cJSON *name;
    cJSON_ArrayForEach(name, names) {
        if (strcmp(name->valuestring, RUNTIME_LAUNCH_NOTE) == 0) {
            tell_unread_note(session);
        } else if (is_left_as_found(session, environment, handed, name->valuestring)) {
            const char *parts[3] = {"spisor: ", name->valuestring,
                                    " stays as the application around this one was given it, as a secret is not kept"};
            runtime_tell_with_fix(session, parts, 3, "set it again if you need another value here");
        }
    }
    cJSON_Delete(names);
    return is_read;
}

cJSON *host_launch_environment(launch_session *session, const loader_start *loader, launch_models *models,
                               cJSON **refusal) {
    cJSON *users = runtime_users_environment(session->place->environment);
    cJSON *warnings = cJSON_CreateArray();
    cJSON *secrets = secret_variables(loader);
    *models = (launch_models){{NULL, NULL, NULL, NULL}, host_known_sizes(session->place, session->loader_id), NULL, NULL,
                              NULL, 1, 0};
    int ready = users != NULL && warnings != NULL && secrets != NULL && models->known != NULL &&
                runtime_mapped_models_init(&models->mapped);
    ready = ready && read_addresses(session, loader, models, refusal);
    cJSON *environment = ready ? with_mapped_models(session, loader, users, models, warnings, refusal) : NULL;
    int added = environment != NULL && add_session(session, loader, models, environment, warnings) &&
                hand_address(loader, models, environment);
    added = added && tell_unrestored(session, environment, models->handed);
    tell_warnings(session, warnings);
    if (!added || !runtime_add_launch_note(environment, users, secrets, session->loader_id) ||
        !host_add_told_lines(environment, session->told_before)) {
        cJSON_Delete(environment);
        environment = NULL;
    }
    cJSON_Delete(secrets);
    cJSON_Delete(warnings);
    cJSON_Delete(users);
    return environment;
}

cJSON *host_session_environment(runtime_layers_session *session, const loader_start *loader, launch_models *models,
                                cJSON **refusal) {
    cJSON *environment = host_launch_environment(&session->launch, loader, models, refusal);
    runtime_await_all_said(session);
    return environment;
}

/**
 * Has the models that answer the tiers by now, whoever joined since included, be those of *models; 0 when memory runs
 * out.
 */
static int ask_tiers_again(const loader_start *loader, const cJSON *listing, launch_models *models) {
    cJSON *ignored = cJSON_CreateObject();
    session_models answering = {cJSON_CreateArray(), NULL, 0, NULL, 0, 0, 0, models->mapped.own_login, NULL};
    runtime_model_sizes sizes = {listing, NULL};
    int asked = ignored != NULL && answering.ids != NULL &&
                host_add_unmapped_tiers(ignored, loader->standard, models->asked_url, &sizes, &answering);
    cJSON_Delete(ignored);
    cJSON_Delete(models->mapped.ids);
    models->mapped.ids = answering.ids;
    return asked;
}

/** @implNote With no provider there the front door would pass the question on, so there is nobody to ask. */
void host_learn_sizes(const launch_session *session, const loader_start *loader, launch_models *models) {
    session_providers providers = {NULL, 0};
    if (models->asked_url == NULL || (models->is_whole && !models->is_open)) {
        return;
    }
    cJSON *listing = read_providers(session, loader, &providers) && providers.has_ready
                         ? runtime_front_door_listing(models->asked_url, runtime_json_text(variables_of(loader), "listing"),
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
    runtime_free_entry(models->asked_url);
    cJSON_Delete(models->handed);
    cJSON_Delete(models->known);
    runtime_mapped_models_end(&models->mapped);
}
