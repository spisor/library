#include "http_access.h"

#include <stdio.h>
#include <string.h>

#include "access_setting.h"
#include "allocation.h"
#include "cJSON.h"
#include "json_members.h"
#include "network_entry.h"
#include "text_append.h"
#include "url_fault.h"
#include "download/origin.h"
#include "spisor/definition.h"

#define ANY_TARGET "any"
#define METADATA_DETAIL "%s may not %s %s: that is an address " RUNTIME_METADATA_REASON
#define METADATA_FIX "name the server itself, not this address"
#define PRIVATE_FIX                                                                                                 \
    "for %s, list %s yourself in a setting its plugin.json names as a network access of mode connect: other devices "  \
    "in your network can read what is sent there, so a default or a target the plugin.json gives does not count"
#define REFUSAL_DETAIL "%s may not %s %s: no network access of mode connect in its plugin.json names that origin%s"
#define REFUSAL_FIX                                                                                                 \
    "declare it in %s's plugin.json under access, as {\"kind\": \"network\", \"mode\": \"connect\", \"target\": " \
    "\"setting:<key>\"} with that setting holding %s, and with a \"member\" when the setting is a list of records "    \
    "holding it there, or with %s itself as the target"

#define PAST_ASCII_FIX "if %s is the server a setting names, write its host there in that form; otherwise "

/**
 * What a url is checked for, and by which entries: those of `mode`. `fault_of` judges what a setting holds and
 * `takes_literal` a target the manifest writes out, which may be `any` when `takes_any`.
 */
typedef struct access_purpose {
    const char *mode;
    const char *(*fault_of)(const char *url);
    int (*takes_literal)(const char *url);
    int takes_any;
} access_purpose;

static const access_purpose REACHING = {RUNTIME_CONNECT_MODE, runtime_fault_of_url, download_may_request, 0};
static const access_purpose SENDING_THROUGH = {RUNTIME_CONNECT_MODE, runtime_fault_of_proxy, download_may_request, 0};
static const access_purpose ROUTING_THROUGH = {RUNTIME_PROXY_MODE, runtime_fault_of_proxy, runtime_is_http_url, 1};

/** The setting a network entry names, its `key` NULL when its target is a literal one or none. */
static runtime_access_setting setting_of(const cJSON *entry, const access_purpose *purpose) {
    runtime_access_setting setting;
    setting.key = runtime_entry_setting(entry);
    setting.member = runtime_json_text(entry, "member");
    setting.fault_of = purpose->fault_of;
    setting.is_reached = purpose == &REACHING;
    return setting;
}

static int literal_allows(const access_purpose *purpose, const char *target, const char *url) {
    if (purpose->takes_any && strcmp(target, ANY_TARGET) == 0) {
        return 1;
    }
    return purpose->takes_literal(target) && download_same_origin(target, url);
}

static spisor_status entry_allows(const runtime_plugin_scope *scope, const access_purpose *purpose,
                                  const cJSON *entry, const char *url, int *allowed) {
    const char *target = runtime_json_text(entry, "target");
    runtime_access_setting setting = setting_of(entry, purpose);
    if (setting.key != NULL) {
        return runtime_access_setting_allows(scope, &setting, url, allowed);
    }
    *allowed = target != NULL && literal_allows(purpose, target, url);
    return SPISOR_OK;
}

/** Whether one of the plugin's network targets for `purpose` shares `url`'s origin. */
static spisor_status origin_allowed(const runtime_plugin_scope *scope, const access_purpose *purpose, const char *url,
                                    int *allowed) {
    const cJSON *entry;
    *allowed = 0;
    cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(scope->manifest.manifest, "access")) {
        spisor_status status;
        if (!runtime_is_network_entry(entry, purpose->mode)) {
            continue;
        }
        status = entry_allows(scope, purpose, entry, url, allowed);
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

/** Tells what of the settings the plugin's entries for `purpose` name is left out, as it stands now. */
static spisor_status find_left_out(const runtime_plugin_scope *scope, const access_purpose *purpose,
                                   runtime_left_out *left_out) {
    const cJSON *entry;
    runtime_left_out_start(left_out);
    cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(scope->manifest.manifest, "access")) {
        runtime_access_setting setting = setting_of(entry, purpose);
        if (runtime_is_network_entry(entry, purpose->mode) && setting.key != NULL &&
            runtime_left_out_add(left_out, scope, &setting) != SPISOR_OK) {
            return SPISOR_OUT_OF_MEMORY;
        }
    }
    return SPISOR_OK;
}

static int write_detail(char **detail, const char *url, const char *plugin, const char *reach, const char *origin,
                        const char *omitted) {
    if (download_is_metadata_url(url)) {
        return runtime_append_text(detail, METADATA_DETAIL, plugin, reach, origin);
    }
    return runtime_append_text(detail, REFUSAL_DETAIL, plugin, reach, origin, omitted);
}

static int write_fix(char **fix, const access_purpose *purpose, const char *url, const char *plugin,
                     const char *origin, const runtime_left_out *left_out) {
    if (download_is_metadata_url(url)) {
        return runtime_append_text(fix, METADATA_FIX);
    }
    if (purpose == &REACHING && download_travels_in_clear(url)) {
        return runtime_append_text(fix, PRIVATE_FIX, plugin, origin);
    }
    return (!left_out->has_host_past_ascii || runtime_append_text(fix, PAST_ASCII_FIX, origin)) &&
           runtime_append_text(fix, REFUSAL_FIX, plugin, origin, origin);
}

static spisor_status refuse_origin(const runtime_plugin_scope *scope, const access_purpose *purpose, const char *reach,
                                   const char *url, spisor_refusal *refusal) {
    char origin[DOWNLOAD_ORIGIN_TEXT_SIZE];
    runtime_left_out left_out;
    if (find_left_out(scope, purpose, &left_out) != SPISOR_OK) {
        return SPISOR_OUT_OF_MEMORY;
    }
    const char *omitted = runtime_left_out_text(&left_out);
    const char *plugin = scope->manifest.id;
    origin_text(url, origin, sizeof origin);
    char *detail = NULL;
    char *fix = NULL;
    int written = write_detail(&detail, url, plugin, reach, origin, omitted) &&
                  write_fix(&fix, purpose, url, plugin, origin, &left_out);
    spisor_status status = written ? spisor_refuse_as(refusal, SPISOR_REFUSED, detail, fix) : SPISOR_OUT_OF_MEMORY;
    spisor_memory_release(detail);
    spisor_memory_release(fix);
    return status;
}

static spisor_status check_one(const runtime_plugin_scope *scope, const access_purpose *purpose, const char *reach,
                               const char *url, spisor_refusal *refusal) {
    int allowed = 0;
    spisor_status status = origin_allowed(scope, purpose, url, &allowed);
    if (status != SPISOR_OK || allowed) {
        return status;
    }
    return refuse_origin(scope, purpose, reach, url, refusal);
}

spisor_status runtime_http_may_reach(const runtime_plugin_scope *scope, const char *url, int *allowed) {
    return origin_allowed(scope, &REACHING, url, allowed);
}

spisor_status runtime_http_check_access(const runtime_plugin_scope *scope, const char *url, const char *proxy,
                                        spisor_refusal *refusal) {
    spisor_status status = check_one(scope, &REACHING, "reach", url, refusal);
    if (status == SPISOR_OK && proxy != NULL) {
        status = check_one(scope, &SENDING_THROUGH, "send through the proxy", proxy, refusal);
    }
    return status;
}

spisor_status runtime_http_may_route_through(const runtime_plugin_scope *scope, const char *proxy, int *allowed) {
    return origin_allowed(scope, &ROUTING_THROUGH, proxy, allowed);
}

int runtime_http_may_route(const runtime_plugin_scope *scope) {
    const cJSON *entry;
    cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(scope->manifest.manifest, "access")) {
        const char *target = runtime_json_text(entry, "target");
        if (runtime_is_network_entry(entry, RUNTIME_ROUTE_MODE) && target != NULL && strcmp(target, ANY_TARGET) == 0) {
            return 1;
        }
    }
    return 0;
}
