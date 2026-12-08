#include "http_access.h"

#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "cJSON.h"
#include "json_members.h"
#include "download/origin.h"
#include "spisor/definition.h"

#define SETTING_TARGET "setting:"
#define REFUSAL_DETAIL "%s may not %s %s: no network access of mode connect in its plugin.json names that origin"
#define REFUSAL_FIX                                                                                                 \
    "declare it in %s's plugin.json under access, as {\"kind\": \"network\", \"mode\": \"connect\", \"target\": " \
    "\"setting:<key>\"} with that setting holding %s, or with %s itself as the target when it is an https url"

/** The key a `setting:<key>` target names, NULL for any other target. */
static const char *setting_key(const char *target) {
    size_t length = strlen(SETTING_TARGET);
    return strncmp(target, SETTING_TARGET, length) == 0 && target[length] != '\0' ? target + length : NULL;
}

static int is_https_url(const char *url) {
    char origin[DOWNLOAD_ORIGIN_TEXT_SIZE];
    return download_origin_text(url, origin, sizeof origin) && strncmp(origin, "https://", 8) == 0;
}

/** Whether the setting `key` of the scope's plugin holds a url of `url`'s origin, as its config reads it now. */
static spisor_status setting_allows(const runtime_plugin_scope *scope, const char *key, const char *url, int *allowed) {
    runtime_config_request request = runtime_plugin_scope_request(scope);
    cJSON *value = NULL;
    spisor_status status;
    request.key = key;
    status = runtime_config_get_value(&request, &value, NULL);
    *allowed = status == SPISOR_OK && cJSON_IsString(value) && download_same_origin(value->valuestring, url);
    cJSON_Delete(value);
    return status == SPISOR_OUT_OF_MEMORY ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
}

static spisor_status target_allows(const runtime_plugin_scope *scope, const char *target, const char *url,
                                   int *allowed) {
    const char *key = setting_key(target);
    if (key != NULL) {
        return setting_allows(scope, key, url, allowed);
    }
    *allowed = is_https_url(target) && download_same_origin(target, url);
    return SPISOR_OK;
}

static int is_connect_entry(const cJSON *entry) {
    const char *kind = runtime_json_text(entry, "kind");
    const char *mode = runtime_json_text(entry, "mode");
    return kind != NULL && mode != NULL && strcmp(kind, "network") == 0 && strcmp(mode, "connect") == 0;
}

/** Whether one of the plugin's connect targets shares `url`'s origin. */
static spisor_status origin_allowed(const runtime_plugin_scope *scope, const char *url, int *allowed) {
    const cJSON *entry;
    *allowed = 0;
    cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(scope->manifest.manifest, "access")) {
        const char *target = runtime_json_text(entry, "target");
        spisor_status status;
        if (!is_connect_entry(entry) || target == NULL) {
            continue;
        }
        status = target_allows(scope, target, url, allowed);
        if (status != SPISOR_OK || *allowed) {
            return status;
        }
    }
    return SPISOR_OK;
}

/** `url`'s origin as `scheme://host:port`, or a phrase saying it has none. */
static void origin_text(const char *url, char *text, size_t capacity) {
    if (!download_origin_text(url, text, capacity)) {
        snprintf(text, capacity, "a url whose origin cannot be read");
    }
}

static spisor_status refuse_origin(const runtime_plugin_scope *scope, const char *reach, const char *url,
                                   spisor_refusal *refusal) {
    char origin[DOWNLOAD_ORIGIN_TEXT_SIZE];
    const char *plugin = scope->manifest.id;
    origin_text(url, origin, sizeof origin);
    size_t detail_size = sizeof REFUSAL_DETAIL + strlen(plugin) + strlen(reach) + strlen(origin);
    size_t fix_size = sizeof REFUSAL_FIX + strlen(plugin) + 2 * strlen(origin);
    char *detail = spisor_memory_allocate(detail_size);
    char *fix = spisor_memory_allocate(fix_size);
    spisor_status status = SPISOR_OUT_OF_MEMORY;
    if (detail != NULL && fix != NULL) {
        snprintf(detail, detail_size, REFUSAL_DETAIL, plugin, reach, origin);
        snprintf(fix, fix_size, REFUSAL_FIX, plugin, origin, origin);
        status = spisor_refuse_as(refusal, SPISOR_REFUSED, detail, fix);
    }
    spisor_memory_release(detail);
    spisor_memory_release(fix);
    return status;
}

static spisor_status check_one(const runtime_plugin_scope *scope, const char *reach, const char *url,
                               spisor_refusal *refusal) {
    int allowed = 0;
    spisor_status status = origin_allowed(scope, url, &allowed);
    if (status != SPISOR_OK || allowed) {
        return status;
    }
    return refuse_origin(scope, reach, url, refusal);
}

spisor_status runtime_http_may_reach(const runtime_plugin_scope *scope, const char *url, int *allowed) {
    return origin_allowed(scope, url, allowed);
}

spisor_status runtime_http_check_access(const runtime_plugin_scope *scope, const char *url, const char *proxy,
                                        spisor_refusal *refusal) {
    spisor_status status = check_one(scope, "reach", url, refusal);
    if (status == SPISOR_OK && proxy != NULL) {
        status = check_one(scope, "send through the proxy", proxy, refusal);
    }
    return status;
}
