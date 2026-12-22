#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "host_run_session.h"
#include "allocation.h"

#include <math.h>
#include <string.h>

#include <weivel/host.h>

#include "alive_stamp.h"
#include "cache_refusal.h"
#include "crossing_check.h"
#include "json_members.h"
#include "json_service.h"
#include "pause.h"
#include "process_alive.h"
#include "processes.h"
#include "processes_ready.h"
#include "session_layers.h"
#include "thread.h"

#if defined(_WIN32)
#include <process.h>
#define current_process_id() _getpid()
#else
#include <unistd.h>
#define current_process_id() getpid()
#endif

#define POLL_MILLISECONDS 20
/** How long a run waits for the one before it to give up its port and files, past which it takes its chance. */
#define PREDECESSOR_MILLISECONDS 5000.0
/** How many looks in a row must find an exporter's process unstamped before its process id counts as another's. */
#define LOOKS_BEFORE_LOST 20
/** What a look counts for that finds the exporter's record gone, so two of them settle it. */
#define RECORD_GONE_LOOKS 10
#define LAUNCH_FIX "start the loader again with spisor-host launch"
#define CONTRACT_FIX                                                                                          \
    "update or reinstall the plugins and the libraries they share, so both layers hold the same versions, then " \
    "start the loader again with spisor-host launch"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static const char *state_of(const runtime_host_run *run) {
    return runtime_json_text(member(run->started, "places"), "state");
}

static const cJSON *planned_crossings(const runtime_host_run *run) {
    return member(member(run->started, "plan"), "crossings");
}

const cJSON *runtime_run_crossings(const runtime_host_run *run) {
    return run->uncrossed ? NULL : planned_crossings(run);
}

const cJSON *runtime_run_session(const runtime_host_run *run) {
    return member(planned_crossings(run), "session");
}

int runtime_run_uncrossed(runtime_host_run *run) {
    cJSON *session = cJSON_GetObjectItemCaseSensitive(planned_crossings(run), "session");
    run->uncrossed = 1;
    return session == NULL || cJSON_AddTrueToObject(session, "uncrossed") != NULL;
}

void runtime_publish_run_refusal(const runtime_host_run *run, const char *message, const char *fix) {
    runtime_processes_publication publication = {state_of(run), run->run_id, (double)current_process_id(), NULL, message,
                                                 fix, 0, runtime_run_session(run), NULL};
    cJSON *unpublished = NULL;
    if (run->mode == WEIVEL_STANDARD_HOST_SERVE && !run->in_process) {
        runtime_processes_ready(&publication, &unpublished);
        cJSON_Delete(unpublished);
    }
}

/** Whether the process that wrote record still runs and is another than this one. */
static int is_another_running(const cJSON *record) {
    double pid = runtime_number_or_nan(record, "pid");
    return !isnan(pid) && pid != (double)current_process_id() && runtime_process_is_alive(pid);
}

/** @implNote A run that ends takes its ready record away once its plugins gave up what they held, before it exits. */
static int awaits_predecessor(const runtime_host_run *run) {
    double until = runtime_clock_milliseconds() + PREDECESSOR_MILLISECONDS;
    int out_of_memory = 0;
    int waits = 1;
    while (waits && !out_of_memory) {
        cJSON *record = runtime_read_ready_record(state_of(run), run->run_id, &out_of_memory);
        waits = is_another_running(record) && runtime_clock_milliseconds() < until;
        cJSON_Delete(record);
        if (waits) {
            runtime_pause_milliseconds(POLL_MILLISECONDS);
        }
    }
    return !out_of_memory;
}

static int published_planned(const runtime_host_run *run, cJSON **refusal) {
    runtime_processes_publication publication = {state_of(run), run->run_id, (double)current_process_id(), NULL, NULL,
                                                 NULL, 1, runtime_run_session(run), NULL};
    return runtime_processes_ready(&publication, refusal);
}

/** A refusal naming the layer that imports and the one it waited on, and why that one did not start. */
static cJSON *exporter_refusal(const runtime_host_run *run, const char *language, const cJSON *import, const char *why,
                               const char *fix) {
    const char *parts[8] = {"the ", language, " layer of ", run->host_id, " imports from its ",
                            runtime_json_text(import, "layer"), " layer, which did not start: ", why};
    return runtime_cache_refusal(parts, 8, fix == NULL ? LAUNCH_FIX : fix);
}

/** Whether record is of the very run of the exporter that listens where import connects. */
static int listens_for(const cJSON *record, const cJSON *import) {
    const char *listens = runtime_json_text(member(record, "session"), "listens");
    return listens != NULL && strcmp(listens, runtime_json_text(import, "endpoint")) == 0;
}

/** How a look at an exporter that is starting found it. */
typedef enum exporter_state { EXPORTER_STARTING, EXPORTER_READY, EXPORTER_FAILED } exporter_state;

static exporter_state exporter_of(const runtime_host_run *run, const char *language, const cJSON *import,
                                  const cJSON *record, cJSON **refusal) {
    const char *refused = runtime_json_text(record, "refused");
    if (!listens_for(record, import)) {
        return EXPORTER_STARTING;
    }
    if (refused != NULL) {
        *refusal = exporter_refusal(run, language, import, refused, runtime_json_text(record, "fix"));
        return EXPORTER_FAILED;
    }
    if (!runtime_process_is_alive(runtime_number_or_nan(record, "pid"))) {
        *refusal = exporter_refusal(run, language, import, "it ended before it was ready", NULL);
        return EXPORTER_FAILED;
    }
    return cJSON_IsTrue(member(record, "planned")) ? EXPORTER_STARTING : EXPORTER_READY;
}

/** Whether anyone still holds the run, stamping it alive for whoever looks; one that cannot tell says yes. */
static int is_still_held(const runtime_host_run *run) {
    runtime_processes_prune_request prune = {state_of(run), run->run_id, (double)current_process_id(), NULL, 0, 0};
    cJSON *failure = NULL;
    cJSON *pruned = runtime_processes_prune(&prune, &failure);
    int held = !cJSON_IsTrue(member(pruned, "exit"));
    cJSON_Delete(failure);
    cJSON_Delete(pruned);
    return held;
}

/** Waits for the exporter of import and keeps its process beside it, for the watch to know it by. */
static int is_exporter_ready(const runtime_host_run *run, const char *language, cJSON *import, cJSON **refusal) {
    double looked = runtime_clock_milliseconds();
    exporter_state found = EXPORTER_STARTING;
    int out_of_memory = 0;
    double pid = NAN;
    while (found == EXPORTER_STARTING && !out_of_memory) {
        cJSON *record = runtime_read_ready_record(state_of(run), runtime_json_text(import, "identity"), &out_of_memory);
        found = out_of_memory ? EXPORTER_FAILED : exporter_of(run, language, import, record, refusal);
        pid = runtime_number_or_nan(record, "pid");
        cJSON_Delete(record);
        if (found == EXPORTER_STARTING && runtime_clock_milliseconds() - looked >= RUNTIME_SESSION_WATCH_MILLISECONDS) {
            looked = runtime_clock_milliseconds();
            if (!is_still_held(run)) {
                *refusal = exporter_refusal(run, language, import, "the launch that started them gave up waiting", NULL);
                found = EXPORTER_FAILED;
            }
        }
        if (found == EXPORTER_STARTING) {
            runtime_pause_milliseconds(POLL_MILLISECONDS);
        }
    }
    return found == EXPORTER_READY && cJSON_AddNumberToObject(import, "pid", pid) != NULL;
}

int runtime_run_meets_session(runtime_host_run *run, const char *language, cJSON **refusal) {
    const cJSON *crossings = runtime_run_crossings(run);
    cJSON *import;
    int met = (crossings == NULL || awaits_predecessor(run)) && published_planned(run, refusal);
    cJSON_ArrayForEach(import, member(crossings, "imports")) {
        met = met && is_exporter_ready(run, language, import, refusal);
    }
    return met;
}

static char *missing_text(const runtime_host_run *run, const cJSON *missing, const char *consequence) {
    const char *parts[9] = {run->run_id, " finds no provider of ", runtime_json_text(missing, "capability"), " in the ",
                            runtime_json_text(missing, "layer"), " layer of ", run->host_id, consequence,
                            runtime_json_text(missing, "why")};
    return runtime_cache_text(parts, 9);
}

static cJSON *missing_refusal(const runtime_host_run *run, const cJSON *missing) {
    char *text = missing_text(run, missing, ", which its plugins cannot do without: ");
    cJSON *refusal = text == NULL ? NULL : runtime_refusal(text, CONTRACT_FIX);
    spisor_memory_release(text);
    return refusal;
}

static int add_warning(const runtime_host_run *run, cJSON **warnings, const cJSON *missing) {
    char *text = missing_text(run, missing, ", so its plugins use only the providers beside them: ");
    *warnings = *warnings == NULL ? cJSON_CreateArray() : *warnings;
    cJSON *warning = text == NULL || *warnings == NULL ? NULL : cJSON_CreateString(text);
    int added = warning != NULL && cJSON_AddItemToArray(*warnings, warning);
    if (!added) {
        cJSON_Delete(warning);
    }
    spisor_memory_release(text);
    return added;
}

/** Every capability the run was planned to import, each missing for want of a program that carries it. */
static cJSON *uncarried(const cJSON *crossings) {
    cJSON *missing = cJSON_CreateArray();
    const cJSON *import;
    cJSON_ArrayForEach(import, member(crossings, "imports")) {
        const cJSON *capability;
        cJSON_ArrayForEach(capability, member(import, "capabilities")) {
            cJSON *each = missing == NULL ? NULL : cJSON_CreateObject();
            int added = each != NULL && runtime_json_add_text(each, "layer", runtime_json_text(import, "layer")) &&
                        runtime_json_add_text(each, "capability", capability->valuestring) &&
                        runtime_json_add_text(each, "why", "its host program is too old to call into another layer") &&
                        cJSON_AddItemToArray(missing, each);
            if (!added) {
                cJSON_Delete(each);
                cJSON_Delete(missing);
                missing = NULL;
            }
        }
    }
    return missing;
}

int runtime_run_crosses(const runtime_host_run *run, cJSON **warnings, cJSON **refusal) {
    const cJSON *crossings = planned_crossings(run);
    const cJSON *each;
    *warnings = NULL;
    if (cJSON_GetArraySize(member(crossings, "imports")) == 0) {
        return 1;
    }
    cJSON *missing = run->uncrossed ? uncarried(crossings) : runtime_missing_crossings(crossings, run->libraries);
    int crosses = missing != NULL;
    cJSON_ArrayForEach(each, missing) {
        if (crosses && cJSON_IsTrue(member(each, "required"))) {
            *refusal = missing_refusal(run, each);
            crosses = 0;
        }
        crosses = crosses && add_warning(run, warnings, each);
    }
    cJSON_Delete(missing);
    if (!crosses) {
        cJSON_Delete(*warnings);
        *warnings = NULL;
    }
    return crosses;
}

/** What one look at the exporter of import counts for: 0 while it runs, LOOKS_BEFORE_LOST once it is surely gone. */
static unsigned missing_looks(const runtime_host_run *run, const cJSON *import) {
    const char *identity = runtime_json_text(import, "identity");
    int out_of_memory = 0;
    runtime_session_layer layer;
    if (!runtime_process_is_alive(runtime_number_or_nan(import, "pid"))) {
        return LOOKS_BEFORE_LOST;
    }
    cJSON *record = runtime_read_ready_record(state_of(run), identity, &out_of_memory);
    int listens = listens_for(record, import);
    cJSON_Delete(record);
    if (!listens) {
        return out_of_memory ? 0 : RECORD_GONE_LOOKS;
    }
    if (!runtime_read_session_layer(state_of(run), identity, &layer)) {
        return 0;
    }
    int stamped = layer.pid == runtime_number_or_nan(import, "pid");
    runtime_free_session_layer(&layer);
    return stamped ? 0 : 1;
}

static int is_replaced(const runtime_host_run *run) {
    runtime_session_layer layer;
    if (!runtime_read_session_layer(state_of(run), run->run_id, &layer)) {
        return 0;
    }
    int replaced = !isnan(layer.pid) && layer.pid != (double)current_process_id();
    runtime_free_session_layer(&layer);
    return replaced;
}

/**
 * @implNote A process id outlives its process when another takes it, and a machine that slept finds every stamp old
 * for a moment, so an exporter whose process runs is lost only after LOOKS_BEFORE_LOST looks without a stamp of it.
 */
runtime_session_change runtime_run_watches_session(runtime_host_run *run, const char **lost) {
    const cJSON *import;
    unsigned most = 0;
    cJSON_ArrayForEach(import, member(runtime_run_crossings(run), "imports")) {
        unsigned looks = missing_looks(run, import);
        if (looks > most) {
            most = looks;
            *lost = runtime_json_text(import, "layer");
        }
    }
    run->missing_looks = most == 0 ? 0 : run->missing_looks + most;
    if (run->missing_looks >= LOOKS_BEFORE_LOST) {
        return RUNTIME_SESSION_LOST;
    }
    return is_replaced(run) ? RUNTIME_SESSION_REPLACED : RUNTIME_SESSION_KEPT;
}

int runtime_is_run_needed(const runtime_host_run *run) {
    const cJSON *crossings = runtime_run_crossings(run);
    const char *endpoint = runtime_json_text(member(crossings, "session"), "listens");
    const cJSON *importer;
    cJSON_ArrayForEach(importer, member(crossings, "importers")) {
        if (runtime_imports_from(state_of(run), importer->valuestring, endpoint)) {
            return 1;
        }
    }
    return 0;
}
