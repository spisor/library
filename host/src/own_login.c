#include "own_login.h"

#include <string.h>

#include "paths.h"
#include "spisor/allocation.h"
#include "spisor/json_file.h"
#include "spisor/path.h"
#include "user_home.h"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int is_space(char character) {
    return character == ' ' || (character >= '\t' && character <= '\r');
}

static int has_text(const char *value) {
    for (; value != NULL && *value != '\0'; value++) {
        if (!is_space(*value)) {
            return 1;
        }
    }
    return 0;
}

static const char *variable(const cJSON *environment, const char *name) {
    return name == NULL ? NULL : runtime_environment_variable(environment, name, RUNTIME_HOST_IS_WINDOWS);
}

static int any_variable_has_text(const cJSON *environment, const cJSON *names) {
    const cJSON *name;
    cJSON_ArrayForEach(name, names) {
        if (has_text(variable(environment, cJSON_GetStringValue(name)))) {
            return 1;
        }
    }
    return 0;
}

/** Whether value, trimmed of space, holds text other than token. */
static int is_other_token(const char *value, const char *token) {
    size_t length;
    if (!has_text(value)) {
        return 0;
    }
    while (is_space(*value)) {
        value++;
    }
    length = strlen(value);
    while (length > 0 && is_space(value[length - 1])) {
        length--;
    }
    return token == NULL || length != strlen(token) || strncmp(value, token, length) != 0;
}

static int is_truthy(const cJSON *value) {
    if (value == NULL || cJSON_IsNull(value) || cJSON_IsFalse(value)) {
        return 0;
    }
    if (cJSON_IsNumber(value)) {
        return value->valuedouble != 0 && value->valuedouble == value->valuedouble;
    }
    return !cJSON_IsString(value) || value->valuestring[0] != '\0';
}

/**
 * Whether the state file records an account.
 *
 * @implNote A set directoryVariable replaces the user's home rather than adding a second place to look, as the
 * application itself reads it.
 */
static int has_account_on_disk(const cJSON *environment, const cJSON *state_file, int *out_of_memory) {
    const char *configured = variable(environment, cJSON_GetStringValue(member(state_file, "directoryVariable")));
    const char *directory = has_text(configured) ? configured : runtime_user_home_of(environment);
    const char *name = cJSON_GetStringValue(member(state_file, "name"));
    const char *member_name = cJSON_GetStringValue(member(state_file, "member"));
    if (directory == NULL || name == NULL || member_name == NULL) {
        return 0;
    }
    const char *segments[2] = {directory, name};
    char *path = spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, 2);
    spisor_json_file_state state = SPISOR_JSON_FILE_UNREADABLE;
    cJSON *recorded = path == NULL ? NULL : spisor_read_json_file(path, &state);
    int signed_in = recorded != NULL && is_truthy(member(recorded, member_name));
    *out_of_memory |= path == NULL || state == SPISOR_JSON_FILE_OUT_OF_MEMORY;
    cJSON_Delete(recorded);
    spisor_memory_release(path);
    return signed_in;
}

int host_has_own_login(const cJSON *environment, const cJSON *own_login, const char *placeholder_variable,
                       const char *token, int *out_of_memory) {
    return any_variable_has_text(environment, member(own_login, "variables")) ||
           is_other_token(variable(environment, placeholder_variable), token) ||
           has_account_on_disk(environment, member(own_login, "stateFile"), out_of_memory);
}
