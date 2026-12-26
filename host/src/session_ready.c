#include "session_ready.h"

#include <string.h>

#include "own_login.h"
#include "paths.h"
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
