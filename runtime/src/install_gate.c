#include "install_gate.h"

#include <string.h>

#include "allocation.h"
#include "boot_hint.h"
#include "cache_install.h"
#include "cache_refusal.h"
#include "file_times.h"
#include "install_entries.h"
#include "install_report.h"
#include "json_members.h"
#include "plugin_choices.h"
#include "run_records.h"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int is_catalog_as_installed(const runtime_install_run *run, cJSON **refusal) {
    const cJSON *item;
    cJSON_ArrayForEach(item, member(run->catalog, "items")) {
        const cJSON *version;
        cJSON_ArrayForEach(version, member(item, "versions")) {
            if (!runtime_cache_is_as_installed(run->cache, item->string, item, version->string, run->platform,
                                               refusal)) {
                return 0;
            }
        }
    }
    return 1;
}

/** The version of id this run installs, borrowed from the catalog or from *target, which the caller frees, or NULL. */
static const char *version_to_install(const runtime_install_run *run, const cJSON *values, const char *id,
                                      const char *kind, cJSON **target) {
    cJSON *ids = cJSON_CreateArray();
    cJSON *name = cJSON_CreateString(id);
    if (ids == NULL || name == NULL || !cJSON_AddItemToArray(ids, name)) {
        cJSON_Delete(name);
        cJSON_Delete(ids);
        return NULL;
    }
    *target = runtime_pinned_candidates(ids, values);
    cJSON_Delete(ids);
    return *target == NULL ? NULL : runtime_install_target_version(run->catalog, (*target)->child, kind);
}

static int is_other(const char *version, const char *installed) {
    return version != NULL && installed != NULL && strcmp(version, installed) != 0;
}

/** Whether this run has spisor-host boot another version of itself or runtime than it boots now; -1 out of memory. */
static int is_switching(const runtime_install_run *run, const cJSON *values) {
    int out_of_memory = 0;
    cJSON *hint = runtime_read_boot_hint(run->cache, RUNTIME_ECOSYSTEM_HOST_ID, &out_of_memory);
    if (hint == NULL) {
        return out_of_memory ? -1 : 0;
    }
    cJSON *host = NULL;
    cJSON *library = NULL;
    const char *host_version = version_to_install(run, values, RUNTIME_ECOSYSTEM_HOST_ID, "host", &host);
    const char *library_version = version_to_install(run, values, RUNTIME_LIBRARY_ID, "library", &library);
    const cJSON *booted = member(member(hint, "libraries"), RUNTIME_LIBRARY_ID);
    int switching = host == NULL || library == NULL
                        ? -1
                        : is_other(host_version, runtime_json_text(hint, "host")) ||
                              is_other(library_version, runtime_json_text(booted, "version"));
    cJSON_Delete(host);
    cJSON_Delete(library);
    cJSON_Delete(hint);
    return switching;
}

/** The loaders among running, joined by commas, else what else runs; freed, NULL when memory runs out. */
static char *named(const cJSON *running) {
    char *names = NULL;
    const cJSON *host;
    cJSON_ArrayForEach(host, running) {
        if (strcmp(host->valuestring, RUNTIME_ECOSYSTEM_HOST_ID) == 0) {
            continue;
        }
        const char *parts[3] = {names == NULL ? "" : names, names == NULL ? "" : ", ", host->valuestring};
        char *longer = runtime_cache_text(parts, 3);
        spisor_memory_release(names);
        names = longer;
        if (names == NULL) {
            return NULL;
        }
    }
    const char *other[1] = {RUNTIME_ECOSYSTEM_HOST_ID};
    return names != NULL ? names : runtime_cache_text(other, 1);
}

static cJSON *running_refusal(const cJSON *running) {
    char *names = named(running);
    const char *parts[3] = {"this install replaces what is still running: ", names, ""};
    const char *fix_parts[3] = {"close every window of ", names, ", wait a few seconds, then install again"};
    char *fix = names == NULL ? NULL : runtime_cache_text(fix_parts, 3);
    cJSON *refusal = fix == NULL ? NULL : runtime_cache_refusal(parts, 3, fix);
    spisor_memory_release(fix);
    spisor_memory_release(names);
    return refusal;
}

int runtime_may_install(const runtime_install_run *run, const cJSON *values, cJSON **refusal) {
    if (!is_catalog_as_installed(run, refusal)) {
        return 0;
    }
    int switching = is_switching(run, values);
    if (switching != 1) {
        return switching == 0;
    }
    cJSON *running = runtime_running_hosts(run->state, runtime_now_milliseconds());
    int is_quiet = running != NULL && cJSON_GetArraySize(running) == 0;
    *refusal = running == NULL || is_quiet ? NULL : running_refusal(running);
    cJSON_Delete(running);
    return is_quiet;
}
