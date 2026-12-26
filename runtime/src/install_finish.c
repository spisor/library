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

#define UNLOCKED "the registry lock under the state folder could not be taken"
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
    /** The set in use as read under the registry lock, which the shared parts are done from. */
    cJSON *set;
    /** Whether the shared part at hand was done. */
    int is_part_done;
} finishing;

/** What the set in use keeps by now of the shared part name; NULL when nothing is left of it. */
static cJSON *kept(const finishing *finish, const char *name) {
    return member(member(finish->set, RUNTIME_UNFINISHED), name);
}

/** Notes that the part at hand is done; 1. */
static int part_done(finishing *finish) {
    finish->is_part_done = 1;
    return 1;
}

/** Reports refusal under id, what it is about staying for a later start; 0 when memory runs out. */
static int refuse(finishing *finish, const char *id, cJSON *refusal) {
    finish->finished->is_refused = 1;
    return refusal != NULL && runtime_install_report_refusal(finish->run->report, id, refusal);
}

static int record_sources(finishing *finish) {
    cJSON *refusal = NULL;
    return runtime_install_record_sources(&finish->settings, kept(finish, "sources"), &refusal)
               ? part_done(finish)
               : refuse(finish, "catalog", refusal);
}

/** @implNote One write enables every plugin, so a reader finds all of them enabled or none. */
static int enable_plugins(finishing *finish) {
    const cJSON *enabling = kept(finish, "enable");
    cJSON *refusal = NULL;
    if (cJSON_GetArraySize(enabling) > 0 &&
        !runtime_install_enable_plugins(&finish->settings, enabling, "portable", NULL, &refusal)) {
        return refuse(finish, enabling->child->valuestring, refusal);
    }
    int reported = part_done(finish);
    const cJSON *id;
    cJSON_ArrayForEach(id, enabling) {
        reported = reported && runtime_install_add_text(member(finish->run->report, "enabled"), id->valuestring);
    }
    return reported;
}

static int use_javascript(finishing *finish) {
    const cJSON *found = kept(finish, "javascript");
    cJSON *refusal = NULL;
    return runtime_use_javascript(finish->run->cache, found, &refusal)
               ? part_done(finish)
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
    return !names(kept(finish, RUNTIME_UNFINISHED_LOADERS), item->string) &&
           !names(kept(finish, RUNTIME_UNFINISHED_BACKGROUND), item->string) &&
           !runtime_is_native_host_installed(finish->run->cache, item->string, runtime_json_text(item, "version"),
                                             out_of_memory);
}

/** The version of every item in use that is no host with references of its own; NULL when memory runs out. */
static cJSON *versions_of(const finishing *finish) {
    cJSON *versions = cJSON_CreateObject();
    const cJSON *item;
    cJSON_ArrayForEach(item, member(finish->set, "items")) {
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
    const char *version = runtime_active_version(finish->set, RUNTIME_ECOSYSTEM_HOST_ID);
    cJSON *versions = versions_of(finish);
    cJSON *refusal = NULL;
    int registered = versions != NULL &&
                     (version == NULL || runtime_install_register_own_host(run->places, RUNTIME_ECOSYSTEM_HOST_ID,
                                                                          version, NULL, 1, &refusal)) &&
                     runtime_install_replace_run_held(run->state, RUNTIME_ECOSYSTEM_HOST_ID, versions, &refusal);
    cJSON_Delete(versions);
    return registered ? part_done(finish)
                      : refuse(finish, RUNTIME_ECOSYSTEM_HOST_ID, refusal);
}

/** A part that is no host's: every finisher does it, holding the registry lock. */
typedef struct shared_part {
    const char *name;
    int (*finish)(finishing *finish);
} shared_part;

static const shared_part SHARED_PARTS[] = {{"sources", record_sources},
                                           {"enable", enable_plugins},
                                           {"javascript", use_javascript},
                                           {RUNTIME_UNFINISHED_OWN_HOST, register_ecosystem_host}};

/** Does each shared part the set in use still keeps, and takes it out; 0 when memory runs out. */
static int finish_kept_parts(finishing *finish, int *is_changed) {
    for (size_t index = 0; index < sizeof SHARED_PARTS / sizeof SHARED_PARTS[0]; index++) {
        const shared_part *part = &SHARED_PARTS[index];
        finish->is_part_done = 0;
        if (kept(finish, part->name) != NULL && !part->finish(finish)) {
            return 0;
        }
        if (finish->is_part_done) {
            runtime_take_out_part(finish->set, part->name);
            *is_changed = 1;
        }
    }
    return 1;
}

static int is_report_taken(const runtime_install_run *run) {
    return run->take_report == NULL || run->take_report(run->taker);
}

static int finish_shared_held(finishing *finish) {
    int out_of_memory = 0;
    int is_changed = 0;
    char *problem = NULL;
    finish->set = runtime_read_active_set(finish->run->cache, &out_of_memory);
    int finished = !out_of_memory && finish_kept_parts(finish, &is_changed) &&
                   (!is_changed || is_report_taken(finish->run));
    if (finished && is_changed && !runtime_replace_active_set(finish->run->cache, finish->set, &problem)) {
        finished = problem != NULL &&
                   refuse(finish, RUNTIME_ECOSYSTEM_HOST_ID, runtime_refusal(problem, STATE_FIX));
    }
    spisor_memory_release(problem);
    cJSON_Delete(finish->set);
    finish->set = NULL;
    return finished;
}

/**
 * Does the shared parts under one hold of the registry lock, under which an install switches too, from what the set in
 * use keeps then: whoever was held does neither what an update replaced nor less than what a plugin added since needs.
 */
static int finish_shared(finishing *finish) {
    spisor_lock *guard = NULL;
    spisor_status locked = runtime_hosts_lock(finish->run->state, &guard);
    if (locked != SPISOR_OK) {
        return locked != SPISOR_OUT_OF_MEMORY &&
               refuse(finish, RUNTIME_ECOSYSTEM_HOST_ID, runtime_refusal(UNLOCKED, STATE_FIX));
    }
    int finished = finish_shared_held(finish);
    spisor_unlock(guard);
    return finished;
}

typedef int (*finish_row)(runtime_install_run *run, const cJSON *row, int *done);

/** Does step for each row of the unfinished member name, which reports what it refuses. */
static int finish_each(finishing *finish, const char *name, finish_row step) {
    const cJSON *row;
    cJSON *did = member(finish->finished->done, name);
    int finished = 1;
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

/**
 * The rows done, none so far; NULL when memory runs out.
 *
 * @implNote Made before anything is done, since the shared parts may be all there is, and nothing may fail once they
 * are taken out.
 */
static cJSON *no_rows(void) {
    cJSON *done = cJSON_CreateObject();
    if (done == NULL || cJSON_AddArrayToObject(done, RUNTIME_UNFINISHED_LOADERS) == NULL ||
        cJSON_AddArrayToObject(done, RUNTIME_UNFINISHED_BACKGROUND) == NULL ||
        cJSON_AddArrayToObject(done, RUNTIME_UNFINISHED_NATIVE_HOSTS) == NULL) {
        cJSON_Delete(done);
        return NULL;
    }
    return done;
}

/** @implNote Node comes before the hosts, whose first start needs it as soon as their commands stand. */
int runtime_finish_steps(runtime_install_run *run, const cJSON *unfinished, runtime_finish_scope scope,
                         runtime_finished *finished) {
    char *home = runtime_install_own_home(run->state, RUNTIME_ECOSYSTEM_HOST_ID);
    finishing finish = {run, {home, run->portable, run->state}, unfinished, finished, NULL, 0};
    finished->done = no_rows();
    finished->is_refused = 0;
    int is_finished = home != NULL && finished->done != NULL && finish_shared(&finish) &&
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
                       : runtime_refusal(UNLOCKED, STATE_FIX);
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

static int finish_set(runtime_install_run *run, runtime_finish_scope scope, cJSON **hosts, cJSON **refusal) {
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
    if (hosts != NULL) {
        *hosts = cJSON_DetachItemFromObjectCaseSensitive(run->report, "loaders");
    }
    cJSON_Delete(finished.done);
    cJSON_Delete(run->report);
    return is_finished;
}

int runtime_finish_install(const cJSON *places, const cJSON *environment, runtime_finish_scope scope,
                           cJSON **hosts, cJSON **refusal) {
    runtime_install_run run;
    int out_of_memory = 0;
    memset(&run, 0, sizeof run);
    *refusal = NULL;
    if (hosts != NULL) {
        *hosts = NULL;
    }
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
    int finished = !out_of_memory && (is_finished || finish_set(&run, scope, hosts, refusal));
    cJSON_Delete(run.draft);
    return finished;
}
