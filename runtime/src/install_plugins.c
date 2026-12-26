#include "install_plugins.h"
#include "allocation.h"

#include <string.h>

#include "active_set.h"
#include "active_versions.h"
#include "refusal_json.h"
#include "hosts_layers.h"
#include "hosts_lock.h"
#include "install_entries.h"
#include "install_draft.h"
#include "install_hosts.h"
#include "install_items.h"
#include "install_references.h"
#include "install_report.h"
#include "install_runtime.h"
#include "install_settings.h"
#include "required_plugins.h"
#include "install_support.h"
#include "json_service.h"
#include "platform_key.h"
#include "plugin_choices.h"
#include "json_members.h"
#include "stopping.h"

#define UNLISTED_FIX                                                                                           \
    "check the catalog sources with spisor-host install, or add a source listing the plugin to spisor-host's " \
    "settings, then install it again"
#define UNINSTALLED_FIX "install the ecosystem with spisor-host install, then install the plugin again"
#define NEWER_FIX "close every window, run spisor-host update, then install the plugin again"

#define ASK_AGAIN_FIX "choose it again to see what it wants to access now"

/** One install of plugins for a host: the run every step shares and what the host's layers stand on. */
typedef struct plugins_install {
    runtime_install_run run;
    runtime_loader_layers layers;
    const char *host_id;
    const cJSON *plugins;
    const cJSON *agreed;
    cJSON *own_values;
} plugins_install;

static int is_text(const char *text, const char *expected) {
    return text != NULL && strcmp(text, expected) == 0;
}

static const cJSON *catalog_item(const cJSON *catalog, const char *id) {
    return cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(catalog, "items"), id);
}

static cJSON *unlisted_refusal(const char *id) {
    const char *parts[3] = {"the catalog sources, as they stand, list no plugin ", id, ", so it cannot be installed"};
    return spisor_refusal_json(parts, 3, UNLISTED_FIX);
}

/**
 * Whether the catalog lists every plugin asked for as a plugin, in a language it lists a host for; 0 with *refusal
 * naming the first it does not, or with none when memory runs out.
 */
static int are_installable(const cJSON *catalog, const cJSON *plugins, cJSON **refusal) {
    for (const cJSON *id = plugins->child; id != NULL; id = id->next) {
        const char *language = runtime_plugin_language(catalog, id->valuestring);
        int out_of_memory = 0;
        if (!is_text(runtime_json_text(catalog_item(catalog, id->valuestring), "kind"), "plugin")) {
            *refusal = unlisted_refusal(id->valuestring);
            return 0;
        }
        if (language != NULL && runtime_language_host_item(catalog, language, &out_of_memory) == NULL) {
            *refusal = out_of_memory ? NULL : runtime_unhosted_language_refusal(language);
            return 0;
        }
    }
    return 1;
}

/** Whether plugin id is one asked for that this call stored. */
static int is_installed(const plugins_install *install, const char *id) {
    return cJSON_HasObjectItem(install->run.stored, id);
}

/** Plugin id held to version, as runtime_pinned_candidates holds one to its pin; NULL when memory runs out. */
static cJSON *agreed_target(const char *id, const char *version) {
    cJSON *target = cJSON_CreateObject();
    if (target == NULL || cJSON_AddStringToObject(target, "id", id) == NULL ||
        cJSON_AddStringToObject(target, "pin", version) == NULL) {
        cJSON_Delete(target);
        return NULL;
    }
    return target;
}

/** Stores plugin id at version and no other, kept from a sweep meanwhile; 0 only when memory runs out. */
static int store_agreed(plugins_install *install, const char *id, const char *version) {
    runtime_install_run *run = &install->run;
    cJSON *target = agreed_target(id, version);
    int out_of_memory = target == NULL;
    cJSON_DeleteItemFromObjectCaseSensitive(run->held, id);
    out_of_memory = out_of_memory || cJSON_AddStringToObject(run->held, id, version) == NULL;
    if (!out_of_memory) {
        runtime_install_drafted(run, target, "plugin", &out_of_memory);
    }
    cJSON_Delete(target);
    return !out_of_memory;
}

/**
 * Stores each plugin at the version agreed to, else at the pin the host's settings hold for it, else at the latest; 0 only
 * when memory runs out.
 */
static int store_each(plugins_install *install) {
    const cJSON *id;
    int stored = 1;
    install->run.values = install->layers.settings;
    cJSON_ArrayForEach(id, install->plugins) {
        const char *agreed = runtime_json_text(cJSON_GetObjectItemCaseSensitive(install->agreed, id->valuestring), "version");
        stored = stored && (agreed != NULL ? store_agreed(install, id->valuestring, agreed)
                                           : runtime_install_pinned_one(&install->run, id->valuestring, "plugin"));
    }
    return stored;
}

/** Whether what the draft holds of the agreed plugin is what the user was asked about. */
static int is_content_agreed(const plugins_install *install, const cJSON *agreed) {
    const cJSON *item = catalog_item(install->run.draft, agreed->string);
    return is_text(runtime_json_text(item, "version"), runtime_json_text(agreed, "version")) &&
           is_text(runtime_json_text(item, "content"), runtime_json_text(agreed, "content"));
}

/** Whether neither the pin in layers nor a version in the cache would run instead of the agreed one; 0 as is_as_agreed. */
static int is_version_agreed(const cJSON *places, const runtime_loader_layers *layers, const cJSON *agreed,
                             cJSON **refusal) {
    const cJSON *choices = cJSON_GetObjectItemCaseSensitive(layers->settings, "plugins");
    const char *pin = runtime_json_text(cJSON_GetObjectItemCaseSensitive(choices, agreed->string), "pin");
    const char *version = runtime_json_text(agreed, "version");
    char *running = NULL;
    if (!runtime_version_once_enabled(places, layers, agreed->string, &running, refusal)) {
        return 0;
    }
    int is_agreed = (running == NULL || is_text(running, version)) && (pin == NULL || is_text(pin, version));
    spisor_memory_release(running);
    if (!is_agreed) {
        const char *parts[4] = {"another version of ", agreed->string, " would run by now than the one you were asked about, ",
                                version};
        *refusal = spisor_refusal_json(parts, 4, ASK_AGAIN_FIX);
    }
    return is_agreed;
}

/**
 * Whether each agreed plugin that was stored is what the user was asked about and what would run; 0 with *refusal set, or
 * with it NULL when memory runs out. One that was not stored is told by the report.
 */
static int is_as_agreed(const plugins_install *install, const runtime_loader_layers *layers, cJSON **refusal) {
    const cJSON *agreed;
    cJSON_ArrayForEach(agreed, install->agreed) {
        if (!is_installed(install, agreed->string)) {
            continue;
        }
        if (!is_content_agreed(install, agreed)) {
            const char *parts[2] = {"the files of the version you were asked about changed: ", agreed->string};
            *refusal = spisor_refusal_json(parts, 2, ASK_AGAIN_FIX);
            return 0;
        }
        if (!is_version_agreed(install->run.places, layers, agreed, refusal)) {
            return 0;
        }
    }
    return 1;
}

/** is_as_agreed by what the settings and the cache say at this moment. */
static int is_as_agreed_now(const plugins_install *install, cJSON **refusal) {
    runtime_loader_layers layers;
    if (install->agreed == NULL) {
        return 1;
    }
    if (!runtime_read_loader_layers(install->run.places, install->host_id, &layers, refusal)) {
        return 0;
    }
    int is_agreed = is_as_agreed(install, &layers, refusal);
    runtime_free_loader_layers(&layers);
    return is_agreed;
}

/** Whether nobody stopped the install yet; 0 with *refusal set, or with it NULL when memory runs out. */
static int goes_on(const plugins_install *install, cJSON **refusal) {
    if (!runtime_is_stopped(install->run.stop)) {
        return 1;
    }
    *refusal = runtime_refusal("the install was stopped before it changed anything", "start it again");
    return 0;
}

/** Reports refusal, which it deletes, under each of ids; 0 when memory ran out. */
static int report_each_refused(plugins_install *install, const cJSON *ids, cJSON *refusal) {
    int reported = runtime_is_refusal(refusal);
    for (const cJSON *id = ids->child; reported && id != NULL; id = id->next) {
        reported = runtime_install_report_unavailable(install->run.report, id->valuestring,
                                                      runtime_json_text(refusal, "message"),
                                                      runtime_json_text(refusal, "fix"));
    }
    cJSON_Delete(refusal);
    return reported;
}

/** The plugins installed now that the host's settings do not enable yet, as an array of ids; NULL on OOM. */
static cJSON *not_yet_enabled(const plugins_install *install) {
    cJSON *ids = cJSON_CreateArray();
    const cJSON *id;
    cJSON_ArrayForEach(id, install->plugins) {
        if (ids != NULL && is_installed(install, id->valuestring) && !runtime_install_holds(ids, id->valuestring) &&
            !runtime_plugin_enabled(install->layers.settings, id->valuestring) &&
            !runtime_install_add_text(ids, id->valuestring)) {
            cJSON_Delete(ids);
            ids = NULL;
        }
    }
    return ids;
}

/**
 * Enables every plugin installed now in one write to the host's application layer, whose lock is held; 0 only when memory
 * runs out.
 *
 * @implNote The application layer is the host's own: the portable layer is read by every host, so enabling a row's
 * plugin there would enable it for every loader.
 */
static int enable_installed(plugins_install *install) {
    runtime_install_settings settings = {runtime_json_text(install->layers.registration, "home"),
                                         install->run.portable, install->run.state};
    const runtime_config_terms terms = {NULL, NULL, 1};
    cJSON *enabling = not_yet_enabled(install);
    cJSON *refusal = NULL;
    int done = enabling != NULL;
    if (done && cJSON_GetArraySize(enabling) > 0) {
        if (!runtime_install_enable_plugins(&settings, enabling, "application", &terms, &refusal)) {
            done = report_each_refused(install, enabling, refusal);
        } else {
            cJSON *enabled = cJSON_GetObjectItemCaseSensitive(install->run.report, "enabled");
            for (const cJSON *id = enabling->child; done && id != NULL; id = id->next) {
                done = runtime_install_add_text(enabled, id->valuestring);
            }
        }
    }
    cJSON_Delete(enabling);
    return done;
}

/** Whether the set, with what this call stored, holds the host item of language; -1 when memory runs out. */
static int is_hosted(const plugins_install *install, const char *language) {
    char *host_id = runtime_language_host_id(language);
    int hosted = host_id == NULL ? -1 : runtime_active_version(install->run.draft, host_id) != NULL;
    spisor_memory_release(host_id);
    return hosted;
}

/**
 * Stores the host of the language plugin id is written in, unless the set holds it, beside forebay-library and with the
 * Node it pins when it runs on JavaScript; 0 only when memory runs out.
 */
static int store_host_of(plugins_install *install, const char *id) {
    runtime_install_run *run = &install->run;
    const char *language = runtime_plugin_language(run->catalog, id);
    int hosted = language == NULL || !is_installed(install, id) ? 1 : is_hosted(install, language);
    if (hosted != 0) {
        return hosted == 1;
    }
    if (runtime_active_version(run->draft, RUNTIME_FOREBAY_LIBRARY_ID) == NULL &&
        !runtime_install_pinned_one(run, RUNTIME_FOREBAY_LIBRARY_ID, "library")) {
        return 0;
    }
    int out_of_memory = 0;
    const cJSON *host = runtime_language_host_item(run->catalog, language, &out_of_memory);
    return !out_of_memory && runtime_install_language_host(run, language) &&
           (!is_text(runtime_json_text(host, "runtime"), RUNTIME_LAYER_JAVASCRIPT) ||
            cJSON_HasObjectItem(run->report, "javascript") || runtime_install_acquire_javascript(run));
}

static int store_language_hosts(plugins_install *install) {
    const cJSON *id;
    int stored = 1;
    install->run.values = install->own_values;
    cJSON_ArrayForEach(id, install->plugins) {
        stored = stored && store_host_of(install, id->valuestring);
    }
    return stored;
}

/** The version of each plugin asked for that was stored; NULL when memory runs out. */
static cJSON *stored_plugins(const plugins_install *install) {
    cJSON *versions = cJSON_CreateObject();
    const cJSON *id;
    cJSON_ArrayForEach(id, install->plugins) {
        const cJSON *stored = cJSON_GetObjectItemCaseSensitive(install->run.stored, id->valuestring);
        if (versions != NULL && !cJSON_HasObjectItem(versions, id->valuestring) &&
            !runtime_install_copy_into(versions, id->valuestring, stored)) {
            cJSON_Delete(versions);
            versions = NULL;
        }
    }
    return versions;
}

/** References what was stored for the host, has the hosts run with the Node found, and enables the plugins. */
static int settle(plugins_install *install) {
    runtime_install_run *run = &install->run;
    const cJSON *found = cJSON_GetObjectItemCaseSensitive(run->report, "javascript");
    cJSON *refusal = NULL;
    int settled = found == NULL || runtime_use_javascript(run->cache, found, &refusal) ||
                  (refusal != NULL && runtime_install_report_refusal(run->report, "node", refusal));
    refusal = NULL;
    cJSON *plugins = settled ? stored_plugins(install) : NULL;
    settled = plugins != NULL &&
              (runtime_install_reference_versions_in_lock(run->state, install->host_id, plugins, &refusal) ||
               (refusal != NULL && runtime_install_report_refusal(run->report, install->host_id, refusal)));
    cJSON_Delete(plugins);
    return settled && enable_installed(install);
}

/** What nobody else may change from the last look at what was agreed to until the plugins are on. */
typedef struct switch_locks {
    spisor_lock *registry;
    spisor_lock *settings;
} switch_locks;

/** Takes both locks, waiting no longer than for one; 0 with *refusal set, or with it NULL when memory runs out. */
static int take_locks(const plugins_install *install, switch_locks *locks, cJSON **refusal) {
    const runtime_lock_wait wait = runtime_wait_for_locks(install->run.stop);
    return runtime_hosts_lock_within(install->run.state, &wait, &locks->registry, refusal) &&
           runtime_lock_settings(runtime_json_text(install->layers.registration, "home"), install->run.portable,
                                 RUNTIME_SETTINGS_LAYER_APPLICATION, &wait, &locks->settings, refusal);
}

/**
 * Puts what was stored in use; 0 as install_all.
 *
 * @implNote All waiting is done before the first change, so neither a stop nor a lock that is not let go leaves a plugin half
 * switched on, and what follows the locks is short. What was agreed to is looked at under them, since anything may have
 * happened during the last download and the wait.
 */
static int put_in_use(plugins_install *install, cJSON **refusal) {
    switch_locks locks = {NULL, NULL};
    int done = take_locks(install, &locks, refusal) && is_as_agreed_now(install, refusal) && goes_on(install, refusal);
    if (done) {
        runtime_switch outcome = runtime_extend_set(&install->run);
        done = outcome == RUNTIME_SWITCHED ? settle(install) : outcome == RUNTIME_STAYED;
    }
    spisor_unlock(locks.settings);
    spisor_unlock(locks.registry);
    return done;
}

/** Stores everything, then puts it in use; 0 with *refusal set, or with it NULL when memory runs out. */
static int install_all(plugins_install *install, cJSON **refusal) {
    if (!store_each(install) || !goes_on(install, refusal) || !store_language_hosts(install) ||
        !goes_on(install, refusal)) {
        return 0;
    }
    return install->run.stored->child == NULL ? is_as_agreed_now(install, refusal) : put_in_use(install, refusal);
}

/**
 * Whether the set in use can take a plugin from the catalog: 0 with *refusal set when there is none that names its
 * items, or the catalog lists a newer one, whose plugins are written for its own hosts; with it NULL when memory runs
 * out.
 */
static int is_extensible(const plugins_install *install, cJSON **refusal) {
    int out_of_memory = 0;
    cJSON *set = runtime_read_active_set(install->run.cache, &out_of_memory);
    int has_items = cJSON_GetObjectItemCaseSensitive(set, "items") != NULL;
    int alone = has_items && runtime_updates_plugins_alone(set, install->run.catalog);
    cJSON_Delete(set);
    if (!alone && !out_of_memory) {
        *refusal = has_items ? runtime_refusal("the catalog lists newer hosts than the installed ones, and its plugins "
                                               "are written for those", NEWER_FIX)
                             : runtime_refusal("nothing is installed yet that could run a plugin", UNINSTALLED_FIX);
    }
    return alone;
}

/** Reads what the install stands on, writing nothing; 0 with *refusal set, or with none when memory runs out. */
static int read_layers(plugins_install *install, cJSON **refusal) {
    char *own_home = runtime_install_own_home(install->run.state, RUNTIME_ECOSYSTEM_HOST_ID);
    runtime_install_settings own = {own_home, install->run.portable, install->run.state};
    int read = own_home != NULL && runtime_read_loader_layers(install->run.places, install->host_id, &install->layers,
                                                              refusal);
    install->run.catalog = install->layers.catalog;
    install->own_values = read && are_installable(install->run.catalog, install->plugins, refusal) &&
                                  is_extensible(install, refusal)
                              ? runtime_install_settings_values(&own, 1, 1, refusal)
                              : NULL;
    spisor_memory_release(own_home);
    return install->own_values != NULL;
}

static int is_usable(const runtime_install_plugins_request *request, plugins_install *install) {
    int plugins = cJSON_IsArray(request->plugins) && cJSON_GetArraySize(request->plugins) > 0;
    for (const cJSON *id = plugins ? request->plugins->child : NULL; id != NULL; id = id->next) {
        plugins = plugins && cJSON_IsString(id) && id->valuestring[0] != 0;
    }
    install->run.places = request->places;
    install->run.portable = runtime_install_place(request->places, "portable");
    install->run.state = runtime_install_place(request->places, "state");
    install->run.cache = runtime_install_place(request->places, "cache");
    install->run.environment = request->environment;
    install->run.platform = runtime_platform_key();
    install->host_id = request->host_id;
    install->plugins = request->plugins;
    install->agreed = request->agreed;
    install->run.stop = request->stop;
    return plugins && install->run.portable != NULL && install->run.state != NULL && install->run.cache != NULL &&
           cJSON_IsObject(request->environment) && request->host_id != NULL && install->run.platform != NULL;
}

cJSON *runtime_install_plugins(const runtime_install_plugins_request *request, cJSON **refusal) {
    plugins_install install;
    *refusal = NULL;
    memset(&install, 0, sizeof install);
    if (!is_usable(request, &install)) {
        *refusal = runtime_refusal("the call carries no usable places, environment, host or plugins",
                                   "send {\"places\": {\"portable\", \"state\", \"cache\"}, \"environment\": {<name>: "
                                   "<value>}, \"host\": \"<host id>\", \"plugins\": [<plugin id>]}");
        return NULL;
    }
    install.run.report = runtime_install_new_report();
    int done = install.run.report != NULL && read_layers(&install, refusal) &&
               runtime_start_draft(&install.run, refusal) && install_all(&install, refusal);
    cJSON *report = done ? install.run.report : NULL;
    if (!done) {
        cJSON_Delete(install.run.report);
    }
    runtime_end_draft(&install.run);
    cJSON_Delete(install.own_values);
    runtime_free_loader_layers(&install.layers);
    return report;
}
