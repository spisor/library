#include "install_gate.h"

#include <string.h>

#include "active_set.h"
#include "allocation.h"
#include "cache_install.h"
#include "cache_refusal.h"
#include "catalog_semver.h"
#include "catalog_text.h"
#include "file_times.h"
#include "install_in_use.h"
#include "json_members.h"
#include "json_service.h"
#include "registry.h"
#include "run_records.h"

/** The first spisor-host that keeps what is in use in one record, active_set.h's. */
#define FIRST_WITH_ONE_RECORD "0.2.0"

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

static const cJSON *listed_item(const runtime_install_run *run, const char *id) {
    return member(member(run->catalog, "items"), id);
}

/** The version of id this run will have in use: that of the draft once there is one, else the pin or the latest. */
static const char *version_to_be(const runtime_install_run *run, const char *id) {
    if (run->draft != NULL) {
        return runtime_active_version(run->draft, id);
    }
    const char *pin = runtime_json_text(member(member(run->values, "plugins"), id), "pin");
    const cJSON *item = listed_item(run, id);
    return item == NULL ? NULL : pin != NULL ? pin : runtime_json_text(item, "latest");
}

/** Whether a host or library of versions, what is in use, is one this run would have at another version. */
static int is_replacing(const runtime_install_run *run, const cJSON *versions) {
    const cJSON *version;
    cJSON_ArrayForEach(version, versions) {
        const char *kind = runtime_json_text(listed_item(run, version->string), "kind");
        const char *next = version_to_be(run, version->string);
        if ((kind == NULL || strcmp(kind, "plugin") != 0) && next != NULL && strcmp(next, version->valuestring) != 0) {
            return 1;
        }
    }
    return 0;
}

/** What the user knows host id by, its application's label, else the id itself; freed, NULL when memory runs out. */
static char *label_of(const char *state, const char *id) {
    cJSON *registration = NULL;
    cJSON *refusal = NULL;
    int out_of_memory = !runtime_registry_get(state, id, &registration, &refusal) && refusal == NULL;
    const char *label = runtime_json_text(member(registration, "application"), "label");
    char *copy = out_of_memory ? NULL : runtime_catalog_copy(label != NULL ? label : id);
    cJSON_Delete(refusal);
    cJSON_Delete(registration);
    return copy;
}

/** The applications among running as the user knows them, joined by "and"; empty when only spisor-host runs. */
static char *applications_of(const char *state, const cJSON *running) {
    char *names = runtime_catalog_copy("");
    const cJSON *host;
    cJSON_ArrayForEach(host, running) {
        if (names == NULL || strcmp(host->valuestring, RUNTIME_ECOSYSTEM_HOST_ID) == 0) {
            continue;
        }
        char *label = label_of(state, host->valuestring);
        const char *parts[3] = {names, names[0] == 0 ? "" : " and ", label};
        char *longer = label == NULL ? NULL : runtime_cache_text(parts, 3);
        spisor_memory_release(label);
        spisor_memory_release(names);
        names = longer;
    }
    return names;
}

static cJSON *window_refusal(const char *applications) {
    const char *parts[3] = {"an open window of ", applications, " still runs what this install replaces"};
    const char *fix_parts[3] = {"close every ", applications, " window, wait a few seconds, then try again"};
    char *fix = runtime_cache_text(fix_parts, 3);
    cJSON *refusal = fix == NULL ? NULL : runtime_cache_refusal(parts, 3, fix);
    spisor_memory_release(fix);
    return refusal;
}

static cJSON *running_refusal(const char *state, const cJSON *running) {
    char *applications = applications_of(state, running);
    cJSON *refusal = applications == NULL ? NULL
                     : applications[0] != 0
                         ? window_refusal(applications)
                         : runtime_refusal("a spisor-host command still runs what this install replaces",
                                           "wait until it has finished, or close the window it opened, then try again");
    spisor_memory_release(applications);
    return refusal;
}

int runtime_is_quiet_for(const runtime_install_run *run, const cJSON *set, cJSON **refusal) {
    *refusal = NULL;
    cJSON *versions = runtime_versions_in_use(set, run->state);
    int replacing = versions != NULL && (set == NULL || is_replacing(run, versions));
    cJSON_Delete(versions);
    if (versions == NULL || !replacing) {
        return versions != NULL;
    }
    cJSON *running = runtime_running_hosts(run->state, runtime_now_milliseconds());
    int is_quiet = running != NULL && cJSON_GetArraySize(running) == 0;
    *refusal = running == NULL || is_quiet ? NULL : running_refusal(run->state, running);
    cJSON_Delete(running);
    return is_quiet;
}

/** Refuses a catalog whose spisor-host keeps what is in use elsewhere, so it would find nothing of this one's set. */
static int records_as_this_does(const runtime_install_run *run, cJSON **refusal) {
    const char *version = version_to_be(run, RUNTIME_ECOSYSTEM_HOST_ID);
    if (version == NULL || runtime_catalog_compare_versions(version, FIRST_WITH_ONE_RECORD) >= 0) {
        return 1;
    }
    const char *parts[3] = {"the catalog lists spisor-host ", version, ", which cannot read what this one records"};
    *refusal = runtime_cache_refusal(parts, 3, "install that release with its own install.sh or install.ps1");
    return 0;
}

int runtime_may_install(const runtime_install_run *run, cJSON **refusal) {
    int out_of_memory = 0;
    *refusal = NULL;
    if (!records_as_this_does(run, refusal) || !is_catalog_as_installed(run, refusal)) {
        return 0;
    }
    cJSON *set = runtime_read_active_set(run->cache, &out_of_memory);
    int quiet = !out_of_memory && runtime_is_quiet_for(run, set, refusal);
    cJSON_Delete(set);
    return quiet;
}
