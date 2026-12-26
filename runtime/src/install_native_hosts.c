#include "install_native_hosts.h"

#include <string.h>

#include "allocation.h"
#include "install_draft.h"
#include "install_items.h"
#include "install_required.h"
#include "install_support.h"
#include "interface_choice.h"
#include "json_members.h"
#include "json_service.h"
#include "native_host.h"
#include "refusal_json.h"
#include "unfinished.h"

#define OFFERED "offeredHosts"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

/** @implNote No other host of a catalog is called anything, since nobody chooses one. */
int runtime_is_native_host_item(const cJSON *item) {
    const char *kind = runtime_json_text(item, "kind");
    return kind != NULL && strcmp(kind, "host") == 0 && member(item, "application") == NULL &&
           runtime_json_text(item, "displayName") != NULL;
}

/** The ids of the catalog's native hosts, in its order; NULL when memory runs out. */
static cJSON *native_hosts(const cJSON *catalog) {
    cJSON *ids = cJSON_CreateArray();
    const cJSON *item;
    cJSON_ArrayForEach(item, member(catalog, "items")) {
        if (ids != NULL && runtime_is_native_host_item(item) && !runtime_install_add_text(ids, item->string)) {
            cJSON_Delete(ids);
            ids = NULL;
        }
    }
    return ids;
}

static cJSON *unknown_refusal(const char *id, const cJSON *hosts) {
    char *listed = runtime_joined_interface_ids(hosts);
    const char *parts[4] = {"the choices name the host ", id,
                            ", which the catalog does not list as one to choose; the hosts are ",
                            hosts->child == NULL ? "(none)" : listed};
    cJSON *refusal = listed == NULL ? NULL : spisor_refusal_json(parts, 4, "name one of these hosts, or leave it out");
    spisor_memory_release(listed);
    return refusal;
}

int runtime_install_knows_hosts(const runtime_install_run *run, cJSON **refusal) {
    const cJSON *chosen;
    *refusal = NULL;
    cJSON_ArrayForEach(chosen, run->hosts) {
        if (!runtime_is_native_host_item(member(member(run->catalog, "items"), chosen->valuestring))) {
            cJSON *hosts = native_hosts(run->catalog);
            *refusal = hosts == NULL ? NULL : unknown_refusal(chosen->valuestring, hosts);
            cJSON_Delete(hosts);
            return 0;
        }
    }
    return 1;
}

static int is_wanted(const runtime_install_run *run, const char *id) {
    return cJSON_HasObjectItem(run->in_use, id) || runtime_install_holds(run->hosts, id);
}

int runtime_has_native_build(const runtime_install_run *run, const cJSON *item) {
    const char *pin = runtime_json_text(member(member(run->values, "plugins"), item->string), "pin");
    const cJSON *version = member(member(item, "versions"), pin != NULL ? pin : runtime_json_text(item, "latest"));
    return member(version, "files") != NULL || member(member(version, "platforms"), run->platform) != NULL;
}

static int offer(runtime_install_run *run, const cJSON *item) {
    cJSON *offered = cJSON_GetObjectItemCaseSensitive(run->report, OFFERED);
    offered = offered != NULL ? offered : cJSON_AddArrayToObject(run->report, OFFERED);
    cJSON *row = offered == NULL ? NULL : cJSON_CreateObject();
    int built = row != NULL && cJSON_AddStringToObject(row, "id", item->string) != NULL &&
                cJSON_AddStringToObject(row, "label", runtime_json_text(item, "displayName")) != NULL;
    if (!built || !cJSON_AddItemToArray(offered, row)) {
        cJSON_Delete(row);
        return 0;
    }
    return 1;
}

static int store_libraries(runtime_install_run *run, const char *id, const cJSON *libraries) {
    size_t count = (size_t)cJSON_GetArraySize(libraries);
    const char **names = spisor_memory_allocate((count + 1) * sizeof *names);
    int stored = names != NULL;
    size_t index = 0;
    const cJSON *library;
    cJSON_ArrayForEach(library, libraries) {
        if (stored) {
            names[index++] = library->valuestring;
            stored = runtime_install_pinned_one(run, library->valuestring, "library");
        }
    }
    stored = stored && runtime_draft_boot(run, id, names, index);
    spisor_memory_release((void *)names);
    return stored;
}

/** Stores what manifest, that of the host id, names; 0 only when memory runs out. */
static int store_named(runtime_install_run *run, const char *id, const cJSON *manifest) {
    cJSON *plugins = runtime_install_texts_with(member(manifest, "requires"), runtime_json_text(manifest, "frontDoor"));
    cJSON *libraries = runtime_install_texts_with(member(manifest, "libraries"),
                                                  runtime_choose_pages(run->values, run->catalog, manifest));
    const cJSON *unlisted = runtime_install_first_unlisted_plugin(run, plugins);
    int stored = plugins != NULL && libraries != NULL;
    if (stored && unlisted != NULL) {
        cJSON *refusal = runtime_install_unlisted_plugin_refusal("host", id, unlisted->valuestring);
        stored = runtime_install_refuse_item(run, id, refusal);
    } else if (stored) {
        stored = runtime_install_store_required_plugins(run, plugins) && store_libraries(run, id, libraries);
    }
    cJSON_Delete(libraries);
    cJSON_Delete(plugins);
    return stored;
}

static int store_host(runtime_install_run *run, const char *id) {
    cJSON *refusal = NULL;
    if (!runtime_install_pinned_one(run, id, "host")) {
        return 0;
    }
    const char *version = runtime_json_text(run->stored, id);
    if (version == NULL) {
        return 1;
    }
    cJSON *manifest = runtime_native_host(run->cache, id, version, &refusal);
    int stored = manifest == NULL ? runtime_install_refuse_item(run, id, refusal) : store_named(run, id, manifest);
    cJSON_Delete(manifest);
    return stored;
}

static int note_host(cJSON *unfinished, const char *id) {
    cJSON *rows = cJSON_GetObjectItemCaseSensitive(unfinished, RUNTIME_UNFINISHED_NATIVE_HOSTS);
    rows = rows != NULL ? rows : cJSON_AddArrayToObject(unfinished, RUNTIME_UNFINISHED_NATIVE_HOSTS);
    cJSON *row = rows == NULL ? NULL : cJSON_CreateObject();
    if (row == NULL || cJSON_AddStringToObject(row, "id", id) == NULL || !cJSON_AddItemToArray(rows, row)) {
        cJSON_Delete(row);
        return 0;
    }
    return 1;
}

static int store_or_drop(runtime_install_run *run, const char *id, cJSON *unfinished) {
    int was_incomplete = run->is_incomplete;
    run->is_incomplete = 0;
    int stored = store_host(run, id);
    if (run->is_incomplete) {
        runtime_undraft(run, id);
    } else {
        stored = stored && note_host(unfinished, id);
    }
    run->is_incomplete = run->is_incomplete || was_incomplete;
    return stored;
}

int runtime_install_store_native_hosts(runtime_install_run *run, cJSON *unfinished) {
    const cJSON *item;
    cJSON_ArrayForEach(item, member(run->catalog, "items")) {
        if (!runtime_is_native_host_item(item)) {
            continue;
        }
        int done = is_wanted(run, item->string) ? store_or_drop(run, item->string, unfinished)
                                                : !runtime_has_native_build(run, item) || offer(run, item);
        if (!done) {
            return 0;
        }
    }
    return 1;
}
