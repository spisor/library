#include "program/environment.h"

#include "definition_support.h"
#include "environment_names.h"
#include "followed_entry.h"
#include "host_path.h"
#include "paths.h"
#include "process_environment.h"
#include "refusal_json.h"
#include "spisor/allocation.h"
#include "text_builder.h"
#include "user_home.h"

cJSON *spisor_program_own_environment(void) {
    return spisor_process_environment();
}

const char *spisor_program_variable(const cJSON *environment, const char *name) {
    return runtime_environment_text(environment, name);
}

int spisor_program_set_variable(cJSON *environment, const char *name, const char *value) {
    const cJSON *made = cJSON_AddStringToObject(environment, name, value);
    cJSON *variable = made == NULL ? NULL : environment->child;
    while (variable != NULL && variable != made) {
        cJSON *next = variable->next;
        if (spisor_environment_names_match(RUNTIME_HOST_IS_WINDOWS, variable->string, made->string)) {
            cJSON_Delete(cJSON_DetachItemViaPointer(environment, variable));
        }
        variable = next;
    }
    return made != NULL;
}

runtime_variable *spisor_program_variables(const cJSON *environment, size_t *count) {
    return runtime_variables_of_json(environment, count);
}

const char *spisor_program_user_home(const cJSON *environment) {
    return runtime_user_home_of(environment);
}

/** The variable runtime_user_home_of reads the user's folder from. */
static const char *user_variable(const cJSON *environment) {
    int has_profile = spisor_program_variable(environment, RUNTIME_USER_PROFILE_VARIABLE) != NULL;
    int has_home = spisor_program_variable(environment, RUNTIME_HOME_VARIABLE) != NULL;
    int is_profile = RUNTIME_HOST_IS_WINDOWS && (has_profile || !has_home);
    return is_profile ? RUNTIME_USER_PROFILE_VARIABLE : RUNTIME_HOME_VARIABLE;
}

/** The refusal whose message is parts, and whose fix is to set variable as end says. */
static cJSON *setting_refusal(const char *const *parts, size_t count, const char *variable, const char *end) {
    const char *fix_parts[3] = {"set ", variable, end};
    char *fix = spisor_joined_text(fix_parts, 3);
    cJSON *refusal = fix == NULL ? NULL : spisor_refusal_json(parts, count, fix);
    spisor_memory_release(fix);
    return refusal;
}

static cJSON *relative_refusal(const char *variable, const char *value, int may_be_unset) {
    const char *parts[4] = {variable, " is \"", value, "\", which is a relative path"};
    const char *end = may_be_unset ? " to an absolute path, or unset it" : " to an absolute path";
    return setting_refusal(parts, 4, variable, end);
}

static cJSON *unknown_user_refusal(const char *variable) {
    const char *parts[3] = {"the folder of your user is not known, since ", variable, " names none"};
    return setting_refusal(parts, 3, variable, " to it");
}

static cJSON *unnamed_refusal(const char *variable) {
    const char *parts[2] = {variable, " names no folder"};
    return setting_refusal(parts, 2, variable, " to an absolute path");
}

static cJSON *homeless_refusal(const cJSON *environment, const spisor_program_home_place *places, size_t count) {
    for (size_t index = 0; index < count; index++) {
        if (places[index].variable == NULL) {
            return unknown_user_refusal(user_variable(environment));
        }
    }
    return unnamed_refusal(places[0].variable);
}

/** Sets *folder to where place is, NULL when its variable is not set; 0 as spisor_program_home. */
static int find_place(const cJSON *environment, const spisor_program_home_place *place, char **folder,
                      cJSON **refusal) {
    int is_users = place->variable == NULL;
    const char *variable = is_users ? user_variable(environment) : place->variable;
    const char *value = spisor_program_variable(environment, variable);
    *folder = NULL;
    if (value == NULL || value[0] == '\0') {
        return 1;
    }
    if (!spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, value)) {
        if (!place->passes_over_relative) {
            *refusal = relative_refusal(variable, value, !is_users);
        }
        return place->passes_over_relative;
    }
    *folder = runtime_joined(value, place->below == NULL ? "." : place->below);
    return *folder != NULL;
}

/** Whether place, which lies in folder, is the home whatever comes after it. */
static int is_decided(const spisor_program_home_place *place, const char *folder, int *out_of_memory) {
    *out_of_memory = 0;
    return place->variable != NULL || spisor_is_followed_directory(folder, out_of_memory);
}

char *spisor_program_home(const cJSON *environment, const spisor_program_home_place *places, size_t count,
                          cJSON **refusal) {
    char *usual = NULL;
    *refusal = NULL;
    for (size_t index = 0; index < count; index++) {
        char *folder = NULL;
        int out_of_memory = 0;
        int is_found = find_place(environment, &places[index], &folder, refusal);
        int is_home = folder != NULL && is_decided(&places[index], folder, &out_of_memory);
        if (is_home || !is_found || out_of_memory) {
            spisor_memory_release(usual);
            if (!is_home) {
                spisor_memory_release(folder);
            }
            return is_home ? folder : NULL;
        }
        if (usual == NULL) {
            usual = folder;
        } else {
            spisor_memory_release(folder);
        }
    }
    if (usual == NULL) {
        *refusal = homeless_refusal(environment, places, count);
    }
    return usual;
}
