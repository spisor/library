#include "required_plugins.h"
#include "allocation.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "active_versions.h"
#include "refusal_json.h"
#include "config.h"
#include "registry.h"
#include "runtime/cache.h"

#include "file_times.h"

static void trace_settings(const char *what, const cJSON *settings, const cJSON *doubt) {
    const char *state = getenv("SPISOR_STATE");
    char path[1200];
    char *text = cJSON_PrintUnformatted(settings);
    snprintf(path, sizeof path, "%s/trace.log", state == NULL ? "." : state);
    FILE *file = fopen(path, "ab");
    if (file != NULL) {
        fprintf(file, "%.0f %s %s%s\n", runtime_now_milliseconds(), what, text == NULL ? "(none)" : text, doubt == NULL ? "" : " DOUBT");
        fclose(file);
    }
    cJSON_free(text);
}

int runtime_plugin_enabled(const cJSON *values, const char *id) {
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(
        cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(values, "plugins"), id), "enabled"));
}

char *runtime_plugin_enabled_key(const char *id) {
    const char *parts[3] = {"plugins.", id, ".enabled"};
    return spisor_joined_text(parts, 3);
}

typedef enum { PLUGIN_ABSENT, PLUGIN_PRESENT, PLUGIN_UNKNOWN } plugin_presence;

static plugin_presence presence_at(const char *cache_place, const char *id, const char *version) {
    const runtime_cache_definition *cache = runtime_cache_definition_of();
    runtime_item_version plugin = {id, version};
    runtime_cache_locate_argument argument = SPISOR_INIT(runtime_cache_locate_argument);
    runtime_cache_locate_answer answer = SPISOR_INIT(runtime_cache_locate_answer);
    argument.cache = cache_place;
    argument.plugins = &plugin;
    argument.plugin_count = 1;
    spisor_status located = cache->locate(cache->context, &argument, &answer, NULL);
    plugin_presence presence = located == SPISOR_OUT_OF_MEMORY                       ? PLUGIN_UNKNOWN
                               : located == SPISOR_OK && answer.located_count > 0 ? PLUGIN_PRESENT
                                                                                  : PLUGIN_ABSENT;
    cache->release_locate_answer(cache->context, &answer);
    return presence;
}

static plugin_presence presence_of(const char *cache, const cJSON *bundles, const char *id) {
    const cJSON *versions = cJSON_GetObjectItemCaseSensitive(bundles, id);
    for (const cJSON *version = versions == NULL ? NULL : versions->child; version != NULL; version = version->next) {
        plugin_presence presence =
            cJSON_IsString(version) ? presence_at(cache, id, version->valuestring) : PLUGIN_ABSENT;
        if (presence != PLUGIN_ABSENT) {
            return presence;
        }
    }
    return PLUGIN_ABSENT;
}

static cJSON *refusal_with(const char *id, const char *loader_id, const char *state, const char *fix) {
    const char *parts[5] = {"the plugin ", id, " that ", loader_id, state};
    return spisor_refusal_json(parts, 5, fix);
}

static cJSON *not_installed(const char *id, const char *loader_id) {
    return refusal_with(id, loader_id, " requires is not installed", RUNTIME_REINSTALL_FIX);
}

static cJSON *disabled(const char *portable, const char *id, const char *loader_id, const char *loader_home) {
    char *key = runtime_plugin_enabled_key(id);
    char *settings_file =
        key == NULL ? NULL : runtime_ecosystem_settings_file_holding(loader_home, portable, key);
    size_t size = settings_file == NULL ? 0 : strlen(key) + strlen(settings_file) + 32;
    char *fix = size == 0 ? NULL : spisor_memory_allocate(size);
    if (fix != NULL) {
        snprintf(fix, size, "set %s to true in %s", key, settings_file);
    }
    cJSON *refusal = fix == NULL ? NULL : refusal_with(id, loader_id, " requires is disabled", fix);
    spisor_memory_release(fix);
    spisor_memory_release(settings_file);
    spisor_memory_release(key);
    return refusal;
}

/** @implNote Settings that cannot be read enable nothing, so what they say of id is only told when they can. */
static cJSON *not_enabled(const char *portable, const char *id, const char *loader_id, const char *loader_home) {
    cJSON *unread = NULL;
    cJSON *settings = runtime_sure_ecosystem_settings(loader_home, portable, &unread);
    cJSON *refusal = settings == NULL ? unread : disabled(portable, id, loader_id, loader_home);
    cJSON_Delete(settings);
    return refusal;
}

int runtime_check_required_plugins(const char *cache, const char *portable, const char *loader_id,
                                   const char *loader_home, const cJSON *standard, cJSON **refusal) {
    const cJSON *required = cJSON_GetObjectItemCaseSensitive(standard, "plugins");
    cJSON *settings = runtime_ecosystem_settings_values(loader_home, portable, refusal);
    trace_settings("check", settings, NULL);
    cJSON *bundles = settings == NULL ? NULL : runtime_active_versions(cache, settings, NULL);
    int fine = bundles != NULL && settings != NULL;
    for (const cJSON *id = fine && required != NULL ? required->child : NULL; fine && id != NULL; id = id->next) {
        plugin_presence presence = presence_of(cache, bundles, id->valuestring);
        if (presence != PLUGIN_PRESENT) {
            *refusal = presence == PLUGIN_ABSENT ? not_installed(id->valuestring, loader_id) : NULL;
            fine = 0;
        } else if (!runtime_plugin_enabled(settings, id->valuestring)) {
            *refusal = not_enabled(portable, id->valuestring, loader_id, loader_home);
            fine = 0;
        }
    }
    cJSON_Delete(settings);
    cJSON_Delete(bundles);
    return fine;
}
