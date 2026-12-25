#include "install_gate.h"

#include <string.h>

#include "active_set.h"
#include "allocation.h"
#include "cache_install.h"
#include "refusal_json.h"
#include "catalog_semver.h"
#include "text_builder.h"
#include "file_times.h"
#include "hosts_layers.h"
#include "install_in_use.h"
#include "interface_choice.h"
#include "json_members.h"
#include "json_service.h"
#include "library_form.h"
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
    char *copy = out_of_memory ? NULL : spisor_copy_text(label != NULL ? label : id);
    cJSON_Delete(refusal);
    cJSON_Delete(registration);
    return copy;
}

/** The applications among running as the user knows them, joined by "and"; empty when only spisor-host runs. */
static char *applications_of(const char *state, const cJSON *running) {
    char *names = spisor_copy_text("");
    const cJSON *host;
    cJSON_ArrayForEach(host, running) {
        if (names == NULL || strcmp(host->valuestring, RUNTIME_ECOSYSTEM_HOST_ID) == 0) {
            continue;
        }
        char *label = label_of(state, host->valuestring);
        const char *parts[3] = {names, names[0] == 0 ? "" : " and ", label};
        char *longer = label == NULL ? NULL : spisor_joined_text(parts, 3);
        spisor_memory_release(label);
        spisor_memory_release(names);
        names = longer;
    }
    return names;
}

static cJSON *window_refusal(const char *applications) {
    const char *parts[3] = {"an open window of ", applications, " still runs what this install replaces"};
    const char *fix_parts[3] = {"close every ", applications, " window, wait a few seconds, then try again"};
    char *fix = spisor_joined_text(fix_parts, 3);
    cJSON *refusal = fix == NULL ? NULL : spisor_refusal_json(parts, 3, fix);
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
    *refusal = spisor_refusal_json(parts, 3, "install that release with its own install.sh or install.ps1");
    return 0;
}

/** A library, or a program that loads every one, at the version this run would use; `form` 0 when it states none. */
typedef struct formed_item {
    const char *id;
    const char *version;
    double form;
} formed_item;

static double form_in(const cJSON *manifest) {
    const cJSON *form = member(manifest, RUNTIME_LIBRARY_FORM_MEMBER);
    return cJSON_IsNumber(form) ? form->valuedouble : 0;
}

/**
 * Reads item as this run would use it, a pinned bundle the catalog lists no more from the disk, since an install keeps
 * it. `version` is NULL for what is not there to be used. 0 only when memory ran out.
 */
static int read_formed_item(const runtime_install_run *run, const cJSON *item, formed_item *formed) {
    int out_of_memory = 0;
    const char *version = version_to_be(run, item->string);
    const cJSON *listed = version == NULL ? NULL : member(member(item, "versions"), version);
    cJSON *installed = NULL;
    if (version != NULL && listed == NULL) {
        installed = runtime_loader_standard(run->cache, item->string, version, &out_of_memory);
    }
    formed->id = item->string;
    formed->version = listed != NULL || installed != NULL ? version : NULL;
    formed->form = form_in(listed != NULL ? listed : installed);
    cJSON_Delete(installed);
    return !out_of_memory;
}

static cJSON *forms_refusal(const formed_item *program, const formed_item *library) {
    const char *parts[8] = {program->id, " ", program->version, " cannot load ", library->id, " ", library->version,
                            ", since they are built for two forms of a library"};
    return spisor_refusal_json(parts, 8, "remove the pin that keeps one of them at an older version, or pin both to "
                                         "versions released together");
}

/** Whether program can load every library the catalog lists, each at the version this run would use. */
static int loads_every_library(const runtime_install_run *run, const formed_item *program, cJSON **refusal) {
    const cJSON *item;
    cJSON_ArrayForEach(item, member(run->catalog, "items")) {
        if (strcmp(runtime_json_text(item, "kind"), "library") != 0) {
            continue;
        }
        formed_item library;
        if (!read_formed_item(run, item, &library)) {
            return 0;
        }
        if (library.version != NULL && (library.form == 0 || library.form != program->form)) {
            *refusal = forms_refusal(program, &library);
            return 0;
        }
    }
    return 1;
}

/** Whether every language host, and the interface this install has, can load the libraries it would find. */
static int loads_what_it_finds(const runtime_install_run *run, cJSON **refusal) {
    runtime_interface_choice chosen = runtime_choose_interface(run->values, run->catalog);
    const cJSON *item;
    int loads = chosen.kind != RUNTIME_INTERFACE_OUT_OF_MEMORY;
    cJSON_ArrayForEach(item, member(run->catalog, "items")) {
        int is_program = strcmp(runtime_json_text(item, "kind"), "language-host") == 0 ||
                         (chosen.kind == RUNTIME_INTERFACE_CHOSEN && strcmp(item->string, chosen.id) == 0);
        formed_item program;
        if (loads && is_program) {
            loads = read_formed_item(run, item, &program) &&
                    (program.version == NULL || loads_every_library(run, &program, refusal));
        }
    }
    runtime_free_interface_choice(&chosen);
    return loads;
}

int runtime_may_install(const runtime_install_run *run, cJSON **refusal) {
    int out_of_memory = 0;
    *refusal = NULL;
    if (!records_as_this_does(run, refusal) || !is_catalog_as_installed(run, refusal) ||
        !loads_what_it_finds(run, refusal)) {
        return 0;
    }
    cJSON *set = runtime_read_active_set(run->cache, &out_of_memory);
    int quiet = !out_of_memory && runtime_is_quiet_for(run, set, refusal);
    cJSON_Delete(set);
    return quiet;
}
