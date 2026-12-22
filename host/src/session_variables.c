#include "session_variables.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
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

static int warn(cJSON *warnings, const char *const *parts, size_t count) {
    char *warning = runtime_cache_text(parts, count);
    int added = warning != NULL && cJSON_AddItemToArray(warnings, cJSON_CreateString(warning));
    spisor_memory_release(warning);
    return added;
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

/** The count of tokens the user set under name, in thousands with a k and in millions with an m; 0 for no such count. */
static double own_count(const cJSON *environment, const char *name) {
    const char *value = runtime_environment_variable(environment, name, RUNTIME_HOST_IS_WINDOWS);
    size_t digits = strspn(value, "0123456789");
    const char *suffix = value + digits;
    double unit = *suffix == 'k' || *suffix == 'K' ? 1000 : *suffix == 'm' || *suffix == 'M' ? 1000000 : 1;
    return digits > 0 && suffix[unit > 1] == '\0' ? strtod(value, NULL) * unit : 0;
}

static double number(const cJSON *object, const char *name) {
    const cJSON *value = member(object, name);
    return cJSON_IsNumber(value) ? value->valuedouble : 0;
}

static int add_output(cJSON *environment, const cJSON *declared, const runtime_smallest_model *smallest) {
    double output = floor(smallest->window * number(declared, "share"));
    char tokens[32];
    if (output < 1 || smallest->window >= number(declared, "below")) {
        return 1;
    }
    if (smallest->output > 0 && smallest->output < output) {
        output = smallest->output;
    }
    if (output > number(declared, "most")) {
        output = number(declared, "most");
    }
    snprintf(tokens, sizeof tokens, "%.0f", output);
    return add_unless_set(environment, runtime_json_text(declared, "variable"), tokens);
}

static int warn_of_unusable(cJSON *warnings, const cJSON *standard, const cJSON *declared,
                            const runtime_smallest_model *smallest) {
    char window[32];
    const char *parts[6] = {smallest->id, " has a context of ", window, " tokens, too small for ",
                            runtime_json_text(member(standard, "application"), "label"),
                            ", which will drop most of the conversation at nearly every turn"};
    if (smallest->window >= number(declared, "usableFrom")) {
        return 1;
    }
    snprintf(window, sizeof window, "%.0f", smallest->window);
    return warn(warnings, parts, 6);
}

static int warn_of_silence(cJSON *warnings, const char *base_url, const cJSON *variables, const char *tokens) {
    const char *parts[7] = {base_url, runtime_json_text(variables, "listing"), " did not list the models, so a context of ",
                            tokens, " tokens counts for this session: start again, or set ",
                            runtime_json_text(member(variables, "window"), "variable"), " yourself"};
    return warn(warnings, parts, 7);
}

/** Hands the window of the smallest mapped model and says when it cannot be used. */
static int add_found_window(cJSON *environment, const cJSON *standard, const session_facts *facts,
                            runtime_smallest_model *smallest, cJSON *warnings) {
    const cJSON *variables = member(proxy_of(standard), "modelVariables");
    const cJSON *declared = member(variables, "window");
    char tokens[32];
    if (!runtime_smallest_window(&facts->sizes, declared, facts->mapped, smallest, warnings)) {
        return 0;
    }
    if (smallest->id == NULL) {
        return 1;
    }
    snprintf(tokens, sizeof tokens, "%.0f", smallest->window);
    return (facts->sizes.listing != NULL || warn_of_silence(warnings, facts->base_url, variables, tokens)) &&
           add_unless_set(environment, runtime_json_text(declared, "variable"), tokens) &&
           warn_of_unusable(warnings, standard, declared, smallest);
}

static int add_limits(cJSON *environment, const cJSON *standard, const session_facts *facts, cJSON *warnings) {
    const cJSON *declared = member(member(proxy_of(standard), "modelVariables"), "window");
    const char *name = runtime_json_text(declared, "variable");
    runtime_smallest_model smallest = {NULL, 0, 0};
    if (name == NULL || facts->base_url == NULL) {
        return 1;
    }
    if (is_set(environment, name)) {
        smallest.window = own_count(environment, name);
    } else if (!add_found_window(environment, standard, facts, &smallest, warnings)) {
        return 0;
    }
    return add_output(environment, member(declared, "output"), &smallest);
}

static int warn_of_setting(cJSON *warnings, const char *name) {
    const char *parts[3] = {"the setting " SETTING_RECORD ".", name, " is neither true nor false, so its default holds"};
    return warn(warnings, parts, 3);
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
    int is_mapped = cJSON_GetArraySize(facts->mapped) > 0;
    if (is_mapped && !add_beside_models(environment, member(proxy, "modelVariables"))) {
        return 0;
    }
    if (!facts->has_provider) {
        return 1;
    }
    return (!is_mapped || add_limits(environment, standard, facts, warnings)) &&
           add_switched(environment, member(proxy, "sessionVariables"), facts->settings, warnings);
}
