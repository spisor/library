#include "session_awaited.h"

#include <string.h>

#include "allocation.h"
#include "refusal_json.h"
#include "json_members.h"
#include "paths.h"
#include "session_repairs.h"
#include "environment_names.h"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

/** Sets *provides to whether the loader's plugin id is a provider; 0 when memory runs out. */
static int is_provider(const launch_session *session, const loader_start *loader, const char *id, int *provides) {
    const char *version = runtime_json_text(loader->plugins, id);
    cJSON *alone = cJSON_CreateObject();
    int made = alone != NULL && (version == NULL || cJSON_AddStringToObject(alone, id, version) != NULL);
    int asked = made && host_session_has_provider(session->context->cache, alone, loader->standard, provides);
    cJSON_Delete(alone);
    return asked;
}

static int add_name(char **names, const char *name) {
    const char *parts[3] = {*names == NULL ? "" : *names, *names == NULL ? "" : ", ", name};
    char *longer = spisor_joined_text(parts, 3);
    if (longer == NULL) {
        return 0;
    }
    spisor_memory_release(*names);
    *names = longer;
    return 1;
}

/** Adds the providers of layer to providers, as awaited ones or as there; 0 when memory runs out. */
static int add_providers_of(const launch_session *session, const loader_start *loader, const cJSON *layer,
                            int is_awaited, session_providers *providers) {
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, member(layer, "plugins")) {
        int provides = 0;
        if (!is_provider(session, loader, plugin->string, &provides) ||
            (provides && is_awaited && !add_name(&providers->awaited, plugin->string))) {
            return 0;
        }
        providers->has_ready = providers->has_ready || (provides && !is_awaited);
    }
    return 1;
}

int host_awaited_providers(const launch_session *session, const loader_start *loader, const cJSON *wire,
                           session_providers *providers) {
    const cJSON *layer;
    *providers = (session_providers){NULL, 0};
    cJSON_ArrayForEach(layer, session->layers) {
        runtime_repair_state state = runtime_repair_of(wire, runtime_json_text(layer, "language"));
        if (state != RUNTIME_REPAIR_AWAY &&
            !add_providers_of(session, loader, layer, state == RUNTIME_REPAIR_AGAIN, providers)) {
            spisor_memory_release(providers->awaited);
            providers->awaited = NULL;
            return 0;
        }
    }
    return 1;
}

int host_count_awaited_models(const runtime_model_sizes *sizes, session_models *models) {
    if (models->awaited == NULL || models->fallback != NULL) {
        return 1;
    }
    int known = runtime_add_unlisted_known(sizes, models->ids);
    models->assumes = known == 0;
    return known >= 0;
}

static double count_of(const cJSON *object, const char *name) {
    const cJSON *count = member(object, name);
    return cJSON_IsNumber(count) ? count->valuedouble : 0;
}

static int warn_first(cJSON *warnings, const char *const *parts, size_t count) {
    char *warning = spisor_joined_text(parts, count);
    int added = warning != NULL && cJSON_InsertItemInArray(warnings, 0, cJSON_CreateString(warning));
    spisor_memory_release(warning);
    return added;
}

static int warn_of_open(cJSON *warnings, const session_facts *facts, const char *tokens, int is_assumed) {
    const session_models *models = facts->models;
    const char *parts[8] = {models->awaited,
                            " may still join this session and nothing is mapped, so which model answers a tier is decided at "
                            "every request, while the context counts as ",
                            tokens, " tokens throughout",
                            is_assumed ? ", assumed because the size of what " : "",
                            is_assumed ? models->awaited : "", is_assumed ? " offers is not known yet" : "",
                            ": to settle it, map a tier in "};
    char *line = spisor_joined_text(parts, 8);
    const char *whole[2] = {line, facts->map_setting};
    int warned = line != NULL && warn_first(warnings, whole, 2);
    spisor_memory_release(line);
    return warned;
}

static int warn_of_settled(cJSON *warnings, const session_facts *facts) {
    const char *parts[3] = {facts->models->awaited,
                            " may still join this session, but each tier you did not map stays with the model that answers it "
                            "now: to choose another, map it in ",
                            facts->map_setting};
    return warn_first(warnings, parts, 3);
}

/** Whether a model stands beside the application's own login in any slot. */
static int is_any_beside_login(const cJSON *own_login) {
    const cJSON *beside;
    cJSON_ArrayForEach(beside, own_login) {
        if (cJSON_GetArraySize(beside) > 0) {
            return 1;
        }
    }
    return 0;
}

/** Says whose service answers meanwhile, as the user pays for that with their own login. */
static int warn_of_login_meanwhile(cJSON *warnings, const session_facts *facts) {
    const char *parts[3] = {facts->models->awaited, " is not there yet, so until it has joined your own login answers the models set to "
                            "both: wait with your first prompt, or take the login out of ", facts->map_setting};
    return warn_first(warnings, parts, 3);
}

int host_warn_of_awaited(const cJSON *environment, const cJSON *standard, const session_facts *facts, cJSON *warnings) {
    const cJSON *variables = member(member(member(standard, "application"), "proxy"), "modelVariables");
    const char *name = runtime_json_text(member(variables, "window"), "variable");
    const char *tokens = name == NULL ? NULL : spisor_environment_variable(environment, name, RUNTIME_HOST_IS_WINDOWS);
    if (facts->models->awaited == NULL || facts->map_setting == NULL) {
        return 1;
    }
    if (is_any_beside_login(facts->models->own_login) && !warn_of_login_meanwhile(warnings, facts)) {
        return 0;
    }
    if (facts->models->is_open && tokens != NULL) {
        int is_assumed = facts->models->assumes && host_token_count(environment, name) == count_of(member(variables, "window"), "assumed");
        return warn_of_open(warnings, facts, tokens, is_assumed);
    }
    return !facts->models->are_settled || warn_of_settled(warnings, facts);
}
