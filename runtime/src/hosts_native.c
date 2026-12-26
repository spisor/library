#include "hosts_native.h"

#include <string.h>

#include "active_set.h"
#include "allocation.h"
#include "boot_stub.h"
#include "change_kinds.h"
#include "host_path.h"
#include "host_plugins.h"
#include "install_report.h"
#include "install_run.h"
#include "install_support.h"
#include "json_members.h"
#include "json_service.h"
#include "native_host.h"
#include "overtaken_commands.h"
#include "places.h"
#include "platform_key.h"
#include "registry.h"
#include "refusal_json.h"
#include "spisor/file.h"
#include "unfinished.h"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

/** A native host on its way into the record: the places, the set in use and its host.json, all owned here. */
typedef struct native_registration {
    const runtime_hosts_registration_request *request;
    const char *id;
    const char *version;
    cJSON *places;
    cJSON *set;
    cJSON *manifest;
} native_registration;

static void release(native_registration *native) {
    cJSON_Delete(native->manifest);
    cJSON_Delete(native->set);
    cJSON_Delete(native->places);
}

/** The cache beside the state place of the request, as its environment names both; NULL when it names another. */
static const char *cache_of(const native_registration *native) {
    const char *state = runtime_json_text(native->places, "state");
    int is_same = state != NULL && runtime_change_paths_equal(state, native->request->state);
    return is_same ? runtime_json_text(native->places, "cache") : NULL;
}

/** Whether the set in use holds the host and it is a native one; 0 with *out_of_memory set when memory runs out. */
static int is_native_in_use(native_registration *native, int *out_of_memory) {
    cJSON *unresolved = NULL;
    native->places = runtime_places_of_environment(native->request->environment, &unresolved);
    *out_of_memory = native->places == NULL && unresolved == NULL;
    cJSON_Delete(unresolved);
    const char *cache = *out_of_memory ? NULL : cache_of(native);
    native->set = cache == NULL ? NULL : runtime_read_active_set(cache, out_of_memory);
    const char *active = native->id == NULL ? NULL : runtime_active_version(native->set, native->id);
    return active != NULL && !*out_of_memory &&
           runtime_is_native_host_installed(cache, native->id, active, out_of_memory);
}

static int is_version_in_use(const native_registration *native, cJSON **refusal) {
    if (native->version != NULL && strcmp(runtime_active_version(native->set, native->id), native->version) == 0) {
        return 1;
    }
    *refusal = runtime_refusal("an update replaced the installed versions while this start began", "start it again");
    return 0;
}

/** Adds the launcher the spisor-host in use carries, where there is one, since no other bundle holds it. */
static int add_launcher(const native_registration *native, cJSON *command) {
    const char *version = runtime_active_version(native->set, RUNTIME_ECOSYSTEM_HOST_ID);
    const char *segments[6] = {runtime_json_text(native->places, "cache"), "bundles", RUNTIME_ECOSYSTEM_HOST_ID,
                               version, runtime_platform_key(), "runtime-launcher.exe"};
    char *launcher = version == NULL ? NULL : runtime_joined_segments(segments, 6);
    spisor_file_presence presence = launcher == NULL ? SPISOR_FILE_MISSING : spisor_probe_file(launcher);
    int added = (version == NULL || launcher != NULL) && presence != SPISOR_FILE_OUT_OF_MEMORY &&
                (presence != SPISOR_FILE_PRESENT || cJSON_AddStringToObject(command, "launcher", launcher) != NULL);
    spisor_memory_release(launcher);
    return added;
}

static cJSON *command_of(const native_registration *native, const char *name) {
    char *boot = runtime_boot_stub_path(runtime_json_text(native->places, "cache"));
    int is_approved = runtime_install_holds(runtime_unfinished_approvals(native->set), name);
    cJSON *command = boot == NULL ? NULL : cJSON_CreateObject();
    cJSON *arguments = command == NULL ? NULL : cJSON_AddArrayToObject(command, "arguments");
    int built = arguments != NULL && cJSON_AddStringToObject(command, "name", name) != NULL &&
                cJSON_AddStringToObject(command, "target", boot) != NULL &&
                runtime_install_add_text(arguments, native->id) && runtime_install_add_text(arguments, "open") &&
                cJSON_AddBoolToObject(command, "takeOver", is_approved) != NULL && add_launcher(native, command);
    spisor_memory_release(boot);
    if (!built) {
        cJSON_Delete(command);
        return NULL;
    }
    return command;
}

static int add_commands(const native_registration *native, cJSON *identity) {
    cJSON *commands = cJSON_AddArrayToObject(identity, "commands");
    int added = commands != NULL;
    const cJSON *name;
    cJSON_ArrayForEach(name, member(native->manifest, "commands")) {
        cJSON *command = added ? command_of(native, name->valuestring) : NULL;
        if (command == NULL || !cJSON_AddItemToArray(commands, command)) {
            cJSON_Delete(command);
            added = 0;
        }
    }
    return added;
}

/** The identity the call gives with what the host.json says in its place; NULL when memory runs out. */
static cJSON *identity_of(const native_registration *native) {
    cJSON *identity = cJSON_Duplicate(native->request->identity, 1);
    cJSON_DeleteItemFromObjectCaseSensitive(identity, "commands");
    if (identity == NULL || !add_commands(native, identity) ||
        !runtime_registry_copy_host_facts(identity, native->manifest)) {
        cJSON_Delete(identity);
        return NULL;
    }
    return identity;
}

static int settle_plugins(const native_registration *native, cJSON **refusal) {
    runtime_install_run run;
    memset(&run, 0, sizeof run);
    run.places = native->places;
    run.portable = runtime_json_text(native->places, "portable");
    run.state = runtime_json_text(native->places, "state");
    run.cache = runtime_json_text(native->places, "cache");
    run.draft = native->set;
    run.report = runtime_install_new_report();
    cJSON *plugins = runtime_install_texts_with(member(native->manifest, "requires"),
                                                runtime_json_text(native->manifest, "frontDoor"));
    runtime_plugged_host host = {native->id, native->version, runtime_json_text(native->request->identity, "home"),
                                 plugins};
    int settled = run.report != NULL && plugins != NULL && runtime_settle_host_plugins(&run, &host, refusal);
    cJSON_Delete(plugins);
    cJSON_Delete(run.report);
    return settled;
}

static cJSON *register_native(native_registration *native, cJSON **refusal) {
    if (!is_version_in_use(native, refusal)) {
        return NULL;
    }
    if (cJSON_GetArraySize(member(native->request->identity, "commands")) > 0) {
        *refusal = runtime_refusal("the call asks for commands for a host whose host.json names them",
                                   "send no commands, and name them in the host.json");
        return NULL;
    }
    native->manifest = runtime_native_host(runtime_json_text(native->places, "cache"), native->id, native->version,
                                           refusal);
    cJSON *identity = native->manifest == NULL ? NULL : identity_of(native);
    runtime_hosts_registration_request request = *native->request;
    request.identity = identity;
    int is_plugged = identity != NULL && settle_plugins(native, refusal);
    cJSON *registered = is_plugged ? runtime_hosts_register(&request, refusal) : NULL;
    if (registered != NULL && !runtime_leave_out_overtaken(request.environment, request.state, registered)) {
        cJSON_Delete(registered);
        registered = NULL;
    }
    cJSON_Delete(identity);
    return registered;
}

cJSON *runtime_hosts_register_in_use(const runtime_hosts_registration_request *request, cJSON **refusal) {
    native_registration native = {request, runtime_json_text(request->identity, "id"),
                                  runtime_json_text(request->identity, "version"), NULL, NULL, NULL};
    int out_of_memory = 0;
    int is_native = is_native_in_use(&native, &out_of_memory);
    *refusal = NULL;
    cJSON *registered = out_of_memory ? NULL
                        : is_native   ? register_native(&native, refusal)
                                      : runtime_hosts_register(request, refusal);
    release(&native);
    return registered;
}
