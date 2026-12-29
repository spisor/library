#include <string.h>

#include "active_set.h"
#include "allocation.h"
#include "hosts_layers.h"
#include "install_native_hosts.h"
#include "install_report.h"
#include "install_run.h"
#include "install_support.h"
#include "json_members.h"
#include "native_host.h"
#include "plugin_choices.h"
#include "refusal_json.h"

/**
 * What the catalog's loaders and native hosts ask for: their command `names`, and whether `is_whole`, so none was
 * unreadable. A native host that is neither chosen nor in `set`, the set in use, is not installed, so it hides no name.
 */
typedef struct known_commands {
    cJSON *names;
    int is_whole;
    const cJSON *set;
} known_commands;

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int add_names(known_commands *known, const cJSON *names) {
    const cJSON *name;
    cJSON_ArrayForEach(name, names) {
        if (cJSON_IsString(name) && !runtime_install_holds(known->names, name->valuestring) &&
            !runtime_install_add_text(known->names, name->valuestring)) {
            return 0;
        }
    }
    return 1;
}

/** Whether this install stores item, a loader or a native host, so that it reports what cannot be read of it. */
static int is_installed_with(const runtime_install_run *run, const cJSON *item, const known_commands *known) {
    return !runtime_is_native_host_item(item) || runtime_install_holds(run->hosts, item->string) ||
           runtime_active_version(known->set, item->string) != NULL;
}

/** The commands the host.json of item at version asks for, in *names, borrowed from it; NULL when it cannot be read. */
static cJSON *read_host(const runtime_install_run *run, const cJSON *item, const char *version, const cJSON **names,
                        int *out_of_memory) {
    if (!runtime_is_native_host_item(item)) {
        cJSON *standard = runtime_loader_standard(run->cache, item->string, version, out_of_memory);
        *names = member(member(standard, "pathCommands"), "requested");
        return standard;
    }
    cJSON *refusal = NULL;
    cJSON *manifest = runtime_native_host(run->cache, item->string, version, &refusal);
    *out_of_memory = manifest == NULL && refusal == NULL;
    cJSON_Delete(refusal);
    *names = member(manifest, "commands");
    return manifest;
}

/**
 * The version of item that would be in use, the one the settings pin it to or else the newest, fetched into the cache
 * and borrowed from the catalog or target; NULL when it cannot be fetched.
 *
 * @implNote A pinned one the catalog lists no more is taken as it is on disk, as the install itself takes it.
 */
static const char *used_version(const runtime_install_run *run, const cJSON *item, const cJSON *target, cJSON *report,
                                int *out_of_memory) {
    const char *pin = runtime_json_text(target, "pin");
    return pin != NULL && member(member(item, "versions"), pin) == NULL
               ? pin
               : runtime_install_item(run->catalog, target, "host", run->cache, run->platform, run->stop,
                                      run->servers, report, out_of_memory);
}

/** item as one candidate, held to its pin, in an array of its own; NULL when memory runs out. */
static cJSON *candidate(const runtime_install_run *run, const cJSON *item) {
    cJSON *ids = cJSON_CreateArray();
    cJSON *candidates = ids != NULL && runtime_install_add_text(ids, item->string)
                            ? runtime_pinned_candidates(ids, run->values)
                            : NULL;
    cJSON_Delete(ids);
    return candidates;
}

/**
 * Adds the commands of item, whose bundle is fetched into the cache for it; 0 when memory runs out.
 *
 * @implNote Only a host's own manifest says which commands it asks for, and the catalog does not carry that. What
 * is fetched is what the install stores next, or a host it only offers, so what became of it goes on a report of its
 * own, which nobody reads.
 */
static int add_commands_of(const runtime_install_run *run, const cJSON *item, known_commands *known) {
    int out_of_memory = 0;
    cJSON *report = runtime_install_new_report();
    cJSON *candidates = report == NULL ? NULL : candidate(run, item);
    const cJSON *target = cJSON_GetArrayItem(candidates, 0);
    const char *version = target == NULL ? NULL : used_version(run, item, target, report, &out_of_memory);
    const cJSON *names = NULL;
    cJSON *manifest = version == NULL ? NULL : read_host(run, item, version, &names, &out_of_memory);
    known->is_whole = known->is_whole && (manifest != NULL || !is_installed_with(run, item, known));
    int added = target != NULL && !out_of_memory && add_names(known, names);
    cJSON_Delete(manifest);
    cJSON_Delete(candidates);
    cJSON_Delete(report);
    return added;
}

static int read_commands(const runtime_install_run *run, known_commands *known) {
    const cJSON *item;
    cJSON_ArrayForEach(item, member(run->catalog, "items")) {
        const char *kind = runtime_json_text(item, "kind");
        int is_loader = kind != NULL && strcmp(kind, "host") == 0 && member(item, "application") != NULL;
        int is_native = runtime_is_native_host_item(item) &&
                        (runtime_has_native_build(run, item) || is_installed_with(run, item, known));
        if ((is_loader || is_native) && !add_commands_of(run, item, known)) {
            return 0;
        }
    }
    return 1;
}

/** The names joined by commas, freed; NULL when memory runs out. */
static char *joined(const cJSON *names) {
    const char *nothing[1] = {names->child == NULL ? "(none)" : ""};
    char *text = spisor_joined_text(nothing, 1);
    const cJSON *name;
    cJSON_ArrayForEach(name, names) {
        const char *parts[3] = {text, name == names->child ? "" : ", ", name->valuestring};
        char *longer = text == NULL ? NULL : spisor_joined_text(parts, 3);
        spisor_memory_release(text);
        text = longer;
    }
    return text;
}

static cJSON *unknown_refusal(const char *name, const cJSON *names) {
    char *listed = joined(names);
    const char *parts[4] = {"the choices take over the command ", name, ", "
                            "which nothing in the catalog asks for; the commands are ",
                            listed};
    cJSON *refusal = listed == NULL ? NULL : spisor_refusal_json(parts, 4, "name one of these commands");
    spisor_memory_release(listed);
    return refusal;
}

int runtime_install_knows_commands(const runtime_install_run *run, cJSON **refusal) {
    known_commands known = {NULL, 1, NULL};
    int out_of_memory = 0;
    const cJSON *approved;
    if (cJSON_GetArraySize(run->approved_commands) == 0) {
        return 1;
    }
    known.names = cJSON_CreateArray();
    cJSON *set = known.names == NULL ? NULL : runtime_read_active_set(run->cache, &out_of_memory);
    known.set = set;
    int knows = known.names != NULL && !out_of_memory && read_commands(run, &known);
    cJSON_ArrayForEach(approved, run->approved_commands) {
        if (knows && known.is_whole && !runtime_install_holds(known.names, approved->valuestring)) {
            *refusal = unknown_refusal(approved->valuestring, known.names);
            knows = 0;
        }
    }
    cJSON_Delete(set);
    cJSON_Delete(known.names);
    return knows;
}
