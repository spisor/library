#include "install_in_use.h"

#include "cache_folders.h"
#include "host_references.h"
#include "install_run.h"
#include "json_members.h"
#include "json_service.h"
#include "node_json_file.h"
#include "host_path.h"
#include "allocation.h"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

/** Adds id at version, NULL for none, unless versions names id already; 0 when memory runs out. */
static int add(cJSON *versions, const char *id, const char *version) {
    return version == NULL || member(versions, id) != NULL || cJSON_AddStringToObject(versions, id, version) != NULL;
}

/** Adds the version member of each entry of items. */
static int add_items(cJSON *versions, const cJSON *items) {
    int added = 1;
    const cJSON *item;
    cJSON_ArrayForEach(item, items) {
        added = added && add(versions, item->string, runtime_json_text(item, "version"));
    }
    return added;
}

static int add_booted(cJSON *versions, const cJSON *set) {
    int added = add(versions, RUNTIME_ECOSYSTEM_HOST_ID, runtime_json_text(set, "host")) &&
                add_items(versions, member(set, "libraries"));
    const cJSON *host;
    cJSON_ArrayForEach(host, member(set, "hosts")) {
        added = added && add(versions, host->string, runtime_json_text(host, "host")) &&
                add_items(versions, member(host, "libraries"));
    }
    return added;
}

static int add_run_of(cJSON *versions, const char *state, const char *name) {
    const char *segments[3] = {state, "bundles", name};
    char *path = runtime_joined_segments(segments, 3);
    int out_of_memory = path == NULL;
    cJSON *references = path == NULL ? NULL : runtime_read_node_json(path, &out_of_memory);
    const cJSON *run = member(references, "run");
    int added = !out_of_memory;
    const cJSON *entry;
    cJSON_ArrayForEach(entry, run) {
        added = added && add(versions, entry->string, cJSON_GetStringValue(entry));
    }
    cJSON_Delete(references);
    spisor_memory_release(path);
    return added;
}

static int add_every_run(cJSON *versions, const char *state) {
    const char *segments[2] = {state, "bundles"};
    cJSON *names = runtime_cache_json_names(segments, 2);
    int added = names != NULL;
    const cJSON *name;
    cJSON_ArrayForEach(name, names) {
        added = added && add_run_of(versions, state, name->valuestring);
    }
    cJSON_Delete(names);
    return added;
}

cJSON *runtime_versions_in_use(const cJSON *set, const char *state) {
    cJSON *versions = cJSON_CreateObject();
    int has_items = member(set, "items") != NULL;
    int is_installed = runtime_json_text(set, "host") != NULL;
    int added = versions != NULL && (has_items ? add_items(versions, member(set, "items"))
                                               : !is_installed || (add_booted(versions, set) && add_every_run(versions,
                                                                                                              state)));
    if (!added) {
        cJSON_Delete(versions);
        return NULL;
    }
    return versions;
}
