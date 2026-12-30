#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "host_front_door.h"
#include "allocation.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "refusal_json.h"
#include "config.h"
#include "json_service.h"
#include "loopback_port.h"
#include "node_json_file.h"
#include "pause.h"
#include "plugin_scope.h"
#include "registry.h"
#include "sendable_text.h"
#include "json_members.h"
#include "thread.h"

/** How long a taken port is waited for: a run that ends itself takes its records with it a moment before its process. */
#define PORT_LET_GO_MILLISECONDS 2000.0

#define SETTING_TARGET "setting:"
#define LOOPBACK_URL "http://127.0.0.1:"
#define NO_PORT_FIX_START "install a version of "
#define NO_PORT_FIX_END " that declares the port it listens on as port access with mode listen"
#define NO_AUTHORIZATION_FIX_END                                                                                       \
    " that names the setting holding its authorization as frontDoor.placeholderAuthorization, setting:<key>"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int is_text(const cJSON *object, const char *name, const char *expected) {
    const char *text = runtime_json_text(object, name);
    return text != NULL && strcmp(text, expected) == 0;
}

static int is_port(const cJSON *value) {
    return cJSON_IsNumber(value) && value->valuedouble >= 1 && value->valuedouble <= 65535 &&
           floor(value->valuedouble) == value->valuedouble;
}

/**
 * Whether the run's layer holds its loader's front door.
 *
 * @implNote hosts.start answers the run's identity by runtime_run_identity, the loader id alone exactly for that layer.
 */
static int holds_front_door(const runtime_host_run *run) {
    return strcmp(run->run_id, run->host_id) == 0;
}

static const char *located_manifest(const runtime_host_run *run, const char *plugin) {
    const cJSON *found;
    cJSON_ArrayForEach(found, member(run->located, "located")) {
        if (is_text(found, "id", plugin)) {
            return runtime_json_text(found, "manifest");
        }
    }
    return NULL;
}

/** The manifest's first `port` access with mode `listen`, NULL when it declares none. */
static const cJSON *listening_access(const cJSON *manifest) {
    const cJSON *access;
    cJSON_ArrayForEach(access, member(manifest, "access")) {
        if (is_text(access, "kind", "port") && is_text(access, "mode", "listen")) {
            return access;
        }
    }
    return NULL;
}

static const cJSON *listening_target(const cJSON *manifest) {
    return member(listening_access(manifest), "target");
}

/** The key a `setting:<key>` target names, NULL when target is no such text. */
static const char *setting_key(const cJSON *target) {
    const char *text = cJSON_GetStringValue(target);
    size_t length = strlen(SETTING_TARGET);
    return text != NULL && strncmp(text, SETTING_TARGET, length) == 0 && text[length] != '\0' ? text + length : NULL;
}

/** A refusal naming plugin as the loader's front door, `reason` after it; NULL when memory runs out. */
static cJSON *front_door_refusal(const runtime_host_run *run, const char *plugin, const char *reason,
                                 const char *fix) {
    const char *parts[4] = {plugin, ", the front door of ", run->host_id, reason};
    return spisor_refusal_json(parts, 4, fix);
}

/** A refusal of a front door for `reason`, whose fix is to install a version of it that `fix_end` describes. */
static cJSON *undeclared_refusal(const runtime_host_run *run, const char *plugin, const char *reason,
                                 const char *fix_end) {
    const char *fix_parts[3] = {NO_PORT_FIX_START, plugin, fix_end};
    char *fix = spisor_joined_text(fix_parts, 3);
    cJSON *refusal = fix == NULL ? NULL : front_door_refusal(run, plugin, reason, fix);
    spisor_memory_release(fix);
    return refusal;
}

static cJSON *no_port_refusal(const runtime_host_run *run, const char *plugin) {
    return undeclared_refusal(run, plugin,
                              ", declares no fixed port it listens on, so its application cannot be handed the address",
                              NO_PORT_FIX_END);
}

static cJSON *no_authorization_refusal(const runtime_host_run *run, const char *plugin) {
    return undeclared_refusal(run, plugin, ", names no setting as the one holding its authorization",
                              NO_AUTHORIZATION_FIX_END);
}

/** Sets *value to what the merged settings of the plugin at manifest hold at key, as its scope's config reads them. */
static spisor_status setting_of(const char *manifest, const char *key, cJSON **value, spisor_refusal *refusal) {
    runtime_plugin_scope *scope = NULL;
    spisor_status status = runtime_plugin_scope_open(manifest, &scope, refusal);
    if (status == SPISOR_OK) {
        runtime_config_request request = runtime_plugin_scope_request(scope);
        request.key = key;
        status = runtime_config_get_value(&request, value, refusal);
    }
    runtime_plugin_scope_release(scope);
    return status;
}

/** What is wrong with a setting holding `value`, or that could not be read for `detail`. */
static const char *setting_problem(const cJSON *value, const char *detail) {
    if (detail != NULL) {
        return " holds, which cannot be read: ";
    }
    return value == NULL ? ", which is not set" : " holds, which is no port from 1 to 65535";
}

/**
 * A refusal of a setting that holds no port: one that is not set when `value` and `detail` are NULL, one whose
 * `detail` says why it could not be read, else one holding something else.
 */
static cJSON *unusable_setting_refusal(const runtime_host_run *run, const char *plugin, const char *key,
                                       const cJSON *value, const char *detail) {
    const char *reason_parts[4] = {", listens on the port its setting ", key, setting_problem(value, detail),
                                   detail == NULL ? "" : detail};
    const char *fix_parts[4] = {"set ", key, " of ", plugin};
    char *reason = spisor_joined_text(reason_parts, 4);
    char *fix_start = spisor_joined_text(fix_parts, 4);
    const char *fix_whole[2] = {fix_start, " to a port from 1 to 65535"};
    char *fix = fix_start == NULL ? NULL : spisor_joined_text(fix_whole, 2);
    cJSON *refusal = reason == NULL || fix == NULL ? NULL : front_door_refusal(run, plugin, reason, fix);
    spisor_memory_release(fix);
    spisor_memory_release(fix_start);
    spisor_memory_release(reason);
    return refusal;
}

static cJSON *unreadable_manifest_refusal(const runtime_host_run *run, const char *plugin, const char *path) {
    const char *parts[3] = {", has a manifest at ", path, " that cannot be read as JSON"};
    char *reason = spisor_joined_text(parts, 3);
    cJSON *refusal = reason == NULL ? NULL : front_door_refusal(run, plugin, reason, RUNTIME_REINSTALL_FIX);
    spisor_memory_release(reason);
    return refusal;
}

/**
 * The port the front door `plugin`, whose readable manifest is at `path`, declares it listens on, or 0 with *refusal
 * set when it declares no fixed port or its setting holds none, or with it NULL when memory runs out.
 */
static int declared_port(const runtime_host_run *run, const char *plugin, const char *path, const cJSON *manifest,
                         cJSON **refusal) {
    const cJSON *target = listening_target(manifest);
    const char *key = setting_key(target);
    int port = 0;
    if (is_port(target)) {
        port = (int)target->valuedouble;
    } else if (key != NULL) {
        spisor_refusal refused = SPISOR_INIT(spisor_refusal);
        cJSON *value = NULL;
        spisor_status status = setting_of(path, key, &value, &refused);
        port = status == SPISOR_OK && is_port(value) ? (int)value->valuedouble : 0;
        if (port == 0 && status != SPISOR_OUT_OF_MEMORY) {
            *refusal = unusable_setting_refusal(run, plugin, key, value, status == SPISOR_OK ? NULL : refused.detail);
        }
        cJSON_Delete(value);
        spisor_refusal_release(&refused);
    } else {
        *refusal = no_port_refusal(run, plugin);
    }
    return port;
}

/** A refusal of the setting holding the authorization, whose `detail` says why it could not be read, NULL if it was. */
static cJSON *unusable_authorization_refusal(const runtime_host_run *run, const char *plugin, const char *key,
                                             const cJSON *value, const char *detail) {
    const char *problem = detail != NULL ? ", which cannot be read: "
                          : value == NULL ? ", which is not set"
                                          : ", which holds no text, or one with a space at either end or a control "
                                            "character";
    const char *reason_parts[4] = {", takes its authorization from its setting ", key, problem,
                                   detail == NULL ? "" : detail};
    const char *fix_parts[5] = {"set ", key, " of ", plugin,
                                " to a text with no space at either end and no control character"};
    char *reason = spisor_joined_text(reason_parts, 4);
    char *fix = spisor_joined_text(fix_parts, 5);
    cJSON *refusal = reason == NULL || fix == NULL ? NULL : front_door_refusal(run, plugin, reason, fix);
    spisor_memory_release(fix);
    spisor_memory_release(reason);
    return refusal;
}

/** Adds what the setting `named` by the manifest, NULL for none, holds as the authorization; 0 as runtime_front_door. */
static int add_authorization(cJSON *front_door, const runtime_host_run *run, const char *plugin, const char *path,
                             const cJSON *named, cJSON **refusal) {
    const char *key = setting_key(named);
    spisor_refusal refused = SPISOR_INIT(spisor_refusal);
    cJSON *value = NULL;
    if (named == NULL) {
        return 1;
    }
    if (key == NULL) {
        *refusal = no_authorization_refusal(run, plugin);
        return 0;
    }
    spisor_status status = setting_of(path, key, &value, &refused);
    const char *authorization = status == SPISOR_OK ? cJSON_GetStringValue(value) : NULL;
    int is_usable = authorization != NULL && runtime_is_sendable_text(authorization);
    int added = is_usable && cJSON_AddStringToObject(front_door, "authorization", authorization) != NULL &&
                cJSON_AddStringToObject(front_door, "authorizationSetting", key) != NULL;
    if (!is_usable && status != SPISOR_OUT_OF_MEMORY) {
        *refusal = unusable_authorization_refusal(run, plugin, key, value, status == SPISOR_OK ? NULL : refused.detail);
    }
    cJSON_Delete(value);
    spisor_refusal_release(&refused);
    return added;
}

static int add_address(cJSON *front_door, int port) {
    char address[sizeof LOOPBACK_URL + 8];
    snprintf(address, sizeof address, LOOPBACK_URL "%d", port);
    return cJSON_AddStringToObject(front_door, "address", address) != NULL;
}

/** What `plugin` of the readable manifest at `path` is reached by, NULL as runtime_front_door answers 0. */
static cJSON *reached_by(const runtime_host_run *run, const char *plugin, const char *path, const cJSON *manifest,
                         cJSON **refusal) {
    int port = declared_port(run, plugin, path, manifest, refusal);
    cJSON *front_door = port == 0 ? NULL : cJSON_CreateObject();
    if (front_door == NULL || !add_address(front_door, port) ||
        !add_authorization(front_door, run, plugin, path, member(member(manifest, "frontDoor"), "placeholderAuthorization"),
                           refusal)) {
        cJSON_Delete(front_door);
        return NULL;
    }
    return front_door;
}

int runtime_front_door(const runtime_host_run *run, cJSON **front_door, cJSON **refusal) {
    const char *plugin = runtime_front_door_of(run);
    const char *path = plugin == NULL ? NULL : located_manifest(run, plugin);
    int out_of_memory = 0;
    *front_door = NULL;
    *refusal = NULL;
    if (plugin == NULL) {
        return 1;
    }
    if (path == NULL) {
        *refusal = front_door_refusal(run, plugin, ", could not be located", RUNTIME_REINSTALL_FIX);
        return 0;
    }
    cJSON *manifest = runtime_read_node_json(path, &out_of_memory);
    int is_listening = listening_access(manifest) != NULL;
    if (is_listening) {
        *front_door = reached_by(run, plugin, path, manifest, refusal);
    } else if (manifest == NULL && !out_of_memory) {
        *refusal = unreadable_manifest_refusal(run, plugin, path);
    }
    cJSON_Delete(manifest);
    return manifest != NULL && (!is_listening || *front_door != NULL);
}

/** Writes port to key of the plugin at manifest, for this application alone; whether it was written. */
static spisor_status write_port(const char *manifest, const char *key, int port) {
    runtime_plugin_scope *scope = NULL;
    spisor_refusal refused = SPISOR_INIT(spisor_refusal);
    spisor_status status = runtime_plugin_scope_open(manifest, &scope, &refused);
    cJSON *value = cJSON_CreateNumber(port);
    cJSON *previous = NULL;
    int secret = 0;
    if (status == SPISOR_OK) {
        runtime_config_request request = runtime_plugin_scope_request(scope);
        request.key = key;
        request.value = value;
        request.layer = RUNTIME_SETTINGS_LAYER_APPLICATION;
        status = value == NULL ? SPISOR_OUT_OF_MEMORY : runtime_config_set_value(&request, &previous, &secret, &refused);
    }
    cJSON_Delete(previous);
    cJSON_Delete(value);
    spisor_refusal_release(&refused);
    runtime_plugin_scope_release(scope);
    return status;
}

static char *moved_notice(const cJSON *manifest, const char *plugin, int taken, int port) {
    char from[16];
    char to[16];
    const char *name = runtime_json_text(manifest, "displayName");
    snprintf(from, sizeof from, "%d", taken);
    snprintf(to, sizeof to, "%d", port);
    const char *parts[7] = {"another program uses port ", from, ", so ", name == NULL ? plugin : name,
                            " uses port ", to, " from now on"};
    return spisor_joined_text(parts, 7);
}

/** Whether port is taken for good, and not by a run that is ending. */
static int is_port_kept(int port) {
    double until = runtime_clock_milliseconds() + PORT_LET_GO_MILLISECONDS;
    int is_free = runtime_is_port_free(port);
    while (!is_free && runtime_clock_milliseconds() < until) {
        runtime_pause_milliseconds(50);
        is_free = runtime_is_port_free(port);
    }
    return !is_free;
}

/** Moves the port that key of the plugin at path holds to a free one when it is taken; 0 when memory runs out. */
static int settle_port(const char *plugin, const char *path, const char *key, const cJSON *manifest, char **notice) {
    spisor_refusal refused = SPISOR_INIT(spisor_refusal);
    cJSON *value = NULL;
    spisor_status status = setting_of(path, key, &value, &refused);
    int taken = status == SPISOR_OK && is_port(value) ? (int)value->valuedouble : 0;
    int port = taken == 0 || !is_port_kept(taken) ? 0 : runtime_free_port_after(taken);
    cJSON_Delete(value);
    spisor_refusal_release(&refused);
    status = status == SPISOR_OK && port != 0 ? write_port(path, key, port) : status;
    if (status == SPISOR_OK && port != 0) {
        *notice = moved_notice(manifest, plugin, taken, port);
        return *notice != NULL;
    }
    return status != SPISOR_OUT_OF_MEMORY;
}

const char *runtime_front_door_of(const runtime_host_run *run) {
    return holds_front_door(run) ? runtime_json_text(member(run->started, "identity"), "frontDoor") : NULL;
}

int runtime_front_door_asks_entry(const runtime_host_run *run, int *asks) {
    const char *plugin = runtime_front_door_of(run);
    const char *path = plugin == NULL ? NULL : located_manifest(run, plugin);
    int out_of_memory = 0;
    cJSON *manifest = path == NULL ? NULL : runtime_read_node_json(path, &out_of_memory);
    *asks = is_text(member(manifest, "frontDoor"), "entry", "path");
    cJSON_Delete(manifest);
    return !out_of_memory;
}

int runtime_settle_front_door_port(const runtime_host_run *run, char **notice) {
    const char *plugin = runtime_front_door_of(run);
    const char *path = plugin == NULL ? NULL : located_manifest(run, plugin);
    int out_of_memory = 0;
    cJSON *manifest = path == NULL ? NULL : runtime_read_node_json(path, &out_of_memory);
    const char *key = setting_key(listening_target(manifest));
    *notice = NULL;
    int settled = !out_of_memory && (key == NULL || settle_port(plugin, path, key, manifest, notice));
    cJSON_Delete(manifest);
    return settled;
}
