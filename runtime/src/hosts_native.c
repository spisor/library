#include "hosts_native.h"

#include <string.h>

#include "active_set.h"
#include "allocation.h"
#include "boot_stub.h"
#include "host_path.h"
#include "host_plugins.h"
#include "install_report.h"
#include "install_run.h"
#include "install_support.h"
#include "json_members.h"
#include "json_service.h"
#include "native_host.h"
#include "overtaken_commands.h"
#include "platform_key.h"
#include "registry.h"
#include "refusal_json.h"
#include "spisor/file.h"
#include "unfinished.h"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

/** A native host on its way into the record: the folders it was handed, the set in use and its host.json. */
typedef struct native_registration {
    const runtime_hosts_registration_request *request;
    const char *portable;
    const char *cache;
    const char *id;
    const char *version;
    cJSON *set;
    cJSON *manifest;
    runtime_lock_condition is_still_in_use;
} native_registration;

static int is_version_in_use(const void *context, cJSON **refusal) {
    const native_registration *native = context;
    return runtime_is_version_in_use(native->cache, native->id, native->version, refusal);
}

/** Adds the launcher the spisor-host in use carries, where there is one, since no other bundle holds it. */
static int add_launcher(const native_registration *native, cJSON *command) {
    const char *version = runtime_active_version(native->set, RUNTIME_ECOSYSTEM_HOST_ID);
    const char *segments[6] = {native->cache, "bundles", RUNTIME_ECOSYSTEM_HOST_ID,
                               version, runtime_platform_key(), "runtime-launcher.exe"};
    char *launcher = version == NULL ? NULL : runtime_joined_segments(segments, 6);
    spisor_file_presence presence = launcher == NULL ? SPISOR_FILE_MISSING : spisor_probe_file(launcher);
    int added = (version == NULL || launcher != NULL) && presence != SPISOR_FILE_OUT_OF_MEMORY &&
                (presence != SPISOR_FILE_PRESENT || cJSON_AddStringToObject(command, "launcher", launcher) != NULL);
    spisor_memory_release(launcher);
    return added;
}

static cJSON *command_of(const native_registration *native, const char *name) {
    char *boot = runtime_boot_stub_path(native->cache);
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

/** Registers the host by request between referencing its plugins and enabling them, which its record has to name. */
static cJSON *register_plugged(const native_registration *native, const runtime_hosts_registration_request *request,
                               cJSON **refusal) {
    runtime_install_run run;
    memset(&run, 0, sizeof run);
    run.portable = native->portable;
    run.state = native->request->state;
    run.cache = native->cache;
    run.draft = native->set;
    run.report = runtime_install_new_report();
    cJSON *plugins = runtime_install_texts_with(member(native->manifest, "requires"),
                                                runtime_json_text(native->manifest, "frontDoor"));
    runtime_plugged_host host = {native->id, native->version, runtime_json_text(native->request->identity, "home"),
                                 plugins};
    cJSON *enabling = NULL;
    int is_settled = run.report != NULL && plugins != NULL &&
                     runtime_settle_host_plugins(&run, &host, &native->is_still_in_use, &enabling, refusal);
    cJSON *registered = is_settled ? runtime_hosts_register(request, refusal) : NULL;
    if (registered != NULL &&
        !runtime_enable_host_plugins(&run, &host, enabling, &native->is_still_in_use, refusal)) {
        cJSON_Delete(registered);
        registered = NULL;
    }
    cJSON_Delete(enabling);
    cJSON_Delete(plugins);
    cJSON_Delete(run.report);
    return registered;
}

static cJSON *register_native(native_registration *native, cJSON **refusal) {
    if (cJSON_GetArraySize(member(native->request->identity, "commands")) > 0) {
        *refusal = runtime_refusal("the call asks for commands for a host whose host.json names them",
                                   "send no commands, and name them in the host.json");
        return NULL;
    }
    native->manifest = runtime_native_host(native->cache, native->id, native->version, refusal);
    cJSON *identity = native->manifest == NULL ? NULL : identity_of(native);
    runtime_hosts_registration_request request = *native->request;
    request.identity = identity;
    request.condition = &native->is_still_in_use;
    int is_noted = identity != NULL && runtime_note_native_row(request.state, native->cache, native->id,
                                                               request.condition, refusal);
    cJSON *registered = is_noted ? register_plugged(native, &request, refusal) : NULL;
    if (registered != NULL && !runtime_leave_out_overtaken(request.environment, request.state, registered)) {
        cJSON_Delete(registered);
        registered = NULL;
    }
    cJSON_Delete(identity);
    return registered;
}

cJSON *runtime_hosts_register_native(const runtime_hosts_registration_request *request, const char *portable,
                                     const char *cache, cJSON **refusal) {
    int out_of_memory = 0;
    native_registration native = {.request = request,
                                  .portable = portable,
                                  .cache = cache,
                                  .id = runtime_json_text(request->identity, "id"),
                                  .version = runtime_json_text(request->identity, "version")};
    native.is_still_in_use = (runtime_lock_condition){is_version_in_use, &native};
    if (native.id == NULL || native.version == NULL) {
        *refusal = runtime_refusal("the call names no id or no version of the host",
                                   "pass both as its host.json has them");
        return NULL;
    }
    if (!is_version_in_use(&native, refusal)) {
        return NULL;
    }
    native.set = runtime_read_active_set(cache, &out_of_memory);
    cJSON *registered = out_of_memory ? NULL : register_native(&native, refusal);
    cJSON_Delete(native.manifest);
    cJSON_Delete(native.set);
    return registered;
}
