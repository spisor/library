#include "user_home.h"

#include "environment_names.h"
#include "paths.h"

int runtime_environment_asks_no_color(const cJSON *environment) {
    const char *value = runtime_environment_text(environment, "NO_COLOR");
    return value != NULL && value[0] != '\0';
}

const char *runtime_environment_text(const cJSON *environment, const char *name) {
    return cJSON_IsObject(environment) ? spisor_environment_variable(environment, name, RUNTIME_HOST_IS_WINDOWS)
                                       : NULL;
}

const char *runtime_user_home_of(const cJSON *environment) {
    const char *home = RUNTIME_HOST_IS_WINDOWS ? runtime_environment_text(environment, RUNTIME_USER_PROFILE_VARIABLE) : NULL;
    home = home == NULL ? runtime_environment_text(environment, RUNTIME_HOME_VARIABLE) : home;
    return home == NULL || home[0] == '\0' ? NULL : home;
}
