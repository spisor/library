#include "install_gate.h"

#include <stdio.h>
#include <string.h>

#include "active_set.h"
#include "allocation.h"
#include "cache_install.h"
#include "refusal_json.h"
#include "catalog_semver.h"
#include "text_builder.h"
#include "file_times.h"
#include "install_in_use.h"
#include "json_members.h"
#include "json_service.h"
#include "process_image.h"
#include "registry.h"
#include "run_records.h"

#define IMAGE_CAPACITY 4096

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

/** A running host as the user knows it: its label, and what they have to do about it, both freed. */
typedef struct known_host {
    char *label;
    char *closing;
} known_host;

static void forget(known_host *known) {
    spisor_memory_release(known->closing);
    spisor_memory_release(known->label);
}

/** Reads how host id is known, by its own record, else its application's label, else its id; 0 out of memory. */
static int know(const char *state, const char *id, known_host *known) {
    cJSON *registration = NULL;
    cJSON *refusal = NULL;
    int out_of_memory = !runtime_registry_get(state, id, &registration, &refusal) && refusal == NULL;
    const char *own = runtime_json_text(registration, "label");
    const char *applications = runtime_json_text(member(registration, "application"), "label");
    const char *label = own != NULL ? own : applications != NULL ? applications : id;
    const char *closing = runtime_json_text(registration, "closing");
    const char *parts[3] = {"close every ", label, " window"};
    known->label = out_of_memory ? NULL : spisor_copy_text(label);
    known->closing = out_of_memory ? NULL : closing != NULL ? spisor_copy_text(closing) : spisor_joined_text(parts, 3);
    cJSON_Delete(refusal);
    cJSON_Delete(registration);
    return known->label != NULL && known->closing != NULL;
}

/** text, freed, with more after it, an "and" between two; NULL when memory runs out. */
static char *with_another(char *text, const char *more) {
    const char *parts[3] = {text, text == NULL || text[0] == 0 ? "" : " and ", more};
    char *longer = text == NULL || more == NULL ? NULL : spisor_joined_text(parts, 3);
    spisor_memory_release(text);
    return longer;
}

/** The hosts among running but spisor-host as the user knows them, each joined; its label empty for none. */
static known_host known_hosts_of(const char *state, const cJSON *running) {
    known_host all = {spisor_copy_text(""), spisor_copy_text("")};
    const cJSON *host;
    cJSON_ArrayForEach(host, running) {
        known_host known = {NULL, NULL};
        if (strcmp(host->valuestring, RUNTIME_ECOSYSTEM_HOST_ID) == 0) {
            continue;
        }
        int is_known = know(state, host->valuestring, &known);
        all.label = with_another(all.label, is_known ? known.label : NULL);
        all.closing = with_another(all.closing, is_known ? known.closing : NULL);
        forget(&known);
    }
    return all;
}

static cJSON *window_refusal(const known_host *known) {
    const char *parts[3] = {"an open window of ", known->label, " still runs what this install replaces"};
    const char *fix_parts[2] = {known->closing, ", wait a few seconds, then try again"};
    char *fix = spisor_joined_text(fix_parts, 2);
    cJSON *refusal = fix == NULL ? NULL : spisor_refusal_json(parts, 3, fix);
    spisor_memory_release(fix);
    return refusal;
}

static cJSON *running_refusal(const char *state, const cJSON *running) {
    known_host known = known_hosts_of(state, running);
    cJSON *refusal = known.label == NULL || known.closing == NULL ? NULL
                     : known.label[0] != 0
                         ? window_refusal(&known)
                         : runtime_refusal("a spisor-host command still runs what this install replaces",
                                           "wait until it has finished, or close the window it opened, then try again");
    forget(&known);
    return refusal;
}

/** Adds pid with the name of the program it runs, `12 (name)`, as the user sees it where processes are ended. */
static void add_process_name(spisor_text *text, double pid) {
    char number[32];
    char image[IMAGE_CAPACITY];
    snprintf(number, sizeof number, "%.0f (", pid);
    spisor_text_add(text, number);
    if (runtime_read_process_image((long)pid, image, sizeof image)) {
        const char *folder_end = strrchr(image, '/');
        spisor_text_add(text, folder_end == NULL ? image : folder_end + 1);
    } else {
        spisor_text_add(text, "its program cannot be named, so look before you end it");
    }
    spisor_text_add(text, ")");
}

/** processes as the user reads them, `12 (name), 34 (name)`; freed, NULL when memory runs out. */
static char *process_list(const cJSON *processes) {
    spisor_text text;
    spisor_text_start(&text);
    const cJSON *process;
    cJSON_ArrayForEach(process, processes) {
        spisor_text_add(&text, process == processes->child ? "" : ", ");
        add_process_name(&text, process->valuedouble);
    }
    return spisor_text_finish(&text);
}

/**
 * refusal, freed, its fix naming the processes too, for a window that hangs shows nothing to close; NULL out of memory.
 *
 * @implNote An id is given on once its process ended, so the user is told the name each has now to compare.
 */
static cJSON *naming_processes(cJSON *refusal, const cJSON *processes) {
    char *list = process_list(processes);
    const char *parts[4] = {runtime_json_text(refusal, "fix"), "; when there is none to close, end process ", list,
                            ", but only while it still has that name"};
    char *fix = refusal == NULL || list == NULL ? NULL : spisor_joined_text(parts, 4);
    cJSON *named = fix == NULL ? NULL : runtime_refusal(runtime_json_text(refusal, "message"), fix);
    spisor_memory_release(fix);
    spisor_memory_release(list);
    cJSON_Delete(refusal);
    return named;
}

int runtime_is_quiet_for(const runtime_install_run *run, const cJSON *set, cJSON **refusal) {
    *refusal = NULL;
    cJSON *versions = runtime_versions_in_use(set, run->state);
    int replacing = versions != NULL && (set == NULL || is_replacing(run, versions));
    cJSON_Delete(versions);
    if (versions == NULL || !replacing) {
        return versions != NULL;
    }
    cJSON *processes = NULL;
    cJSON *running = runtime_running_hosts(run->state, runtime_now_milliseconds(), &processes);
    int is_quiet = running != NULL && cJSON_GetArraySize(running) == 0;
    *refusal = running == NULL || is_quiet ? NULL : naming_processes(running_refusal(run->state, running), processes);
    cJSON_Delete(processes);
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
    *refusal = spisor_refusal_json(parts, 3, "install that release with its own install.sh or install.ps1");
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
