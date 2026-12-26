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
#include "json_members.h"
#include "json_service.h"
#include "platform_key.h"

#define STATE_FIX "check that SPISOR_STATE and SPISOR_CACHE name writable folders, then run spisor-host update"

static cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

/** One finish: the run, spisor-host's settings, and what a later start has to try again. */
typedef struct finishing {
    runtime_install_run *run;
    runtime_install_settings settings;
    const cJSON *unfinished;
    cJSON *left;
} finishing;

/** Reports refusal under id and keeps the unfinished member name for a later start; 0 when memory runs out. */
static int keep_refused(finishing *finish, const char *name, const char *id, cJSON *refusal) {
    return refusal != NULL && runtime_install_report_refusal(finish->run->report, id, refusal) &&
           runtime_install_copy_into(finish->left, name, member(finish->unfinished, name));
}

static int record_sources(finishing *finish) {
    const cJSON *sources = member(finish->unfinished, "sources");
    cJSON *refusal = NULL;
    return sources == NULL || runtime_install_record_sources(&finish->settings, sources, &refusal) ||
           keep_refused(finish, "sources", "catalog", refusal);
}

/** @implNote One write enables every plugin, so a reader finds all of them enabled or none. */
static int enable_plugins(finishing *finish) {
    const cJSON *enabling = member(finish->unfinished, "enable");
    cJSON *refusal = NULL;
    if (cJSON_GetArraySize(enabling) == 0) {
        return 1;
    }
    if (!runtime_install_enable_plugins(&finish->settings, enabling, "portable", NULL, &refusal)) {
        return keep_refused(finish, "enable", enabling->child->valuestring, refusal);
    }
    int reported = 1;
    const cJSON *id;
    cJSON_ArrayForEach(id, enabling) {
        reported = reported && runtime_install_add_text(member(finish->run->report, "enabled"), id->valuestring);
    }
    return reported;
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

/** The version of every item in use that is no host with references of its own; NULL when memory runs out. */
static cJSON *versions_of(const finishing *finish) {
    cJSON *versions = cJSON_CreateObject();
    const cJSON *item;
    cJSON_ArrayForEach(item, member(finish->run->draft, "items")) {
        int is_own = !names(member(finish->unfinished, "loaders"), item->string) &&
                     !names(member(finish->unfinished, "background"), item->string);
        if (versions != NULL && is_own &&
            !runtime_install_copy_into(versions, item->string, member(item, "version"))) {
            cJSON_Delete(versions);
            versions = NULL;
        }
    }
    return versions;
}

/** @implNote Tried again by every start while anything is left, so a refusal here keeps no member of its own. */
static int register_ecosystem_host(finishing *finish) {
    runtime_install_run *run = finish->run;
    const char *version = runtime_active_version(run->draft, RUNTIME_ECOSYSTEM_HOST_ID);
    cJSON *versions = versions_of(finish);
    cJSON *refusal = NULL;
    int registered = versions != NULL &&
                     (version == NULL || runtime_install_register_own_host(run->places, RUNTIME_ECOSYSTEM_HOST_ID,
                                                                          version, NULL, &refusal)) &&
                     runtime_install_replace_run(run->state, RUNTIME_ECOSYSTEM_HOST_ID, versions, &refusal);
    cJSON_Delete(versions);
    return registered || (keep_refused(finish, "loaders", RUNTIME_ECOSYSTEM_HOST_ID, refusal) &&
                          (member(finish->left, "loaders") != NULL ||
                           cJSON_AddArrayToObject(finish->left, "loaders") != NULL));
}

typedef int (*finish_row)(runtime_install_run *run, const cJSON *row, int *done);

/** Does step for each row of the unfinished member name, keeping the rows refused. */
static int finish_each(finishing *finish, const char *name, finish_row step) {
    const cJSON *row;
    cJSON *refused = cJSON_CreateArray();
    int finished = refused != NULL;
    cJSON_ArrayForEach(row, member(finish->unfinished, name)) {
        int done = 0;
        finished = finished && step(finish->run, row, &done);
        if (finished && !done) {
            cJSON *kept = cJSON_Duplicate(row, 1);
            finished = kept != NULL && cJSON_AddItemToArray(refused, kept);
        }
    }
    if (!finished || cJSON_GetArraySize(refused) == 0) {
        cJSON_Delete(refused);
        return finished;
    }
    cJSON_DeleteItemFromObjectCaseSensitive(finish->left, name);
    return runtime_add_owned(finish->left, name, refused);
}

static int use_javascript(finishing *finish) {
    const cJSON *found = member(finish->unfinished, "javascript");
    cJSON *refusal = NULL;
    return found == NULL || runtime_use_javascript(finish->run->cache, found, &refusal) ||
           keep_refused(finish, "javascript", "node", refusal);
}

/** Adds what a kept step needs beside its own member: the origins and the approved names a loader registers with. */
static int keep_beside(finishing *finish) {
    return finish->left->child == NULL ||
           (runtime_install_copy_into(finish->left, "applications", member(finish->unfinished, "applications")) &&
            runtime_install_copy_into(finish->left, "approvedCommands", member(finish->unfinished,
                                                                               "approvedCommands")));
}

/** @implNote Node comes before the loaders, whose first start needs it as soon as their commands stand. */
int runtime_finish_steps(runtime_install_run *run, const cJSON *unfinished, cJSON **left) {
    char *home = runtime_install_own_home(run->state, RUNTIME_ECOSYSTEM_HOST_ID);
    finishing finish = {run, {home, run->portable, run->state}, unfinished, cJSON_CreateObject()};
    int finished = home != NULL && finish.left != NULL && record_sources(&finish) && enable_plugins(&finish) &&
                   use_javascript(&finish) && register_ecosystem_host(&finish) &&
                   finish_each(&finish, "loaders", runtime_install_finish_loader) &&
                   finish_each(&finish, "background", runtime_install_finish_background) && keep_beside(&finish);
    int is_left = finished && finish.left->child != NULL;
    *left = is_left ? finish.left : NULL;
    if (!is_left) {
        cJSON_Delete(finish.left);
    }
    spisor_memory_release(home);
    return finished;
}

/** Has set keep left in the place of unfinished; 1 also when it keeps something else by now. */
static int settle_locked(const runtime_install_run *run, const cJSON *unfinished, const cJSON *left, char **problem) {
    int out_of_memory = 0;
    cJSON *set = runtime_read_active_set(run->cache, &out_of_memory);
    int settled = !out_of_memory;
    if (settled && cJSON_Compare(member(set, "unfinished"), unfinished, 1) && !cJSON_Compare(left, unfinished, 1)) {
        cJSON_DeleteItemFromObjectCaseSensitive(set, "unfinished");
        settled = runtime_install_copy_into(set, "unfinished", left) &&
                  runtime_replace_active_set(run->cache, set, problem);
    }
    cJSON_Delete(set);
    return settled;
}

int runtime_settle_unfinished(const runtime_install_run *run, const cJSON *unfinished, const cJSON *left,
                              cJSON **refusal) {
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
    int settled = settle_locked(run, unfinished, left, &problem);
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

static int finish_set(runtime_install_run *run, cJSON **refusal) {
    const cJSON *unfinished = member(run->draft, "unfinished");
    cJSON *left = NULL;
    run->approved_commands = member(unfinished, "approvedCommands");
    run->report = runtime_install_new_report();
    const cJSON *applications = member(unfinished, "applications");
    if (applications != NULL) {
        cJSON_DeleteItemFromObjectCaseSensitive(run->report, "applications");
    }
    int finished = run->report != NULL && runtime_install_copy_into(run->report, "applications", applications) &&
                   runtime_finish_steps(run, unfinished, &left) &&
                   runtime_settle_unfinished(run, unfinished, left, refusal);
    if (finished && left != NULL) {
        *refusal = first_refusal(run->report);
        finished = 0;
    }
    cJSON_Delete(left);
    cJSON_Delete(run->report);
    return finished;
}

int runtime_finish_install(const cJSON *places, const cJSON *environment, cJSON **refusal) {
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
    int is_finished = member(run.draft, "unfinished") == NULL;
    int finished = !out_of_memory && (is_finished || finish_set(&run, refusal));
    cJSON_Delete(run.draft);
    return finished;
}
