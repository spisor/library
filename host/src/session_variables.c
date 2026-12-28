#include "session_variables.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cache_locate.h"
#include "refusal_json.h"
#include "front_door_window.h"
#include "json_members.h"
#include "node_json_file.h"
#include "paths.h"
#include "session_compaction.h"
#include "spisor/allocation.h"
#include "environment_names.h"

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
    char *warning = spisor_joined_text(parts, count);
    int added = warning != NULL && cJSON_AddItemToArray(warnings, cJSON_CreateString(warning));
    spisor_memory_release(warning);
    return added;
}

/** Adds the line before the others, since what is noted of them all is cut at the end (launch_note.h). */
static int warn_first(cJSON *warnings, const char *const *parts, size_t count) {
    char *warning = spisor_joined_text(parts, count);
    int added = warning != NULL && cJSON_InsertItemInArray(warnings, 0, cJSON_CreateString(warning));
    spisor_memory_release(warning);
    return added;
}

static int is_set(const cJSON *environment, const char *name) {
    return spisor_environment_variable(environment, name, RUNTIME_HOST_IS_WINDOWS) != NULL;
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

double host_token_count(const cJSON *environment, const char *name) {
    const char *value = spisor_environment_variable(environment, name, RUNTIME_HOST_IS_WINDOWS);
    size_t digits = value == NULL ? 0 : strspn(value, "0123456789");
    if (digits == 0) {
        return 0;
    }
    const char *suffix = value + digits;
    double unit = *suffix == 'k' || *suffix == 'K' ? 1000 : *suffix == 'm' || *suffix == 'M' ? 1000000 : 1;
    return suffix[unit > 1] == '\0' ? strtod(value, NULL) * unit : 0;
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
    return warn_first(warnings, parts, 6);
}

static int is_reply_limited(const cJSON *declared, const runtime_smallest_model *smallest) {
    return smallest->window < number(member(declared, "output"), "below");
}

/**
 * Whether the smallest model holds back something else that answers: a larger one, or one of the application's own, which
 * keeps its own context and is held by the reply limit alone.
 */
static int is_shrinking(const session_facts *facts, const cJSON *declared, const runtime_smallest_model *smallest) {
    const cJSON *id;
    cJSON_ArrayForEach(id, facts->models->ids) {
        double window = runtime_told_size(&facts->sizes, declared, id->valuestring).window;
        if ((window > 0 ? window : number(declared, "assumed")) > smallest->window) {
            return 1;
        }
    }
    return facts->models->has_own && is_reply_limited(declared, smallest);
}

/** Names a model the user never chose that limits what else answers, and where to choose. */
static int warn_of_unchosen(cJSON *warnings, const session_facts *facts, const cJSON *declared,
                            const runtime_smallest_model *smallest, const char *tokens) {
    const char *parts[6] = {smallest->id, " sets the limits of this whole session, a context of ", tokens,
                            is_reply_limited(declared, smallest) ? " tokens and shorter replies" : " tokens",
                            ", though nobody mapped it, because nothing is mapped and it is the smallest model that "
                            "answers: to choose, map a tier in ",
                            facts->map_setting};
    if (facts->models->fallback != NULL || facts->models->is_open || facts->map_setting == NULL || !is_shrinking(facts, declared, smallest)) {
        return 1;
    }
    return warn_first(warnings, parts, 6);
}

static int warn_of_silence(cJSON *warnings, const char *base_url, const cJSON *variables, const char *tokens) {
    const char *parts[7] = {base_url, runtime_json_text(variables, "listing"), " did not list the models, so a context of ",
                            tokens, " tokens counts for this session: start again, or set ",
                            runtime_json_text(member(variables, "window"), "variable"), " yourself"};
    return warn(warnings, parts, 7);
}

/** Has *smallest be what an awaited provider may offer, with the assumed window, unless a smaller one answers already. */
static void count_unknown(const session_models *models, const cJSON *declared, runtime_smallest_model *smallest) {
    double assumed = number(declared, "assumed");
    if (models->assumes && (smallest->id == NULL || smallest->window > assumed)) {
        *smallest = (runtime_smallest_model){models->awaited, assumed, 0};
    }
}

/** Hands the window of the smallest mapped model and says when it cannot be used. */
static int add_found_window(cJSON *environment, const cJSON *standard, const session_facts *facts,
                            runtime_smallest_model *smallest, cJSON *warnings) {
    const cJSON *variables = member(proxy_of(standard), "modelVariables");
    const cJSON *declared = member(variables, "window");
    char tokens[32];
    if (!runtime_smallest_window(&facts->sizes, declared, facts->models->ids, smallest, warnings)) {
        return 0;
    }
    count_unknown(facts->models, declared, smallest);
    if (smallest->id == NULL) {
        return 1;
    }
    snprintf(tokens, sizeof tokens, "%.0f", smallest->window);
    return (facts->sizes.listing != NULL || warn_of_silence(warnings, facts->base_url, variables, tokens)) &&
           add_unless_set(environment, runtime_json_text(declared, "variable"), tokens) &&
           warn_of_unchosen(warnings, facts, declared, smallest, tokens) &&
           warn_of_unusable(warnings, standard, declared, smallest);
}

/**
 * @implNote The variable for the reply holds for every model the application asks for, its own on the user's login too, so it
 * is not handed where that login answers: the front door lowers the reply for whoever has a small model there.
 */
static int add_limits(cJSON *environment, const cJSON *standard, const session_facts *facts, cJSON *warnings) {
    const cJSON *declared = member(member(proxy_of(standard), "modelVariables"), "window");
    const char *name = runtime_json_text(declared, "variable");
    runtime_smallest_model smallest = {NULL, 0, 0};
    if (name == NULL || facts->base_url == NULL) {
        return 1;
    }
    if (is_set(environment, name)) {
        smallest.window = host_token_count(environment, name);
    } else if (!add_found_window(environment, standard, facts, &smallest, warnings)) {
        return 0;
    }
    return (cJSON_GetArraySize(facts->models->own_login) > 0 || add_output(environment, member(declared, "output"), &smallest)) &&
           host_add_compaction(environment, standard, facts, warnings);
}

static int warn_of_setting(cJSON *warnings, const char *name) {
    const char *parts[3] = {"the setting " SETTING_RECORD ".", name, " is neither true nor false, so its default holds"};
    return warn(warnings, parts, 3);
}

static int is_named_in(const cJSON *names, const char *name) {
    const cJSON *each;
    cJSON_ArrayForEach(each, names) {
        if (cJSON_IsString(each) && strcmp(each->valuestring, name) == 0) {
            return 1;
        }
    }
    return 0;
}

/** Whether the variable is set for a user whose settings do not name it. */
static int is_set_by_default(const cJSON *declared, const char *name, const session_facts *facts) {
    return cJSON_IsTrue(member(declared, "default")) &&
           (facts->is_handed_placeholder || !is_named_in(member(declared, "onlyWithPlaceholder"), name));
}

static int add_switched(cJSON *environment, const cJSON *declared, const session_facts *facts, cJSON *warnings) {
    const cJSON *variable;
    cJSON_ArrayForEach(variable, member(declared, "variables")) {
        const cJSON *chosen = member(member(facts->settings, SETTING_RECORD), variable->string);
        if (chosen != NULL && !cJSON_IsBool(chosen) && !warn_of_setting(warnings, variable->string)) {
            return 0;
        }
        int is_on = cJSON_IsBool(chosen) ? cJSON_IsTrue(chosen) : is_set_by_default(declared, variable->string, facts);
        if (is_on && !add_unless_set(environment, variable->string, variable->valuestring)) {
            return 0;
        }
    }
    return 1;
}

int host_add_session_variables(cJSON *environment, const cJSON *standard, const session_facts *facts, cJSON *warnings) {
    const cJSON *proxy = proxy_of(standard);
    int is_mapped = cJSON_GetArraySize(facts->models->ids) > 0 || facts->models->is_open;
    if (is_mapped && !add_beside_models(environment, member(proxy, "modelVariables"))) {
        return 0;
    }
    if (!facts->has_provider) {
        return 1;
    }
    return (!is_mapped || add_limits(environment, standard, facts, warnings)) &&
           add_switched(environment, member(proxy, "sessionVariables"), facts, warnings);
}
