#include "http_access.h"

#include <stdio.h>
#include <string.h>

#include "access_setting.h"
#include "allocation.h"
#include "cJSON.h"
#include "json_members.h"
#include "download/origin.h"
#include "spisor/definition.h"

#define SETTING_TARGET "setting:"
#define ANY_TARGET "any"
#define CONNECT_MODE "connect"
#define PROXY_MODE "proxy"
#define ROUTE_MODE "route"
#define CONNECT_FAULT "neither an https url nor plain http to localhost, 127.0.0.1 or [::1]"
#define PROXY_FAULT "no http url"
#define REFUSAL_DETAIL "%s may not %s %s: no network access of mode connect in its plugin.json names that origin%s"
#define REFUSAL_FIX                                                                                                 \
    "declare it in %s's plugin.json under access, as {\"kind\": \"network\", \"mode\": \"connect\", \"target\": " \
    "\"setting:<key>\"} with that setting holding %s, and with a \"member\" when the setting is a list of records "    \
    "holding it there, or with %s itself as the target"

/** The key a `setting:<key>` target names, NULL for any other target. */
static const char *setting_key(const char *target) {
    size_t length = strlen(SETTING_TARGET);
    return strncmp(target, SETTING_TARGET, length) == 0 && target[length] != '\0' ? target + length : NULL;
}

/**
 * Whether `url` is a plain http url.
 *
 * @implNote intisy/download tunnels only through an `http://host:port` proxy, so a proxy target of any other scheme
 * could never carry a request and allows nothing.
 */
static int is_http_url(const char *url) {
    char origin[DOWNLOAD_ORIGIN_TEXT_SIZE];
    return download_origin_text(url, origin, sizeof origin) && strncmp(origin, "http://", 7) == 0;
}

/** The setting a network entry of `mode` names, its `key` NULL when its target is a literal one or none. */
static runtime_access_setting setting_of(const cJSON *entry, const char *mode) {
    const char *target = runtime_json_text(entry, "target");
    int is_proxy = strcmp(mode, PROXY_MODE) == 0;
    runtime_access_setting setting;
    setting.key = target == NULL ? NULL : setting_key(target);
    setting.member = runtime_json_text(entry, "member");
    setting.is_usable = is_proxy ? is_http_url : download_may_request;
    setting.fault = is_proxy ? PROXY_FAULT : CONNECT_FAULT;
    return setting;
}

/** Whether a literal target of `mode` allows `url`: a url the mode can use, or `any` for a proxy. */
static int literal_allows(const char *mode, const char *target, const char *url) {
    int is_proxy = strcmp(mode, PROXY_MODE) == 0;
    if (is_proxy && strcmp(target, ANY_TARGET) == 0) {
        return 1;
    }
    return (is_proxy ? is_http_url(target) : download_may_request(target)) && download_same_origin(target, url);
}

static spisor_status entry_allows(const runtime_plugin_scope *scope, const char *mode, const cJSON *entry,
                                  const char *url, int *allowed) {
    const char *target = runtime_json_text(entry, "target");
    runtime_access_setting setting = setting_of(entry, mode);
    if (setting.key != NULL) {
        return runtime_access_setting_allows(scope, &setting, url, allowed);
    }
    *allowed = target != NULL && literal_allows(mode, target, url);
    return SPISOR_OK;
}

static int is_network_entry(const cJSON *entry, const char *mode) {
    const char *kind = runtime_json_text(entry, "kind");
    const char *entry_mode = runtime_json_text(entry, "mode");
    return kind != NULL && entry_mode != NULL && strcmp(kind, "network") == 0 && strcmp(entry_mode, mode) == 0;
}

/** Whether one of the plugin's network targets of `mode` shares `url`'s origin. */
static spisor_status origin_allowed(const runtime_plugin_scope *scope, const char *mode, const char *url,
                                    int *allowed) {
    const cJSON *entry;
    *allowed = 0;
    cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(scope->manifest.manifest, "access")) {
        spisor_status status;
        if (!is_network_entry(entry, mode)) {
            continue;
        }
        status = entry_allows(scope, mode, entry, url, allowed);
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

/** Tells what of the settings the plugin's connect entries name is left out, as it stands now. */
static spisor_status find_left_out(const runtime_plugin_scope *scope, runtime_left_out *left_out) {
    const cJSON *entry;
    runtime_left_out_start(left_out);
    cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(scope->manifest.manifest, "access")) {
        runtime_access_setting setting = setting_of(entry, CONNECT_MODE);
        if (is_network_entry(entry, CONNECT_MODE) && setting.key != NULL &&
            runtime_left_out_add(left_out, scope, &setting) != SPISOR_OK) {
            return SPISOR_OUT_OF_MEMORY;
        }
    }
    return SPISOR_OK;
}

static spisor_status refuse_origin(const runtime_plugin_scope *scope, const char *reach, const char *url,
                                   spisor_refusal *refusal) {
    char origin[DOWNLOAD_ORIGIN_TEXT_SIZE];
    runtime_left_out left_out;
    if (find_left_out(scope, &left_out) != SPISOR_OK) {
        return SPISOR_OUT_OF_MEMORY;
    }
    const char *omitted = runtime_left_out_text(&left_out);
    const char *plugin = scope->manifest.id;
    origin_text(url, origin, sizeof origin);
    size_t detail_size = sizeof REFUSAL_DETAIL + strlen(plugin) + strlen(reach) + strlen(origin) + strlen(omitted);
    size_t fix_size = sizeof REFUSAL_FIX + strlen(plugin) + 2 * strlen(origin);
    char *detail = spisor_memory_allocate(detail_size);
    char *fix = spisor_memory_allocate(fix_size);
    spisor_status status = SPISOR_OUT_OF_MEMORY;
    if (detail != NULL && fix != NULL) {
        snprintf(detail, detail_size, REFUSAL_DETAIL, plugin, reach, origin, omitted);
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
    spisor_status status = origin_allowed(scope, CONNECT_MODE, url, &allowed);
    if (status != SPISOR_OK || allowed) {
        return status;
    }
    return refuse_origin(scope, reach, url, refusal);
}

spisor_status runtime_http_may_reach(const runtime_plugin_scope *scope, const char *url, int *allowed) {
    return origin_allowed(scope, CONNECT_MODE, url, allowed);
}

spisor_status runtime_http_check_access(const runtime_plugin_scope *scope, const char *url, const char *proxy,
                                        spisor_refusal *refusal) {
    spisor_status status = check_one(scope, "reach", url, refusal);
    if (status == SPISOR_OK && proxy != NULL) {
        status = check_one(scope, "send through the proxy", proxy, refusal);
    }
    return status;
}

spisor_status runtime_http_may_route_through(const runtime_plugin_scope *scope, const char *proxy, int *allowed) {
    return origin_allowed(scope, PROXY_MODE, proxy, allowed);
}

int runtime_http_may_route(const runtime_plugin_scope *scope) {
    const cJSON *entry;
    cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(scope->manifest.manifest, "access")) {
        const char *target = runtime_json_text(entry, "target");
        if (is_network_entry(entry, ROUTE_MODE) && target != NULL && strcmp(target, ANY_TARGET) == 0) {
            return 1;
        }
    }
    return 0;
}
