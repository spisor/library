#include "required_plugins.h"
#include "allocation.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cache_installed.h"
#include "cache_refusal.h"
#include "config.h"
#include "registry.h"
#include "runtime/cache.h"

int runtime_plugin_enabled(const cJSON *values, const char *id) {
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(
        cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(values, "plugins"), id), "enabled"));
}

char *runtime_plugin_enabled_key(const char *id) {
    const char *parts[3] = {"plugins.", id, ".enabled"};
    return runtime_cache_text(parts, 3);
}

static int is_located(const char *cache_place, const char *id, const char *version) {
    const runtime_cache_definition *cache = runtime_cache_definition_of();
    runtime_item_version plugin = {id, version};
    runtime_cache_locate_argument argument = SPISOR_INIT(runtime_cache_locate_argument);
    runtime_cache_locate_answer answer = SPISOR_INIT(runtime_cache_locate_answer);
    argument.cache = cache_place;
    argument.plugins = &plugin;
    argument.plugin_count = 1;
    int located = cache->locate(cache->context, &argument, &answer, NULL) == SPISOR_OK && answer.located_count > 0;
    cache->release_locate_answer(cache->context, &answer);
    return located;
}

static int is_installed(const char *cache, const cJSON *bundles, const char *id) {
    const cJSON *versions = cJSON_GetObjectItemCaseSensitive(bundles, id);
    for (const cJSON *version = versions == NULL ? NULL : versions->child; version != NULL; version = version->next) {
        if (cJSON_IsString(version) && is_located(cache, id, version->valuestring)) {
            return 1;
        }
    }
    return 0;
}

static cJSON *refusal_with(const char *id, const char *loader_id, const char *state, const char *fix) {
    const char *parts[5] = {"the plugin ", id, " that ", loader_id, state};
    return runtime_cache_refusal(parts, 5, fix);
}

static cJSON *not_installed(const char *id, const char *loader_id) {
    return refusal_with(id, loader_id, " requires is not installed", RUNTIME_REINSTALL_FIX);
}

static cJSON *not_enabled(const char *portable, const char *id, const char *loader_id, const char *loader_home) {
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

int runtime_check_required_plugins(const char *cache, const char *portable, const char *loader_id,
                                   const char *loader_home, const cJSON *standard, cJSON **refusal) {
    const cJSON *required = cJSON_GetObjectItemCaseSensitive(standard, "plugins");
    cJSON *bundles = runtime_cache_installed_bundles(cache);
    cJSON *settings = runtime_ecosystem_settings_values(loader_home, portable, refusal);
    int fine = bundles != NULL && settings != NULL;
    for (const cJSON *id = fine && required != NULL ? required->child : NULL; fine && id != NULL; id = id->next) {
        if (!is_installed(cache, bundles, id->valuestring)) {
            *refusal = not_installed(id->valuestring, loader_id);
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
