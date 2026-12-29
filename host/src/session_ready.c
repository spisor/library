#include "session_ready.h"

#include <string.h>

#include "allocation.h"
#include "json_members.h"
#include "own_login.h"
#include "paths.h"
#include "refusal_json.h"
#include "sendable_text.h"
#include "environment_names.h"

static int is_same_name(const char *left, const char *right) {
    return spisor_environment_names_match(RUNTIME_HOST_IS_WINDOWS, left, right);
}

static void remove_name(cJSON *environment, const char *name) {
    cJSON *variable = environment->child;
    while (variable != NULL) {
        cJSON *next = variable->next;
        if (is_same_name(variable->string, name)) {
            cJSON_DeleteItemFromObjectCaseSensitive(environment, variable->string);
        }
        variable = next;
    }
}

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

/** The token after prefix in the authorization, NULL when it does not begin with prefix or nothing follows. */
static const char *token_of(const cJSON *front_door, const char *prefix) {
    const char *authorization = runtime_json_text(front_door, "authorization");
    size_t length = prefix == NULL ? 0 : strlen(prefix);
    return authorization != NULL && prefix != NULL && strncmp(authorization, prefix, length) == 0 &&
                   runtime_is_sendable_text(authorization + length)
               ? authorization + length
               : NULL;
}

static cJSON *no_token_refusal(const cJSON *registration, const char *setting, const char *prefix) {
    const char *plugin = runtime_json_text(registration, "frontDoor");
    const char *parts[5] = {plugin == NULL ? "the front door" : plugin, " accepts no authorization that begins with \"",
                            prefix == NULL ? "" : prefix, "\" and names a token after it, so its application cannot be ",
                            "handed one"};
    const char *fix_parts[7] = {"set ", setting == NULL ? "the authorization" : setting, setting == NULL ? " that " : " of ",
                                plugin == NULL ? "the front door" : plugin, setting == NULL ? " accepts to \"" : " to \"",
                                prefix == NULL ? "" : prefix, "\" followed by a token"};
    char *fix = spisor_joined_text(fix_parts, 7);
    cJSON *refusal = fix == NULL ? NULL : spisor_refusal_json(parts, 5, fix);
    spisor_memory_release(fix);
    return refusal;
}

cJSON *host_front_door_variables(const cJSON *front_door, const cJSON *registration, const cJSON *standard,
                                 cJSON **refusal) {
    const cJSON *proxy = member(member(standard, "application"), "proxy");
    const cJSON *placeholder = member(proxy, "placeholder");
    const char *address = runtime_json_text(front_door, "address");
    const char *prefix = runtime_json_text(placeholder, "authorizationPrefix");
    const char *token = token_of(front_door, prefix);
    *refusal = NULL;
    if (!cJSON_IsObject(proxy) || address == NULL) {
        return cJSON_CreateObject();
    }
    if (token == NULL) {
        *refusal = no_token_refusal(registration, runtime_json_text(front_door, "authorizationSetting"), prefix);
        return NULL;
    }
    cJSON *variables = cJSON_CreateObject();
    if (variables == NULL ||
        cJSON_AddStringToObject(variables, runtime_json_text(proxy, "baseUrlVariable"), address) == NULL ||
        cJSON_AddStringToObject(variables, runtime_json_text(placeholder, "variable"), token) == NULL) {
        cJSON_Delete(variables);
        return NULL;
    }
    return variables;
}

cJSON *host_application_environment(const cJSON *base, const cJSON *published, const cJSON *models,
                                    const cJSON *standard) {
    const cJSON *proxy = member(member(standard, "application"), "proxy");
    const char *placeholder = cJSON_GetStringValue(member(member(proxy, "placeholder"), "variable"));
    const char *token = placeholder == NULL ? NULL : cJSON_GetStringValue(member(published, placeholder));
    int out_of_memory = 0;
    int own_login =
        token != NULL && host_has_own_login(base, member(proxy, "ownLogin"), placeholder, token, &out_of_memory);
    cJSON *handed = out_of_memory ? NULL : cJSON_Duplicate(published, 1);
    cJSON *merged;
    if (handed != NULL && own_login) {
        cJSON_DeleteItemFromObjectCaseSensitive(handed, placeholder);
    }
    merged = handed == NULL ? NULL : host_overlay_environment(base, handed);
    cJSON_Delete(handed);
    handed = merged;
    merged = handed == NULL ? NULL : host_overlay_environment(handed, models);
    cJSON_Delete(handed);
    return merged;
}

int host_is_handed_placeholder(const cJSON *environment, const cJSON *published, const cJSON *standard) {
    const char *name = cJSON_GetStringValue(
        member(member(member(member(standard, "application"), "proxy"), "placeholder"), "variable"));
    const char *token = name == NULL ? NULL : cJSON_GetStringValue(member(published, name));
    const char *handed = name == NULL ? NULL : spisor_environment_variable(environment, name, RUNTIME_HOST_IS_WINDOWS);
    return token != NULL && handed != NULL && strcmp(token, handed) == 0;
}

cJSON *host_overlay_environment(const cJSON *base, const cJSON *published) {
    cJSON *merged = cJSON_Duplicate(base, 1);
    for (const cJSON *variable = published == NULL ? NULL : published->child; merged != NULL && variable != NULL;
         variable = variable->next) {
        remove_name(merged, variable->string);
        if (!cJSON_IsString(variable) || !cJSON_AddItemToObject(merged, variable->string, cJSON_Duplicate(variable, 1))) {
            cJSON_Delete(merged);
            merged = NULL;
        }
    }
    return merged;
}
