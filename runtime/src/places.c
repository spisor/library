#include "places.h"
#include "allocation.h"

#include <stdlib.h>
#include <string.h>

#include "json_service.h"
#include "paths.h"
#include "cJSON.h"
#include "spisor/path.h"
#include "user_home.h"
#include "text_copy.h"

static const char *usable_override(const cJSON *environment, const char *name, int windows) {
    const char *value = runtime_environment_variable(environment, name, windows);
    if (value == NULL || value[0] == '\0') {
        return NULL;
    }
    return spisor_path_is_absolute(windows, value) ? value : NULL;
}

static char *join_two(int windows, const char *base, const char *name) {
    const char *segments[2] = {base, name};
    return spisor_path_join(windows, segments, 2);
}

static char *join_three(int windows, const char *base, const char *middle, const char *name) {
    const char *segments[3] = {base, middle, name};
    return spisor_path_join(windows, segments, 3);
}

static char *override_or(const char *override, char *fallback) {
    if (override == NULL) {
        return fallback;
    }
    spisor_memory_release(fallback);
    return spisor_copy_text(override);
}

static char *linux_state(const char *user_home, const cJSON *environment) {
    const char *base = usable_override(environment, "XDG_STATE_HOME", 0);
    return base != NULL ? join_two(0, base, "spisor") : join_three(0, user_home, ".local/state", "spisor");
}

static char *linux_cache(const char *user_home, const cJSON *environment) {
    const char *base = usable_override(environment, "XDG_CACHE_HOME", 0);
    return base != NULL ? join_two(0, base, "spisor") : join_three(0, user_home, ".cache", "spisor");
}

static int resolve_defaults(int windows, int macos, const char *user_home, const cJSON *environment,
                            runtime_places *places) {
    if (windows) {
        const char *local_app_data = usable_override(environment, "LOCALAPPDATA", 1);
        int needs_default = usable_override(environment, RUNTIME_STATE_VARIABLE, 1) == NULL ||
                            usable_override(environment, RUNTIME_CACHE_VARIABLE, 1) == NULL;
        if (local_app_data == NULL && needs_default) {
            return RUNTIME_PLACES_NO_LOCAL_APP_DATA;
        }
        if (local_app_data != NULL) {
            places->state = join_two(1, local_app_data, "spisor");
            places->cache = join_three(1, local_app_data, "spisor", "cache");
        }
    } else if (macos) {
        places->state = join_three(0, user_home, "Library/Application Support", "spisor");
        places->cache = join_three(0, user_home, "Library/Caches", "spisor");
    } else {
        places->state = linux_state(user_home, environment);
        places->cache = linux_cache(user_home, environment);
    }
    places->portable = join_two(windows, user_home, ".spisor");
    return RUNTIME_PLACES_OK;
}

const char *runtime_path_entries_of(int windows, const cJSON *environment) {
    return usable_override(environment, RUNTIME_PATH_ENTRIES_VARIABLE, windows);
}

static int place_path_entries(int windows, const cJSON *environment, runtime_places *places) {
    const char *path_entries = runtime_path_entries_of(windows, environment);
    places->path_entries = path_entries == NULL ? NULL : spisor_copy_text(path_entries);
    return path_entries == NULL || places->path_entries != NULL;
}

static void apply_overrides(int windows, const cJSON *environment, runtime_places *places) {
    places->portable = override_or(usable_override(environment, RUNTIME_PORTABLE_VARIABLE, windows), places->portable);
    places->state = override_or(usable_override(environment, RUNTIME_STATE_VARIABLE, windows), places->state);
    places->cache = override_or(usable_override(environment, RUNTIME_CACHE_VARIABLE, windows), places->cache);
}

static int place_secrets_file(int windows, const cJSON *environment, runtime_places *places) {
    const char *secrets_directory = usable_override(environment, RUNTIME_SECRETS_VARIABLE, windows);
    places->force_file_store = secrets_directory != NULL;
    places->secrets_file =
        join_two(windows, secrets_directory != NULL ? secrets_directory : places->state, "secrets.json");
    return places->secrets_file != NULL;
}

void runtime_free_places(runtime_places *places) {
    spisor_memory_release(places->portable);
    spisor_memory_release(places->state);
    spisor_memory_release(places->cache);
    spisor_memory_release(places->secrets_file);
    spisor_memory_release(places->path_entries);
    memset(places, 0, sizeof(*places));
}

int runtime_resolve_places(int windows, int macos, const char *user_home, const cJSON *environment,
                           runtime_places *places) {
    memset(places, 0, sizeof(*places));
    int status = resolve_defaults(windows, macos, user_home, environment, places);
    if (status == RUNTIME_PLACES_OK) {
        apply_overrides(windows, environment, places);
        int complete = places->portable && places->state && places->cache &&
                       place_secrets_file(windows, environment, places) &&
                       place_path_entries(windows, environment, places);
        status = complete ? RUNTIME_PLACES_OK : RUNTIME_PLACES_OUT_OF_MEMORY;
    }
    if (status != RUNTIME_PLACES_OK) {
        runtime_free_places(places);
    }
    return status;
}

static int add_place(cJSON *result, const char *name, const char *path) {
    return cJSON_AddStringToObject(result, name, path) != NULL;
}

static cJSON *places_to_json(const char *home, const runtime_places *places) {
    cJSON *result = cJSON_CreateObject();
    int complete = result != NULL && add_place(result, "home", home) && add_place(result, "portable", places->portable) &&
                   add_place(result, "state", places->state) && add_place(result, "cache", places->cache) &&
                   add_place(result, "secretsFile", places->secrets_file) &&
                   cJSON_AddBoolToObject(result, "forceFileStore", places->force_file_store) != NULL &&
                   (places->path_entries == NULL ? cJSON_AddNullToObject(result, "pathEntries") != NULL
                                                 : add_place(result, "pathEntries", places->path_entries));
    if (!complete) {
        cJSON_Delete(result);
        return NULL;
    }
    return result;
}

static cJSON *places_or_refusal(const char *home, const cJSON *environment, cJSON **refusal) {
    runtime_places places;
    int status = runtime_resolve_places(RUNTIME_HOST_IS_WINDOWS, RUNTIME_HOST_IS_MACOS, home, environment, &places);
    if (status == RUNTIME_PLACES_NO_LOCAL_APP_DATA) {
        *refusal = runtime_refusal(RUNTIME_NO_LOCAL_APP_DATA_MESSAGE, RUNTIME_NO_LOCAL_APP_DATA_FIX);
        return NULL;
    }
    if (status != RUNTIME_PLACES_OK) {
        return NULL;
    }
    cJSON *result = places_to_json(home, &places);
    runtime_free_places(&places);
    return result;
}

cJSON *runtime_places_of_environment(const cJSON *environment, cJSON **refusal) {
    const char *home = runtime_user_home_of(environment);
    if (home == NULL) {
        *refusal = runtime_refusal(RUNTIME_NO_USER_HOME_MESSAGE, RUNTIME_NO_USER_HOME_FIX);
        return NULL;
    }
    if (!runtime_is_usable_home(home)) {
        *refusal = runtime_refusal(RUNTIME_UNUSABLE_HOME_MESSAGE, RUNTIME_UNUSABLE_HOME_FIX);
        return NULL;
    }
    return places_or_refusal(home, environment, refusal);
}
