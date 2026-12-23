#include "install_items.h"
#include "allocation.h"

#include <string.h>

#include "boot.h"
#include "boot_hint.h"
#include "cache_folders.h"
#include "hosts_layers.h"
#include "install_entries.h"
#include "install_references.h"
#include "install_report.h"
#include "install_runtime.h"
#include "install_support.h"
#include "plugin_choices.h"
#include "json_members.h"
#include "json_service.h"

#define SET_STAYS "the new versions could not all be stored, so the installed ones stay in use"
#define SET_STAYS_FIX "see each item's fix under unavailable, then install again"

static int note_running(runtime_install_items *items, const char *id, const char *version) {
    cJSON_DeleteItemFromObjectCaseSensitive(items->running, id);
    return cJSON_AddStringToObject(items->running, id, version) != NULL;
}

int runtime_install_referenced(runtime_install_items *items, const char *host_id, const cJSON *target,
                               const char *kind) {
    runtime_install_run *run = items->run;
    const char *id = runtime_json_text(target, "id");
    const char *version = runtime_install_target_version(run->catalog, target, kind);
    cJSON *versions = version == NULL ? NULL : cJSON_CreateObject();
    cJSON *refusal = NULL;
    int referenced = versions != NULL && cJSON_AddStringToObject(versions, id, version) != NULL &&
                     runtime_install_reference_versions(run->state, host_id, versions, &refusal);
    cJSON_Delete(versions);
    if (version != NULL && !referenced) {
        return runtime_install_report_refusal(run->report, id, refusal);
    }
    int out_of_memory = 0;
    const char *installed = runtime_install_item(run->catalog, target, kind, run->cache, run->report, &out_of_memory);
    return !out_of_memory && (installed == NULL || note_running(items, id, installed));
}

int runtime_install_pinned(runtime_install_items *items, const char *const *ids, size_t count, const char *kind) {
    cJSON *names = cJSON_CreateArray();
    for (size_t index = 0; names != NULL && index < count; index++) {
        if (!runtime_install_add_text(names, ids[index])) {
            cJSON_Delete(names);
            names = NULL;
        }
    }
    cJSON *targets = names == NULL ? NULL : runtime_pinned_candidates(names, items->values);
    int installed = targets != NULL;
    for (const cJSON *target = installed ? targets->child : NULL; installed && target != NULL; target = target->next) {
        installed = runtime_install_referenced(items, RUNTIME_ECOSYSTEM_HOST_ID, target, kind);
    }
    cJSON_Delete(targets);
    cJSON_Delete(names);
    return installed;
}

/** The running versions of the libraries, as an object of library id to version; NULL when memory runs out. */
static cJSON *hint_libraries(const runtime_install_items *items, const char *const *libraries, size_t count) {
    cJSON *versions = cJSON_CreateObject();
    int built = versions != NULL;
    for (size_t index = 0; built && index < count; index++) {
        built = runtime_install_copy_into(versions, libraries[index],
                                          cJSON_GetObjectItemCaseSensitive(items->running, libraries[index]));
    }
    if (!built) {
        cJSON_Delete(versions);
        return NULL;
    }
    return versions;
}

static int write_hint(runtime_install_run *run, const char *host_id, const char *version, const cJSON *libraries) {
    cJSON *refusal = NULL;
    runtime_boot_hint_request request = {run->cache, host_id, libraries, version, run->state, run->platform};
    return runtime_boot_write(&request, &refusal) ||
           (refusal != NULL && runtime_install_report_refusal(run->report, host_id, refusal));
}

/** Collects {libraries, host?} for host_id, host missing when it could not be installed; takes libraries. */
static int collect_hint(cJSON *hints, const char *host_id, const char *version, cJSON *libraries) {
    cJSON *hint = cJSON_CreateObject();
    int built = hint != NULL && (version == NULL || cJSON_AddStringToObject(hint, "host", version) != NULL);
    int owned = libraries != NULL && runtime_add_owned(hint, "libraries", libraries);
    return runtime_add_owned(hints, host_id, hint) && built && owned;
}

int runtime_install_write_hint(runtime_install_items *items, const char *host_id, const char *const *libraries,
                               size_t count) {
    const char *version = runtime_json_text(items->running, host_id);
    if (items->run->hints != NULL) {
        return collect_hint(items->run->hints, host_id, version, hint_libraries(items, libraries, count));
    }
    cJSON *versions = version == NULL ? NULL : hint_libraries(items, libraries, count);
    int written = version == NULL || (versions != NULL && write_hint(items->run, host_id, version, versions));
    cJSON_Delete(versions);
    return written;
}

/** The versions running holds of the libraries hint names, those it does not hold as the hint names them. */
static cJSON *libraries_as_running(const runtime_install_items *items, const cJSON *hint) {
    cJSON *versions = cJSON_CreateObject();
    const cJSON *library;
    cJSON_ArrayForEach(library, cJSON_GetObjectItemCaseSensitive(hint, "libraries")) {
        const cJSON *running = cJSON_GetObjectItemCaseSensitive(items->running, library->string);
        const cJSON *named = cJSON_GetObjectItemCaseSensitive(library, "version");
        const cJSON *version = running != NULL ? running : named;
        if (versions == NULL || !runtime_install_copy_into(versions, library->string, version)) {
            cJSON_Delete(versions);
            return NULL;
        }
    }
    return versions;
}

/** Collects the hint of host_id, hinted before and not installed by this run; 0 when memory runs out. */
static int collect_earlier(runtime_install_items *items, const char *host_id) {
    int out_of_memory = 0;
    cJSON *hint = runtime_read_boot_hint(items->run->cache, host_id, &out_of_memory);
    const char *version = runtime_json_text(hint, "host");
    int collected = !out_of_memory && (version == NULL || collect_hint(items->run->hints, host_id, version,
                                                                       libraries_as_running(items, hint)));
    cJSON_Delete(hint);
    return collected;
}

/** Collects each host hinted before that this run installed nothing of; 0 when memory runs out. */
static int collect_every_earlier(runtime_install_items *items) {
    const char *segments[2] = {items->run->cache, "hosts"};
    cJSON *files = runtime_cache_json_names(segments, 2);
    int collected = files != NULL;
    for (cJSON *file = collected ? files->child : NULL; collected && file != NULL; file = file->next) {
        file->valuestring[strlen(file->valuestring) - strlen(RUNTIME_JSON_EXTENSION)] = 0;
        collected = cJSON_HasObjectItem(items->run->hints, file->valuestring) ||
                    collect_earlier(items, file->valuestring);
    }
    cJSON_Delete(files);
    return collected;
}

/** Whether everything the collected hints name was stored: each host, and runtime itself. */
static int is_set_whole(const runtime_install_items *items) {
    const cJSON *hint;
    cJSON_ArrayForEach(hint, items->run->hints) {
        if (!cJSON_HasObjectItem(hint, "host")) {
            return 0;
        }
    }
    return cJSON_HasObjectItem(items->running, RUNTIME_LIBRARY_ID);
}

int runtime_install_switch_hints(runtime_install_items *items) {
    runtime_install_run *run = items->run;
    int out_of_memory = 0;
    cJSON *before = runtime_read_boot_hint(run->cache, RUNTIME_ECOSYSTEM_HOST_ID, &out_of_memory);
    int is_first = before == NULL;
    cJSON_Delete(before);
    if (out_of_memory || !collect_every_earlier(items)) {
        return 0;
    }
    if (!is_first && !is_set_whole(items)) {
        return runtime_install_report_unavailable(run->report, RUNTIME_ECOSYSTEM_HOST_ID, SET_STAYS, SET_STAYS_FIX);
    }
    int written = 1;
    const cJSON *hint;
    cJSON_ArrayForEach(hint, run->hints) {
        const char *version = runtime_json_text(hint, "host");
        written = written && (version == NULL || write_hint(run, hint->string, version,
                                                            cJSON_GetObjectItemCaseSensitive(hint, "libraries")));
    }
    return written;
}

int runtime_install_language_host(runtime_install_items *items, const char *language) {
    static const char *const libraries[2] = {RUNTIME_LIBRARY_ID, RUNTIME_FOREBAY_LIBRARY_ID};
    char *host_id = runtime_language_host_id(language);
    const char *host_ids[1] = {host_id};
    int installed = host_id != NULL && runtime_install_pinned(items, host_ids, 1, "language-host") &&
                    runtime_install_write_hint(items, host_id, libraries, 2);
    spisor_memory_release(host_id);
    return installed;
}

int runtime_install_acquire_javascript(runtime_install_run *run) {
    cJSON *refusal = NULL;
    cJSON *acquired = runtime_acquire_javascript(run->cache, run->platform, run->environment, &refusal);
    if (acquired == NULL) {
        return refusal != NULL && runtime_install_report_refusal(run->report, "node", refusal);
    }
    return cJSON_AddItemToObject(run->report, "javascript", acquired);
}
