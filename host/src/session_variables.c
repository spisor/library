#include "session_variables.h"

#include <stdio.h>
#include <string.h>

#include "cache_locate.h"
#include "cache_refusal.h"
#include "front_door_window.h"
#include "json_members.h"
#include "node_json_file.h"
#include "paths.h"
#include "spisor/allocation.h"
#include "user_home.h"

#define SETTING_RECORD "variables"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static const cJSON *proxy_of(const cJSON *standard) {
    return member(member(standard, "application"), "proxy");
}

static int provides(const cJSON *manifest, const char *capability) {
    const cJSON *provided;
    cJSON_ArrayForEach(provided, member(member(manifest, "capabilities"), "provides")) {
        const char *id = cJSON_GetStringValue(provided);
        if (id != NULL && strcmp(id, capability) == 0) {
            return 1;
        }
    }
    return 0;
}

int host_session_has_provider(const char *cache, const cJSON *plugins, const cJSON *standard, int *has_provider) {
    const char *capability = runtime_json_text(proxy_of(standard), "providerCapability");
    cJSON *located = capability == NULL ? NULL : runtime_cache_locate_plugins(cache, plugins);
    int failed = capability != NULL && located == NULL;
    const cJSON *plugin;
    *has_provider = 0;
    cJSON_ArrayForEach(plugin, member(located, "located")) {
        int out_of_memory = 0;
        cJSON *manifest = runtime_read_node_json(runtime_json_text(plugin, "manifest"), &out_of_memory);
        failed |= out_of_memory;
        *has_provider |= provides(manifest, capability);
        cJSON_Delete(manifest);
    }
    cJSON_Delete(located);
    return !failed;
}

static int is_set(const cJSON *environment, const char *name) {
    return runtime_environment_variable(environment, name, RUNTIME_HOST_IS_WINDOWS) != NULL;
}

static int add_unless_set(cJSON *environment, const char *name, const char *value) {
    return is_set(environment, name) || cJSON_AddStringToObject(environment, name, value) != NULL;
}

static int add_beside_models(cJSON *environment, const cJSON *variables) {
    const cJSON *variable;
    cJSON_ArrayForEach(variable, member(variables, "beside")) {
        if (!add_unless_set(environment, variable->string, variable->valuestring)) {
            return 0;
        }
    }
    return 1;
}

static int add_window(cJSON *environment, const cJSON *proxy, const cJSON *mapped, cJSON *warnings) {
    const cJSON *declared = member(member(proxy, "modelVariables"), "window");
    const char *name = runtime_json_text(declared, "variable");
    const char *base_url = runtime_json_text(environment, runtime_json_text(proxy, "baseUrlVariable"));
    double window = 0;
    char text[32];
    if (name == NULL || base_url == NULL || is_set(environment, name)) {
        return 1;
    }
    if (!runtime_front_door_window(base_url, declared, mapped, &window, warnings)) {
        return 0;
    }
    snprintf(text, sizeof text, "%.0f", window);
    return window == 0 || cJSON_AddStringToObject(environment, name, text) != NULL;
}

static int warn_of_setting(cJSON *warnings, const char *name) {
    const char *parts[3] = {"the setting " SETTING_RECORD ".", name, " is neither true nor false, so its default holds"};
    char *warning = runtime_cache_text(parts, 3);
    int added = warning != NULL && cJSON_AddItemToArray(warnings, cJSON_CreateString(warning));
    spisor_memory_release(warning);
    return added;
}

static int add_switched(cJSON *environment, const cJSON *declared, const cJSON *settings, cJSON *warnings) {
    const cJSON *variable;
    cJSON_ArrayForEach(variable, member(declared, "variables")) {
        const cJSON *chosen = member(member(settings, SETTING_RECORD), variable->string);
        if (chosen != NULL && !cJSON_IsBool(chosen) && !warn_of_setting(warnings, variable->string)) {
            return 0;
        }
        if (cJSON_IsTrue(cJSON_IsBool(chosen) ? chosen : member(declared, "default")) &&
            !add_unless_set(environment, variable->string, variable->valuestring)) {
            return 0;
        }
    }
    return 1;
}

int host_add_session_variables(cJSON *environment, const cJSON *standard, const session_facts *facts, cJSON *warnings) {
    const cJSON *proxy = proxy_of(standard);
    int is_mapped = cJSON_GetArraySize(facts->models) > 0;
    if (is_mapped && !add_beside_models(environment, member(proxy, "modelVariables"))) {
        return 0;
    }
    if (!facts->has_provider) {
        return 1;
    }
    return (!is_mapped || add_window(environment, proxy, facts->mapped, warnings)) &&
           add_switched(environment, member(proxy, "sessionVariables"), facts->settings, warnings);
}
