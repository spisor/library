#include "install_finish.h"

#include <string.h>

#include "active_set.h"
#include "allocation.h"
#include "boot_restore.h"
#include "hosts_lock.h"
#include "install_hosts.h"
#include "install_loaders.h"
#include "install_references.h"
#include "install_report.h"
#include "install_runtime.h"
#include "install_settings.h"
#include "install_support.h"
#include "install_register_native.h"
#include "json_members.h"
#include "json_service.h"
#include "native_host.h"
#include "platform_key.h"
#include "unfinished.h"

#define STATE_FIX "check that SPISOR_STATE and SPISOR_CACHE name writable folders, then run spisor-host update"

static cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

/** One finish: the run, spisor-host's settings, what is unfinished, and what became of it. */
typedef struct finishing {
    runtime_install_run *run;
    runtime_install_settings settings;
    const cJSON *unfinished;
    runtime_finished *finished;
} finishing;

/** Reports refusal under id, what it is about staying for a later start; 0 when memory runs out. */
static int refuse(finishing *finish, const char *id, cJSON *refusal) {
    finish->finished->is_refused = 1;
    return refusal != NULL && runtime_install_report_refusal(finish->run->report, id, refusal);
}

static int note_done(finishing *finish, const char *part) {
    return runtime_install_copy_into(finish->finished->done, part, member(finish->unfinished, part));
}

static int record_sources(finishing *finish) {
    const cJSON *sources = member(finish->unfinished, "sources");
    cJSON *refusal = NULL;
    return sources == NULL || runtime_install_record_sources(&finish->settings, sources, &refusal)
               ? note_done(finish, "sources")
               : refuse(finish, "catalog", refusal);
}

/** @implNote One write enables every plugin, so a reader finds all of them enabled or none. */
static int enable_plugins(finishing *finish) {
    const cJSON *enabling = member(finish->unfinished, "enable");
    cJSON *refusal = NULL;
    if (cJSON_GetArraySize(enabling) > 0 &&
        !runtime_install_enable_plugins(&finish->settings, enabling, "portable", &refusal)) {
        return refuse(finish, enabling->child->valuestring, refusal);
    }
    int reported = note_done(finish, "enable");
    const cJSON *id;
    cJSON_ArrayForEach(id, enabling) {
        reported = reported && runtime_install_add_text(member(finish->run->report, "enabled"), id->valuestring);
    }
    return reported;
}

static int use_javascript(finishing *finish) {
    const cJSON *found = member(finish->unfinished, "javascript");
    cJSON *refusal = NULL;
    return found == NULL || runtime_use_javascript(finish->run->cache, found, &refusal)
               ? note_done(finish, "javascript")
               : refuse(finish, "node", refusal);
}

static int names(const cJSON *rows, const char *id) {
    const cJSON *row;
    cJSON_ArrayForEach(row, rows) {
        if (strcmp(runtime_json_text(row, "id"), id) == 0) {
            return 1;
        }
    }
    return 0;
}

/** Whether the item is in spisor-host's own references: no host that records its own, by a row left or as a program. */
static int is_own_reference(const finishing *finish, const cJSON *item, int *out_of_memory) {
    return !names(member(finish->unfinished, RUNTIME_UNFINISHED_LOADERS), item->string) &&
           !names(member(finish->unfinished, RUNTIME_UNFINISHED_BACKGROUND), item->string) &&
           !runtime_is_native_host_installed(finish->run->cache, item->string, runtime_json_text(item, "version"),
                                             out_of_memory);
}

/** The version of every item in use that is no host with references of its own; NULL when memory runs out. */
static cJSON *versions_of(const finishing *finish) {
    cJSON *versions = cJSON_CreateObject();
    const cJSON *item;
    cJSON_ArrayForEach(item, member(finish->run->draft, "items")) {
        int out_of_memory = 0;
        int is_own = versions != NULL && is_own_reference(finish, item, &out_of_memory);
        if (out_of_memory || (is_own && !runtime_install_copy_into(versions, item->string, member(item, "version")))) {
            cJSON_Delete(versions);
            versions = NULL;
        }
    }
    return versions;
}

static int register_ecosystem_host(finishing *finish) {
    runtime_install_run *run = finish->run;
    if (member(finish->unfinished, RUNTIME_UNFINISHED_OWN_HOST) == NULL) {
        return 1;
    }
    const char *version = runtime_active_version(run->draft, RUNTIME_ECOSYSTEM_HOST_ID);
    cJSON *versions = versions_of(finish);
    cJSON *refusal = NULL;
    int registered = versions != NULL &&
                     (version == NULL || runtime_install_register_own_host(run->places, RUNTIME_ECOSYSTEM_HOST_ID,
                                                                          version, NULL, &refusal)) &&
                     runtime_install_replace_run(run->state, RUNTIME_ECOSYSTEM_HOST_ID, versions, &refusal);
    cJSON_Delete(versions);
    return registered ? note_done(finish, RUNTIME_UNFINISHED_OWN_HOST)
                      : refuse(finish, RUNTIME_ECOSYSTEM_HOST_ID, refusal);
}

typedef int (*finish_row)(runtime_install_run *run, const cJSON *row, int *done);

/** Does step for each row of the unfinished member name, which reports what it refuses. */
static int finish_each(finishing *finish, const char *name, finish_row step) {
    const cJSON *row;
    cJSON *did = cJSON_AddArrayToObject(finish->finished->done, name);
    int finished = did != NULL;
    cJSON_ArrayForEach(row, member(finish->unfinished, name)) {
        int done = 0;
        finished = finished && step(finish->run, row, &done);
        cJSON *copy = finished && done ? cJSON_Duplicate(row, 1) : NULL;
        finish->finished->is_refused = finish->finished->is_refused || !done;
        if (finished && done && (copy == NULL || !cJSON_AddItemToArray(did, copy))) {
            cJSON_Delete(copy);
            finished = 0;
        }
    }
    return finished;
}

/** @implNote Node comes before the hosts, whose first start needs it as soon as their commands stand. */
int runtime_finish_steps(runtime_install_run *run, const cJSON *unfinished, runtime_finish_scope scope,
                         runtime_finished *finished) {
    char *home = runtime_install_own_home(run->state, RUNTIME_ECOSYSTEM_HOST_ID);
    finishing finish = {run, {home, run->portable, run->state}, unfinished, finished};
    finished->done = cJSON_CreateObject();
    finished->is_refused = 0;
    int is_finished = home != NULL && finished->done != NULL && record_sources(&finish) && enable_plugins(&finish) &&
                      use_javascript(&finish) && register_ecosystem_host(&finish) &&
                      finish_each(&finish, RUNTIME_UNFINISHED_LOADERS, runtime_install_finish_loader) &&
                      finish_each(&finish, RUNTIME_UNFINISHED_BACKGROUND, runtime_install_finish_background) &&
                      (scope == RUNTIME_FINISH_SHARED_STEPS ||
                       finish_each(&finish, RUNTIME_UNFINISHED_NATIVE_HOSTS, runtime_install_finish_native_host));
    if (!is_finished) {
        cJSON_Delete(finished->done);
        finished->done = NULL;
    }
    spisor_memory_release(home);
    return is_finished;
}

static int settle_locked(const runtime_install_run *run, const cJSON *done, char **problem) {
    int out_of_memory = 0;
    cJSON *set = runtime_read_active_set(run->cache, &out_of_memory);
    cJSON *before = set == NULL ? NULL : cJSON_Duplicate(member(set, RUNTIME_UNFINISHED), 1);
    int was_unfinished = member(set, RUNTIME_UNFINISHED) != NULL;
    int settled = !out_of_memory && (before != NULL || !was_unfinished) &&
                  (set == NULL || runtime_take_out_done(set, run->draft, done));
    if (settled && set != NULL && !cJSON_Compare(member(set, RUNTIME_UNFINISHED), before, 1) &&
        (was_unfinished || member(set, RUNTIME_UNFINISHED) != NULL)) {
        settled = runtime_replace_active_set(run->cache, set, problem);
    }
    cJSON_Delete(before);
    cJSON_Delete(set);
    return settled;
}

int runtime_settle_done(const runtime_install_run *run, const cJSON *done, cJSON **refusal) {
    spisor_lock *guard = NULL;
    char *problem = NULL;
    *refusal = NULL;
    spisor_status locked = runtime_hosts_lock(run->state, &guard);
    if (locked != SPISOR_OK) {
        *refusal = locked == SPISOR_OUT_OF_MEMORY
                       ? NULL
                       : runtime_refusal("the registry lock under the state folder could not be taken", STATE_FIX);
        return 0;
    }
    int settled = settle_locked(run, done, &problem);
    spisor_unlock(guard);
    *refusal = problem == NULL ? NULL : runtime_refusal(problem, STATE_FIX);
    spisor_memory_release(problem);
    return settled;
}

/** The first thing the report says was refused; NULL when it says nothing or memory runs out. */
static cJSON *first_refusal(const cJSON *report) {
    const cJSON *row = member(report, "unavailable")->child;
    return row == NULL ? NULL : runtime_refusal(runtime_json_text(row, "message"), runtime_json_text(row, "fix"));
}

static int finish_set(runtime_install_run *run, runtime_finish_scope scope, cJSON **refusal) {
    const cJSON *unfinished = member(run->draft, RUNTIME_UNFINISHED);
    const cJSON *applications = member(unfinished, "applications");
    runtime_finished finished = {NULL, 0};
    run->approved_commands = runtime_unfinished_approvals(run->draft);
    run->report = runtime_install_new_report();
    if (applications != NULL) {
        cJSON_DeleteItemFromObjectCaseSensitive(run->report, "applications");
    }
    int is_finished = run->report != NULL && runtime_install_copy_into(run->report, "applications", applications) &&
                      runtime_finish_steps(run, unfinished, scope, &finished) &&
                      runtime_settle_done(run, finished.done, refusal);
    if (is_finished && finished.is_refused) {
        *refusal = first_refusal(run->report);
        is_finished = 0;
    }
    cJSON_Delete(finished.done);
    cJSON_Delete(run->report);
    return is_finished;
}

int runtime_finish_install(const cJSON *places, const cJSON *environment, runtime_finish_scope scope,
                           cJSON **refusal) {
    runtime_install_run run;
    int out_of_memory = 0;
    memset(&run, 0, sizeof run);
    *refusal = NULL;
    run.places = places;
    run.portable = runtime_install_place(places, "portable");
    run.state = runtime_install_place(places, "state");
    run.cache = runtime_install_place(places, "cache");
    run.environment = environment;
    run.platform = runtime_platform_key();
    if (run.cache != NULL && run.state != NULL && !runtime_restore_starter(run.cache, run.state)) {
        return 0;
    }
    run.draft = run.cache == NULL ? NULL : runtime_read_active_set(run.cache, &out_of_memory);
    int is_finished = member(run.draft, RUNTIME_UNFINISHED) == NULL;
    int finished = !out_of_memory && (is_finished || finish_set(&run, scope, refusal));
    cJSON_Delete(run.draft);
    return finished;
}
