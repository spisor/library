#include "install_plugins.h"
#include "allocation.h"

#include <string.h>

#include "active_set.h"
#include "active_versions.h"
#include "refusal_json.h"
#include "hosts_layers.h"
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

#define UNLISTED_FIX                                                                                           \
    "check the catalog sources with spisor-host install, or add a source listing the plugin to spisor-host's " \
    "settings, then install it again"
#define UNINSTALLED_FIX "install the ecosystem with spisor-host install, then install the plugin again"
#define NEWER_FIX "close every window, run spisor-host update, then install the plugin again"

/** One install of plugins for a host: the run every step shares and what the host's layers stand on. */
typedef struct plugins_install {
    runtime_install_run run;
    runtime_loader_layers layers;
    const char *host_id;
    const cJSON *plugins;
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

/** Stores each plugin at the pin the host's settings hold for it, else the latest; 0 only when memory runs out. */
static int store_each(plugins_install *install) {
    const cJSON *id;
    int stored = 1;
    install->run.values = install->layers.settings;
    cJSON_ArrayForEach(id, install->plugins) {
        stored = stored && runtime_install_pinned_one(&install->run, id->valuestring, "plugin");
    }
    return stored;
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
 * Enables every plugin installed now in one write to the host's application layer; 0 only when memory runs out.
 *
 * @implNote The application layer is the host's own: the portable layer is read by every host, so enabling a row's
 * plugin there would enable it for every loader.
 */
static int enable_installed(plugins_install *install) {
    runtime_install_settings settings = {runtime_json_text(install->layers.registration, "home"),
                                         install->run.portable, install->run.state};
    cJSON *enabling = not_yet_enabled(install);
    cJSON *refusal = NULL;
    int done = enabling != NULL;
    if (done && cJSON_GetArraySize(enabling) > 0) {
        if (!runtime_install_enable_plugins(&settings, enabling, "application", &refusal)) {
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
              (runtime_install_reference_versions(run->state, install->host_id, plugins, NULL, &refusal) ||
               (refusal != NULL && runtime_install_report_refusal(run->report, install->host_id, refusal)));
    cJSON_Delete(plugins);
    return settled && enable_installed(install);
}

static int install_all(plugins_install *install) {
    if (!store_each(install) || !store_language_hosts(install)) {
        return 0;
    }
    if (install->run.stored->child == NULL) {
        return 1;
    }
    runtime_switch outcome = runtime_extend_set(&install->run);
    return outcome == RUNTIME_SWITCHED ? settle(install) : outcome == RUNTIME_STAYED;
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
               runtime_start_draft(&install.run, refusal) && install_all(&install);
    cJSON *report = done ? install.run.report : NULL;
    if (!done) {
        cJSON_Delete(install.run.report);
    }
    runtime_end_draft(&install.run);
    cJSON_Delete(install.own_values);
    runtime_free_loader_layers(&install.layers);
    return report;
}
