#include "host_plugins.h"

#include <string.h>

#include "active_set.h"
#include "allocation.h"
#include "config.h"
#include "install_references.h"
#include "install_report.h"
#include "install_settings.h"
#include "install_support.h"
#include "own_settings.h"
#include "required_plugins.h"
#include "text_builder.h"

static int is_mentioned_enabled(const cJSON *values, const char *id) {
    const cJSON *plugin = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(values, "plugins"), id);
    return cJSON_HasObjectItem(plugin, "enabled");
}

/** Reports the plugin the user turned off as unavailable, with the fix a launch gives; 0 only when memory runs out. */
static int report_disabled_plugin(runtime_install_run *run, const runtime_plugged_host *host, const char *id) {
    char *key = runtime_plugin_enabled_key(id);
    char *file = key == NULL ? NULL : runtime_ecosystem_settings_file_holding(host->home, run->portable, key);
    spisor_memory_release(key);
    const char *message_parts[5] = {"the plugin ", id, " that ", host->id, " requires is disabled"};
    const char *fix_parts[4] = {"set plugins.", id, ".enabled to true in ", file};
    char *message = file == NULL ? NULL : spisor_joined_text(message_parts, 5);
    char *fix = message == NULL ? NULL : spisor_joined_text(fix_parts, 4);
    int reported = fix != NULL && runtime_install_report_unavailable(run->report, id, message, fix);
    spisor_memory_release(fix);
    spisor_memory_release(message);
    spisor_memory_release(file);
    return reported;
}

/** Those of versions that no layer of the host's settings turns on or off; NULL with *refusal, unless of memory. */
static cJSON *unmentioned_plugins(const runtime_install_run *run, const runtime_plugged_host *host,
                                  const cJSON *versions, cJSON **refusal) {
    runtime_install_settings settings = {host->home, run->portable, run->state};
    cJSON *values = runtime_install_settings_values(&settings, 1, 1, refusal);
    cJSON *ids = values == NULL ? NULL : cJSON_CreateArray();
    const cJSON *version;
    cJSON_ArrayForEach(version, versions) {
        if (ids != NULL && strcmp(version->string, host->id) != 0 && !is_mentioned_enabled(values, version->string) &&
            !runtime_install_add_text(ids, version->string)) {
            cJSON_Delete(ids);
            ids = NULL;
        }
    }
    cJSON_Delete(values);
    return ids;
}

/** The host's plugins that the set holds, with the host itself, as an object of id to version. */
static cJSON *versions_of(const runtime_install_run *run, const runtime_plugged_host *host) {
    cJSON *versions = cJSON_CreateObject();
    int built = versions != NULL && cJSON_AddStringToObject(versions, host->id, host->version) != NULL;
    const cJSON *id;
    cJSON_ArrayForEach(id, host->plugins) {
        const char *version = runtime_active_version(run->draft, id->valuestring);
        built = built && (version == NULL || cJSON_AddStringToObject(versions, id->valuestring, version) != NULL);
    }
    if (!built) {
        cJSON_Delete(versions);
        return NULL;
    }
    return versions;
}

int runtime_settle_host_plugins(runtime_install_run *run, const runtime_plugged_host *host,
                                const runtime_lock_condition *condition, cJSON **enabling, cJSON **refusal) {
    cJSON *versions = versions_of(run, host);
    *refusal = NULL;
    *enabling = versions != NULL &&
                        runtime_install_reference_versions(run->state, host->id, versions, condition, refusal)
                    ? unmentioned_plugins(run, host, versions, refusal)
                    : NULL;
    cJSON_Delete(versions);
    return *enabling != NULL;
}

int runtime_enable_host_plugins(runtime_install_run *run, const runtime_plugged_host *host, const cJSON *enabling,
                                const runtime_lock_condition *condition, cJSON **refusal) {
    runtime_own_settings settings = {run->state, host->id, host->home};
    int is_enabled = runtime_enable_in_own_settings(&settings, enabling, condition, refusal);
    const cJSON *id;
    cJSON_ArrayForEach(id, enabling) {
        is_enabled = is_enabled && runtime_install_add_text(
                                       cJSON_GetObjectItemCaseSensitive(run->report, "enabled"), id->valuestring);
    }
    return is_enabled;
}

int runtime_report_disabled_plugins(runtime_install_run *run, const runtime_plugged_host *host) {
    runtime_install_settings settings = {host->home, run->portable, run->state};
    cJSON *refusal = NULL;
    cJSON *values = runtime_install_settings_values(&settings, 1, 1, &refusal);
    int reported = values != NULL ||
                   (refusal != NULL && runtime_install_report_refusal(run->report, host->id, refusal));
    const cJSON *id;
    cJSON_ArrayForEach(id, host->plugins) {
        int is_off = values != NULL && is_mentioned_enabled(values, id->valuestring) &&
                     !runtime_plugin_enabled(values, id->valuestring);
        reported = reported && (!is_off || report_disabled_plugin(run, host, id->valuestring));
    }
    cJSON_Delete(values);
    return reported;
}
