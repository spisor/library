#include "host_front_door.h"
#include "allocation.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cache_refusal.h"
#include "config.h"
#include "hosts_layers.h"
#include "json_service.h"
#include "node_json_file.h"
#include "plugin_scope.h"
#include "registry.h"
#include "json_members.h"

#define SETTING_TARGET "setting:"
#define LOOPBACK_URL "http://127.0.0.1:"
#define NO_PORT_FIX_START "install a version of "
#define NO_PORT_FIX_END " that declares the port it listens on as port access with mode listen"
#define NO_PLACEHOLDER_FIX_END                                                                                         \
    " that declares the setting holding its placeholder authorization as frontDoor.placeholderAuthorization, "        \
    "setting:<key>"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int is_text(const cJSON *object, const char *name, const char *expected) {
    const char *text = runtime_json_text(object, name);
    return text != NULL && strcmp(text, expected) == 0;
}

static int is_port(const cJSON *value) {
    return cJSON_IsNumber(value) && value->valuedouble >= 1 && value->valuedouble <= 65535 &&
           floor(value->valuedouble) == value->valuedouble;
}

/**
 * Whether the run's layer holds its loader's front door.
 *
 * @implNote hosts.start answers the run's identity by runtime_run_identity, the loader id alone exactly for that layer.
 */
static int holds_front_door(const runtime_host_run *run) {
    return strcmp(run->run_id, run->host_id) == 0;
}

static const char *located_manifest(const runtime_host_run *run, const char *plugin) {
    const cJSON *found;
    cJSON_ArrayForEach(found, member(run->located, "located")) {
        if (is_text(found, "id", plugin)) {
            return runtime_json_text(found, "manifest");
        }
    }
    return NULL;
}

/** The target of the manifest's first `port` access with mode `listen`, NULL when it declares none. */
static const cJSON *listening_target(const cJSON *manifest) {
    const cJSON *access;
    cJSON_ArrayForEach(access, member(manifest, "access")) {
        if (is_text(access, "kind", "port") && is_text(access, "mode", "listen")) {
            return member(access, "target");
        }
    }
    return NULL;
}

/** The key a `setting:<key>` target names, NULL when target is no such text. */
static const char *setting_key(const cJSON *target) {
    const char *text = cJSON_GetStringValue(target);
    size_t length = strlen(SETTING_TARGET);
    return text != NULL && strncmp(text, SETTING_TARGET, length) == 0 && text[length] != '\0' ? text + length : NULL;
}

/** A refusal naming plugin as the loader's front door, `reason` after it; NULL when memory runs out. */
static cJSON *front_door_refusal(const runtime_host_run *run, const char *plugin, const char *reason,
                                 const char *fix) {
    const char *parts[4] = {plugin, ", the front door of ", run->host_id, reason};
    return runtime_cache_refusal(parts, 4, fix);
}

/** A refusal of a front door for `reason`, whose fix is to install a version of it that `fix_end` describes. */
static cJSON *undeclared_refusal(const runtime_host_run *run, const char *plugin, const char *reason,
                                 const char *fix_end) {
    const char *fix_parts[3] = {NO_PORT_FIX_START, plugin, fix_end};
    char *fix = runtime_cache_text(fix_parts, 3);
    cJSON *refusal = fix == NULL ? NULL : front_door_refusal(run, plugin, reason, fix);
    spisor_memory_release(fix);
    return refusal;
}

static cJSON *no_port_refusal(const runtime_host_run *run, const char *plugin) {
    return undeclared_refusal(run, plugin,
                              ", declares no fixed port it listens on, so its application cannot be handed the address",
                              NO_PORT_FIX_END);
}

static cJSON *no_placeholder_refusal(const runtime_host_run *run, const char *plugin) {
    return undeclared_refusal(run, plugin,
                              ", declares no setting holding its placeholder authorization, so its application cannot "
                              "be handed the placeholder",
                              NO_PLACEHOLDER_FIX_END);
}

/** Sets *value to what the merged settings of the plugin at manifest hold at key, as its scope's config reads them. */
static spisor_status setting_of(const char *manifest, const char *key, cJSON **value, spisor_refusal *refusal) {
    runtime_plugin_scope *scope = NULL;
    spisor_status status = runtime_plugin_scope_open(manifest, &scope, refusal);
    if (status == SPISOR_OK) {
        runtime_config_request request = runtime_plugin_scope_request(scope);
        request.key = key;
        status = runtime_config_get_value(&request, value, refusal);
    }
    runtime_plugin_scope_release(scope);
    return status;
}

/** What is wrong with a setting holding `value`, or that could not be read for `detail`. */
static const char *setting_problem(const cJSON *value, const char *detail) {
    if (detail != NULL) {
        return " holds, which cannot be read: ";
    }
    return value == NULL ? ", which is not set" : " holds, which is no port from 1 to 65535";
}

/**
 * A refusal of a setting that holds no port: one that is not set when `value` and `detail` are NULL, one whose
 * `detail` says why it could not be read, else one holding something else.
 */
static cJSON *unusable_setting_refusal(const runtime_host_run *run, const char *plugin, const char *key,
                                       const cJSON *value, const char *detail) {
    const char *reason_parts[4] = {", listens on the port its setting ", key, setting_problem(value, detail),
                                   detail == NULL ? "" : detail};
    const char *fix_parts[4] = {"set ", key, " of ", plugin};
    char *reason = runtime_cache_text(reason_parts, 4);
    char *fix_start = runtime_cache_text(fix_parts, 4);
    const char *fix_whole[2] = {fix_start, " to a port from 1 to 65535"};
    char *fix = fix_start == NULL ? NULL : runtime_cache_text(fix_whole, 2);
    cJSON *refusal = reason == NULL || fix == NULL ? NULL : front_door_refusal(run, plugin, reason, fix);
    spisor_memory_release(fix);
    spisor_memory_release(fix_start);
    spisor_memory_release(reason);
    return refusal;
}

static cJSON *unreadable_manifest_refusal(const runtime_host_run *run, const char *plugin, const char *path) {
    const char *parts[3] = {", has a manifest at ", path, " that cannot be read as JSON"};
    char *reason = runtime_cache_text(parts, 3);
    cJSON *refusal = reason == NULL ? NULL : front_door_refusal(run, plugin, reason, RUNTIME_REINSTALL_FIX);
    spisor_memory_release(reason);
    return refusal;
}

/**
 * The port the front door `plugin`, whose readable manifest is at `path`, declares it listens on, or 0 with *refusal
 * set when it declares no fixed port or its setting holds none, or with it NULL when memory runs out.
 */
static int declared_port(const runtime_host_run *run, const char *plugin, const char *path, const cJSON *manifest,
                         cJSON **refusal) {
    const cJSON *target = listening_target(manifest);
    const char *key = setting_key(target);
    int port = 0;
    if (is_port(target)) {
        port = (int)target->valuedouble;
    } else if (key != NULL) {
        spisor_refusal refused = SPISOR_INIT(spisor_refusal);
        cJSON *value = NULL;
        spisor_status status = setting_of(path, key, &value, &refused);
        port = status == SPISOR_OK && is_port(value) ? (int)value->valuedouble : 0;
        if (port == 0 && status != SPISOR_OUT_OF_MEMORY) {
            *refusal = unusable_setting_refusal(run, plugin, key, value, status == SPISOR_OK ? NULL : refused.detail);
        }
        cJSON_Delete(value);
        spisor_refusal_release(&refused);
    } else {
        *refusal = no_port_refusal(run, plugin);
    }
    return port;
}

static int is_control_or_space(unsigned char character) {
    return character <= ' ' || character == 0x7f;
}

/**
 * Whether token is one the application can send whole: no control character anywhere and no space at either end.
 *
 * @implNote The proxy recognises its placeholder by an exact match, so a token a header would trim, or one carrying a
 * line break that would start a header of its own, must never be handed out.
 */
static int is_sendable_token(const char *token) {
    size_t length = strlen(token);
    if (length == 0 || is_control_or_space((unsigned char)token[0]) ||
        is_control_or_space((unsigned char)token[length - 1])) {
        return 0;
    }
    for (size_t index = 0; index < length; index++) {
        if ((unsigned char)token[index] < ' ' || (unsigned char)token[index] == 0x7f) {
            return 0;
        }
    }
    return 1;
}

/** The token `value` carries after `prefix`, NULL when it is no text holding a sendable token after prefix. */
static const char *placeholder_token(const cJSON *value, const char *prefix) {
    const char *text = cJSON_GetStringValue(value);
    size_t length = strlen(prefix);
    return text != NULL && strncmp(text, prefix, length) == 0 && is_sendable_token(text + length) ? text + length
                                                                                                  : NULL;
}

/**
 * A refusal of a placeholder setting: one that is not set when `value` and `detail` are NULL, one whose `detail` says
 * why it could not be read, else one holding no sendable token after `prefix`.
 */
static cJSON *unusable_placeholder_refusal(const runtime_host_run *run, const char *plugin, const char *key,
                                           const char *prefix, const cJSON *value, const char *detail) {
    const char *problem = detail != NULL ? ", which cannot be read: "
                          : value == NULL ? ", which is not set"
                                          : ", which holds no token after the prefix its application writes, \"";
    const char *reason_parts[5] = {", takes its placeholder authorization from its setting ", key, problem,
                                   detail != NULL ? detail : value == NULL ? "" : prefix,
                                   detail == NULL && value != NULL
                                       ? "\", or one with a space at either end or a control character"
                                       : ""};
    const char *fix_parts[6] = {"set ", key, " of ", plugin, " to \"", prefix};
    char *reason = runtime_cache_text(reason_parts, 5);
    char *fix_start = runtime_cache_text(fix_parts, 6);
    const char *fix_whole[2] = {fix_start,
                                "\" followed by the placeholder token, with no space at either end and no control "
                                "character"};
    char *fix = fix_start == NULL ? NULL : runtime_cache_text(fix_whole, 2);
    cJSON *refusal = reason == NULL || fix == NULL ? NULL : front_door_refusal(run, plugin, reason, fix);
    spisor_memory_release(fix);
    spisor_memory_release(fix_start);
    spisor_memory_release(reason);
    return refusal;
}

/**
 * Sets the standard's placeholder variable to the token the front door accepts: what the setting its manifest names as
 * `frontDoor.placeholderAuthorization` holds after the `authorizationPrefix` the application writes before it. 0 with
 * *refusal set when the front door names no such setting or it holds no token after the prefix, or with it NULL when
 * memory runs out.
 */
static int add_placeholder(cJSON *environment, const runtime_host_run *run, const char *plugin, const char *path,
                           const cJSON *manifest, const cJSON *placeholder, cJSON **refusal) {
    const char *key = setting_key(member(member(manifest, "frontDoor"), "placeholderAuthorization"));
    const char *prefix = cJSON_GetStringValue(member(placeholder, "authorizationPrefix"));
    spisor_refusal refused = SPISOR_INIT(spisor_refusal);
    cJSON *value = NULL;
    spisor_status status;
    const char *token;
    int added;
    if (key == NULL) {
        *refusal = no_placeholder_refusal(run, plugin);
        return 0;
    }
    status = setting_of(path, key, &value, &refused);
    token = status == SPISOR_OK ? placeholder_token(value, prefix) : NULL;
    added = token != NULL &&
            cJSON_AddStringToObject(environment, runtime_json_text(placeholder, "variable"), token) != NULL;
    if (token == NULL && status != SPISOR_OUT_OF_MEMORY) {
        *refusal = unusable_placeholder_refusal(run, plugin, key, prefix, value,
                                                status == SPISOR_OK ? NULL : refused.detail);
    }
    cJSON_Delete(value);
    spisor_refusal_release(&refused);
    return added;
}

#define TIER_PLACEHOLDER "{{TIER}}"
#define DEFAULT_SLOT "default"
#define NO_MODEL_MAP_FIX_END " that declares the setting holding its model map as frontDoor.modelMap, setting:<key>"
#define MODEL_MAP_FIX_END " to an object of tiers to lists of {model, name}, or remove it"

static cJSON *no_model_map_refusal(const runtime_host_run *run, const char *plugin) {
    return undeclared_refusal(run, plugin,
                              ", declares no setting holding its model map, so its application cannot be handed the "
                              "models its loader names",
                              NO_MODEL_MAP_FIX_END);
}

/** A refusal of the model map setting `key`: `problem` and `detail` after its name, fixed as `fix_end` says. */
static cJSON *model_map_refusal(const runtime_host_run *run, const char *plugin, const char *key, const char *problem,
                                const char *detail, const char *fix_end) {
    const char *reason_parts[4] = {", takes its model map from its setting ", key, problem, detail};
    const char *fix_parts[5] = {"set ", key, " of ", plugin, fix_end};
    char *reason = runtime_cache_text(reason_parts, 4);
    char *fix = runtime_cache_text(fix_parts, 5);
    cJSON *refusal = reason == NULL || fix == NULL ? NULL : front_door_refusal(run, plugin, reason, fix);
    spisor_memory_release(fix);
    spisor_memory_release(reason);
    return refusal;
}

static int is_ascii_word_character(char character) {
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
           (character >= '0' && character <= '9') || character == '_';
}

static int is_tier_name(const char *tier) {
    if (*tier == '\0') {
        return 0;
    }
    for (; *tier != '\0'; tier++) {
        if (!is_ascii_word_character(*tier)) {
            return 0;
        }
    }
    return 1;
}

/** The first assignment of chain when it names a model, NULL otherwise. */
static const cJSON *primary_of(const cJSON *chain) {
    const cJSON *first = cJSON_IsArray(chain) ? chain->child : NULL;
    return runtime_json_nonempty_text(first, "model") != NULL ? first : NULL;
}

static int is_tier_chain(const cJSON *chain) {
    return primary_of(chain) != NULL && strcmp(chain->string, DEFAULT_SLOT) != 0;
}

/** The first tier of map whose chain names a model and whose name cannot stand in a variable name, NULL for none. */
static const char *unnamable_tier(const cJSON *map) {
    const cJSON *chain;
    cJSON_ArrayForEach(chain, map) {
        if (is_tier_chain(chain) && !is_tier_name(chain->string)) {
            return chain->string;
        }
    }
    return NULL;
}

/** name_template with every {{TIER}} replaced by tier in upper case; NULL when memory runs out. */
static char *tier_variable(const char *name_template, const char *tier) {
    size_t placeholder_length = strlen(TIER_PLACEHOLDER);
    size_t tier_length = strlen(tier);
    size_t count = 0;
    for (const char *at = strstr(name_template, TIER_PLACEHOLDER); at != NULL;
         at = strstr(at + placeholder_length, TIER_PLACEHOLDER)) {
        count++;
    }
    char *name = spisor_memory_allocate(strlen(name_template) - count * placeholder_length + count * tier_length + 1);
    char *written = name;
    const char *rest = name_template;
    if (name == NULL) {
        return NULL;
    }
    for (const char *at = strstr(rest, TIER_PLACEHOLDER); at != NULL; at = strstr(rest, TIER_PLACEHOLDER)) {
        memcpy(written, rest, (size_t)(at - rest));
        written += at - rest;
        for (size_t index = 0; index < tier_length; index++) {
            *written++ = tier[index] >= 'a' && tier[index] <= 'z' ? (char)(tier[index] - 'a' + 'A') : tier[index];
        }
        rest = at + placeholder_length;
    }
    strcpy(written, rest);
    return name;
}

static int add_tier_variable(cJSON *environment, const char *name_template, const char *tier, const char *value) {
    char *name = name_template == NULL ? NULL : tier_variable(name_template, tier);
    int added = name_template == NULL || (name != NULL && cJSON_AddStringToObject(environment, name, value) != NULL);
    spisor_memory_release(name);
    return added;
}

static int add_tier_pair(cJSON *environment, const cJSON *variables, const cJSON *chain) {
    const cJSON *primary = primary_of(chain);
    const char *model = runtime_json_nonempty_text(primary, "model");
    const char *name = runtime_json_nonempty_text(primary, "name");
    if (!is_tier_chain(chain)) {
        return 1;
    }
    return add_tier_variable(environment, runtime_json_text(variables, "tierModel"), chain->string, model) &&
           add_tier_variable(environment, runtime_json_text(variables, "tierModelName"), chain->string,
                             name == NULL ? model : name);
}

/** Every tier's pair the standard's variables name, then its `model` variable set to the default slot's model. */
static int add_model_pairs(cJSON *environment, const cJSON *variables, const cJSON *map) {
    const cJSON *chain;
    const char *default_variable = runtime_json_text(variables, "model");
    const char *default_model = runtime_json_nonempty_text(primary_of(member(map, DEFAULT_SLOT)), "model");
    cJSON_ArrayForEach(chain, map) {
        if (!add_tier_pair(environment, variables, chain)) {
            return 0;
        }
    }
    return default_variable == NULL || default_model == NULL ||
           cJSON_AddStringToObject(environment, default_variable, default_model) != NULL;
}

static cJSON *unnamable_tier_refusal(const runtime_host_run *run, const char *plugin, const char *key,
                                     const char *tier) {
    const char *problem_parts[3] = {", whose tier \"", tier, "\" cannot stand in a variable name"};
    char *problem = runtime_cache_text(problem_parts, 3);
    cJSON *refusal = problem == NULL ? NULL
                                     : model_map_refusal(run, plugin, key, problem, "",
                                                         " with every tier named by letters, digits and _ alone");
    spisor_memory_release(problem);
    return refusal;
}

/** Adds the pairs of the map `value` holds, nothing when it is NULL; 0 with *refusal set as add_models answers. */
static int add_stored_models(cJSON *environment, const runtime_host_run *run, const char *plugin, const char *key,
                             const cJSON *variables, const cJSON *value, cJSON **refusal) {
    const char *tier = cJSON_IsObject(value) ? unnamable_tier(value) : NULL;
    if (value == NULL) {
        return 1;
    }
    if (!cJSON_IsObject(value)) {
        *refusal = model_map_refusal(run, plugin, key, ", which holds no object of tiers to lists of models", "",
                                     MODEL_MAP_FIX_END);
        return 0;
    }
    if (tier != NULL) {
        *refusal = unnamable_tier_refusal(run, plugin, key, tier);
        return 0;
    }
    return add_model_pairs(environment, variables, value);
}

/**
 * Sets the model variables the standard names, `variables`, to what the map in the setting the front door's manifest
 * names as `frontDoor.modelMap` assigns: each tier's first model and its name, the name defaulting to the model, and
 * the default slot's first model. Nothing when the standard names no model variables or the setting holds no map. 0
 * with *refusal set when the front door names no such setting or its setting holds no usable map, or with it NULL
 * when memory runs out.
 */
static int add_models(cJSON *environment, const runtime_host_run *run, const char *plugin, const char *path,
                      const cJSON *manifest, const cJSON *variables, cJSON **refusal) {
    const char *key = setting_key(member(member(manifest, "frontDoor"), "modelMap"));
    spisor_refusal refused = SPISOR_INIT(spisor_refusal);
    cJSON *value = NULL;
    spisor_status status;
    int added = 0;
    if (variables == NULL) {
        return 1;
    }
    if (key == NULL) {
        *refusal = no_model_map_refusal(run, plugin);
        return 0;
    }
    status = setting_of(path, key, &value, &refused);
    if (status == SPISOR_OK || status == SPISOR_NONE) {
        added = add_stored_models(environment, run, plugin, key, variables, value, refusal);
    } else if (status != SPISOR_OUT_OF_MEMORY) {
        *refusal = model_map_refusal(run, plugin, key, ", which cannot be read: ",
                                     refused.detail == NULL ? "" : refused.detail, MODEL_MAP_FIX_END);
    }
    cJSON_Delete(value);
    spisor_refusal_release(&refused);
    return added;
}

static int add_base_url(cJSON *environment, const cJSON *proxy, int port) {
    char base_url[sizeof LOOPBACK_URL + 8];
    snprintf(base_url, sizeof base_url, LOOPBACK_URL "%d", port);
    return cJSON_AddStringToObject(environment, runtime_json_text(proxy, "baseUrlVariable"), base_url) != NULL;
}

/** The variables of the front door `plugin`, whose manifest is at `path`, or NULL as the public function answers. */
static cJSON *located_front_door_environment(const runtime_host_run *run, const cJSON *proxy, const char *plugin,
                                             const char *path, cJSON **refusal) {
    int out_of_memory = 0;
    cJSON *manifest = runtime_read_node_json(path, &out_of_memory);
    int port = manifest == NULL ? 0 : declared_port(run, plugin, path, manifest, refusal);
    cJSON *environment = port == 0 ? NULL : cJSON_CreateObject();
    if (manifest == NULL && !out_of_memory) {
        *refusal = unreadable_manifest_refusal(run, plugin, path);
    }
    if (environment != NULL &&
        !(add_base_url(environment, proxy, port) &&
          add_placeholder(environment, run, plugin, path, manifest, member(proxy, "placeholder"), refusal) &&
          add_models(environment, run, plugin, path, manifest, member(proxy, "modelVariables"), refusal))) {
        cJSON_Delete(environment);
        environment = NULL;
    }
    cJSON_Delete(manifest);
    return environment;
}

/** The variables of proxy, which holds every member they need, for the front door the standard requires first. */
static cJSON *front_door_environment(const runtime_host_run *run, const cJSON *standard, const cJSON *proxy,
                                     cJSON **refusal) {
    const char *plugin = cJSON_GetStringValue(cJSON_GetArrayItem(member(standard, "plugins"), 0));
    const char *path = plugin == NULL ? NULL : located_manifest(run, plugin);
    if (plugin == NULL) {
        const char *parts[2] = {run->host_id, "'s standard declares a proxy but requires no plugin to serve it"};
        *refusal = runtime_cache_refusal(parts, 2, RUNTIME_REINSTALL_FIX);
        return NULL;
    }
    if (path == NULL) {
        *refusal = front_door_refusal(run, plugin,
                                      ", could not be located, so its application cannot be handed the address",
                                      RUNTIME_REINSTALL_FIX);
        return NULL;
    }
    return located_front_door_environment(run, proxy, plugin, path, refusal);
}

/**
 * The path of the first member the environment needs that the proxy does not hold, NULL when it holds all.
 *
 * @implNote The standard is read as JSON alone (runtime_loader_standard), so a standard install would refuse can still
 * reach a run, and a missing name would otherwise read as memory running out.
 */
static const char *missing_member(const cJSON *proxy) {
    const cJSON *placeholder = member(proxy, "placeholder");
    if (runtime_json_text(proxy, "baseUrlVariable") == NULL) {
        return "application.proxy.baseUrlVariable";
    }
    if (runtime_json_text(placeholder, "variable") == NULL) {
        return "application.proxy.placeholder.variable";
    }
    return cJSON_IsString(member(placeholder, "authorizationPrefix")) ? NULL
                                                                       : "application.proxy.placeholder.authorizationPrefix";
}

/** The proxy's variables for the front door the standard requires first, or NULL as the public function answers. */
static cJSON *proxy_environment(const runtime_host_run *run, const cJSON *standard, cJSON **refusal) {
    const cJSON *proxy = member(member(standard, "application"), "proxy");
    const char *missing = missing_member(proxy);
    if (missing != NULL) {
        const char *parts[4] = {"the standard of ", run->host_id, " declares a proxy whose ", missing};
        char *start = runtime_cache_text(parts, 4);
        const char *whole[2] = {start, " is not text"};
        *refusal = start == NULL ? NULL : runtime_cache_refusal(whole, 2, RUNTIME_REINSTALL_FIX);
        spisor_memory_release(start);
        return NULL;
    }
    return front_door_environment(run, standard, proxy, refusal);
}

cJSON *runtime_front_door_environment(const runtime_host_run *run, cJSON **refusal) {
    const cJSON *identity = member(run->started, "identity");
    const char *cache = runtime_json_text(member(run->started, "places"), "cache");
    int out_of_memory = 0;
    cJSON *standard =
        holds_front_door(run)
            ? runtime_loader_standard(cache, run->host_id, runtime_json_text(identity, "version"), &out_of_memory)
            : NULL;
    cJSON *environment;
    *refusal = NULL;
    if (out_of_memory) {
        return NULL;
    }
    environment = cJSON_IsObject(member(member(standard, "application"), "proxy"))
                      ? proxy_environment(run, standard, refusal)
                      : cJSON_CreateObject();
    cJSON_Delete(standard);
    return environment;
}
