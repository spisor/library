#include "own_login.h"

#include <string.h>

#include "paths.h"
#include "platform_key.h"
#include "spisor/allocation.h"
#include "spisor/json_file.h"
#include "spisor/path.h"
#include "environment_names.h"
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
    return name == NULL ? NULL : spisor_environment_variable(environment, name, RUNTIME_HOST_IS_WINDOWS);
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

/** What the file the segments name holds, the caller's to delete; NULL for none or one that cannot be read. */
static cJSON *read_joined(const char *const *segments, size_t count, int *out_of_memory) {
    char *path = spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, count);
    spisor_json_file_state state = SPISOR_JSON_FILE_UNREADABLE;
    cJSON *held = path == NULL ? NULL : spisor_read_json_file(path, &state);
    *out_of_memory |= path == NULL || state == SPISOR_JSON_FILE_OUT_OF_MEMORY;
    spisor_memory_release(path);
    return held;
}

/**
 * What the state file holds, the caller's to delete; NULL for none.
 *
 * @implNote A set directoryVariable replaces the user's home rather than adding a second place to look, as the
 * application itself reads it.
 */
static cJSON *read_state_file(const cJSON *environment, const cJSON *state_file, int *out_of_memory) {
    const char *configured = variable(environment, cJSON_GetStringValue(member(state_file, "directoryVariable")));
    const char *segments[2] = {has_text(configured) ? configured : runtime_user_home_of(environment),
                               cJSON_GetStringValue(member(state_file, "name"))};
    return segments[0] == NULL || segments[1] == NULL ? NULL : read_joined(segments, 2, out_of_memory);
}

/** What the token file holds, the caller's to delete; NULL for none. */
static cJSON *read_token_file(const cJSON *environment, const cJSON *token_file, int *out_of_memory) {
    const char *name = cJSON_GetStringValue(member(token_file, "name"));
    const cJSON *directory;
    cJSON_ArrayForEach(directory, member(token_file, "directoryVariables")) {
        const char *configured = variable(environment, cJSON_GetStringValue(directory));
        if (has_text(configured)) {
            return read_joined((const char *const[]){configured, name}, 2, out_of_memory);
        }
    }
    const char *home = runtime_user_home_of(environment);
    const char *segments[3] = {home, cJSON_GetStringValue(member(token_file, "directory")), name};
    return home == NULL ? NULL : read_joined(segments, 3, out_of_memory);
}

static int is_on_this_system(const cJSON *systems) {
    const char *key = runtime_platform_key();
    size_t length = strcspn(key, "-");
    const cJSON *system;
    cJSON_ArrayForEach(system, systems) {
        const char *name = cJSON_GetStringValue(system);
        if (name != NULL && strlen(name) == length && strncmp(name, key, length) == 0) {
            return 1;
        }
    }
    return 0;
}

static int are_all_emptied(const cJSON *login, const cJSON *names) {
    const cJSON *name;
    cJSON_ArrayForEach(name, names) {
        const char *token = cJSON_GetStringValue(member(login, cJSON_GetStringValue(name)));
        if (token == NULL || token[0] != '\0') {
            return 0;
        }
    }
    return 1;
}

/** Whether the application emptied the tokens of its account, which takes a file that says so: any doubt is a 0. */
static int has_emptied_tokens(const cJSON *environment, const cJSON *token_file, int *out_of_memory) {
    if (token_file == NULL || is_on_this_system(member(token_file, "notOn"))) {
        return 0;
    }
    cJSON *held = read_token_file(environment, token_file, out_of_memory);
    const cJSON *login = member(held, cJSON_GetStringValue(member(token_file, "member")));
    int is_emptied = cJSON_IsObject(login) && are_all_emptied(login, member(token_file, "tokens"));
    cJSON_Delete(held);
    return is_emptied;
}

/** Whether the application finds a login on disk: a key in its state file, or an account whose tokens it did not empty. */
static int has_login_on_disk(const cJSON *environment, const cJSON *own_login, int *out_of_memory) {
    const cJSON *state_file = member(own_login, "stateFile");
    cJSON *recorded = read_state_file(environment, state_file, out_of_memory);
    int has_key = is_truthy(member(recorded, cJSON_GetStringValue(member(state_file, "keyMember"))));
    int has_account = is_truthy(member(recorded, cJSON_GetStringValue(member(state_file, "member"))));
    cJSON_Delete(recorded);
    return has_key || (has_account && !has_emptied_tokens(environment, member(own_login, "tokenFile"), out_of_memory));
}

int host_has_own_login(const cJSON *environment, const cJSON *own_login, const char *placeholder_variable,
                       const char *token, int *out_of_memory) {
    return any_variable_has_text(environment, member(own_login, "variables")) ||
           is_other_token(variable(environment, placeholder_variable), token) ||
           has_login_on_disk(environment, own_login, out_of_memory);
}
