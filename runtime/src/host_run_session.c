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
#include "hosts_session.h"
#include "json_members.h"
#include "json_service.h"
#include "pause.h"
#include "process_alive.h"
#include "processes.h"
#include "processes_ready.h"
#include "record_head.h"
#include "kept_format.h"
#include "session_layers.h"
#include "session_repairs.h"
#include "session_wire.h"
#include "thread.h"

#if defined(_WIN32)
#include <process.h>
#define current_process_id() _getpid()
#else
#include <unistd.h>
#define current_process_id() getpid()
#endif

#define POLL_MILLISECONDS 20
/** How long a run waits for the one before it to finish and give up its port and files, past which it ends it. */
#define PREDECESSOR_MILLISECONDS 10000.0
/** How long an ended process may take to be gone. */
#define ENDING_MILLISECONDS 2000.0
/** How many looks in a row a run that cannot do without a lost layer waits to hear that a launch repairs it. */
#define LOOKS_BEFORE_UNREPAIRED 3
/** How many looks in a row must find an exporter's process unstamped before its process id counts as another's. */
#define LOOKS_BEFORE_LOST 20
/** What a look counts for that finds the exporter's record gone, so two of them settle it. */
#define RECORD_GONE_LOOKS 10
#define LAUNCH_FIX "start the loader again with spisor-host launch"
#define APPLICATION_FIX "start the application again"
#define CONTRACT_FIX                                                                                          \
    "update or reinstall the plugins and the libraries they share, so both layers hold the same versions, then "

static cJSON *member_of(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static const cJSON *member(const cJSON *object, const char *name) {
    return member_of(object, name);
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

int runtime_is_run_replaceable(const runtime_host_run *run) {
    return runtime_run_crossings(run) != NULL ||
           cJSON_IsTrue(member(member(run->started, "plan"), "replaceable"));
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
                                                 fix, 0, runtime_run_session(run), NULL, 0, 0};
    cJSON *unpublished = NULL;
    if (run->mode == WEIVEL_STANDARD_HOST_SERVE && !run->in_process) {
        runtime_processes_ready(&publication, &unpublished);
        cJSON_Delete(unpublished);
    }
}

/** Whether the process that wrote record still runs and is another than this one. */
static int is_another_running(const cJSON *record) {
    double pid = runtime_number_or_nan(record, "pid");
    return !isnan(pid) && pid != (double)current_process_id() && runtime_is_writer_running(record);
}

/**
 * Whether the run before this one still runs, where either crosses into other layers, as only those are replaced. A newer
 * version's run is never ended: this one is refused as it publishes its plan.
 */
static int is_predecessor_running(const runtime_host_run *run, const cJSON *record) {
    return runtime_is_known_format(record) && is_another_running(record) && (runtime_is_run_replaceable(run) || member(record, "session") != NULL);
}

/**
 * Waits milliseconds for the run before this one to end: 1 once it did, 0 while it runs, the process that wrote its
 * record then ended when ends is set, -1 when memory runs out.
 *
 * @implNote A run that ends takes its ready record away once its plugins gave up what they held, before it exits.
 */
static int is_predecessor_gone(const runtime_host_run *run, double milliseconds, int ends) {
    double until = runtime_clock_milliseconds() + milliseconds;
    int out_of_memory = 0;
    int runs = 1;
    int waits = 1;
    while (waits) {
        cJSON *record = runtime_read_ready_record(state_of(run), run->run_id, &out_of_memory);
        runs = is_predecessor_running(run, record);
        waits = runs && !out_of_memory && runtime_clock_milliseconds() < until;
        if (runs && !waits && ends) {
            runtime_end_process(runtime_number_or_nan(record, "pid"), runtime_number_or_nan(record, "started"));
        }
        cJSON_Delete(record);
        if (waits) {
            runtime_pause_milliseconds(POLL_MILLISECONDS);
        }
    }
    return out_of_memory ? -1 : !runs;
}

/** Waits for the run before this one to end, ending one that does not; 0 when memory runs out. */
static int awaits_predecessor(const runtime_host_run *run) {
    int gone = is_predecessor_gone(run, PREDECESSOR_MILLISECONDS, 1);
    return gone == 0 ? is_predecessor_gone(run, ENDING_MILLISECONDS, 0) >= 0 : gone > 0;
}

static int published_planned(const runtime_host_run *run, cJSON **refusal) {
    runtime_processes_publication publication = {state_of(run), run->run_id, (double)current_process_id(), NULL, NULL,
                                                 NULL, 1, runtime_run_session(run), NULL, 0, 0};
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
    if (runtime_is_newer_running(record)) {
        *refusal = exporter_refusal(run, language, import, "a newer version runs it", RUNTIME_NEWER_FORMAT_FIX);
        return EXPORTER_FAILED;
    }
    if (!listens_for(record, import)) {
        return EXPORTER_STARTING;
    }
    if (refused != NULL) {
        *refusal = exporter_refusal(run, language, import, refused, runtime_json_text(record, "fix"));
        return EXPORTER_FAILED;
    }
    if (!runtime_is_writer_running(record)) {
        *refusal = exporter_refusal(run, language, import, "it ended before it was ready", NULL);
        return EXPORTER_FAILED;
    }
    return cJSON_IsTrue(member(record, "planned")) ? EXPORTER_STARTING : EXPORTER_READY;
}

/** Why nobody waits for the run any more; NULL while it is held, stamping it alive then, and when that cannot be told. */
static const char *reason_to_stop(const runtime_host_run *run) {
    runtime_processes_prune_request prune = {state_of(run), run->run_id, (double)current_process_id(), NULL, 0, 0};
    cJSON *failure = NULL;
    cJSON *pruned = runtime_processes_prune(&prune, &failure);
    const char *reason = !cJSON_IsTrue(member(pruned, "exit"))      ? NULL
                         : cJSON_IsTrue(member(pruned, "replaced")) ? "a newer start took the place of this one"
                                                                    : "the launch that started them gave up waiting";
    cJSON_Delete(failure);
    cJSON_Delete(pruned);
    return reason;
}

/** Whether record is of a run of import's exporter that listens where import connects and still runs. */
static int is_exporter_running(const cJSON *record, const cJSON *import) {
    return listens_for(record, import) && runtime_is_writer_running(record);
}

/** Waits for the exporter of import and keeps its process beside it, for the watch to know it by. */
static int is_exporter_ready(const runtime_host_run *run, const char *language, cJSON *import, cJSON **refusal) {
    double looked = runtime_clock_milliseconds();
    exporter_state found = EXPORTER_STARTING;
    int out_of_memory = 0;
    double pid = NAN;
    double started = NAN;
    while (found == EXPORTER_STARTING && !out_of_memory) {
        cJSON *record = runtime_read_ready_record(state_of(run), runtime_json_text(import, "identity"), &out_of_memory);
        found = out_of_memory ? EXPORTER_FAILED : exporter_of(run, language, import, record, refusal);
        pid = runtime_number_or_nan(record, "pid");
        started = runtime_number_or_nan(record, "started");
        if (found == EXPORTER_STARTING && run->in_process && !is_exporter_running(record, import)) {
            *refusal = exporter_refusal(run, language, import, "it does not run", NULL);
            found = EXPORTER_FAILED;
        }
        cJSON_Delete(record);
        if (found == EXPORTER_STARTING && !run->in_process &&
            runtime_clock_milliseconds() - looked >= RUNTIME_SESSION_WATCH_MILLISECONDS) {
            looked = runtime_clock_milliseconds();
            const char *reason = reason_to_stop(run);
            if (reason != NULL) {
                *refusal = exporter_refusal(run, language, import, reason, NULL);
                found = EXPORTER_FAILED;
            }
        }
        if (found == EXPORTER_STARTING) {
            runtime_pause_milliseconds(POLL_MILLISECONDS);
        }
    }
    return found == EXPORTER_READY && cJSON_AddNumberToObject(import, "pid", pid) != NULL &&
           (isnan(started) || cJSON_AddNumberToObject(import, "started", started) != NULL);
}

static void drop_text(cJSON *texts, const char *text) {
    cJSON *each = texts == NULL ? NULL : texts->child;
    while (each != NULL) {
        cJSON *next = each->next;
        if (strcmp(each->valuestring, text) == 0) {
            cJSON_Delete(cJSON_DetachItemViaPointer(texts, each));
        }
        each = next;
    }
}

/** Has the run cross without import, as if its layer had been away when the run was planned. */
static void leave_out(runtime_host_run *run, cJSON *import) {
    cJSON *plan = member_of(run->started, "plan");
    cJSON *crossings = member_of(plan, "crossings");
    cJSON *imports = member_of(crossings, "imports");
    cJSON *session = member_of(crossings, "session");
    const char *endpoint = runtime_json_text(import, "endpoint");
    drop_text(member_of(session, "imports"), endpoint);
    drop_text(member_of(session, "required"), endpoint);
    cJSON_Delete(cJSON_DetachItemViaPointer(imports, import));
    if (imports->child == NULL) {
        cJSON_DeleteItemFromObjectCaseSensitive(plan, "crossings");
    }
}

/**
 * Has a run inside its application cross to the layers that are ready, without those that ended or refused since the
 * wire record was written, as one that is noted there is left out of the plan. 0 when memory runs out.
 */
static int meets_ready_layers(runtime_host_run *run, const char *language) {
    const cJSON *crossings = runtime_run_crossings(run);
    cJSON *import = crossings == NULL ? NULL : member(crossings, "imports")->child;
    while (import != NULL) {
        cJSON *next = import->next;
        cJSON *refusal = NULL;
        int ready = is_exporter_ready(run, language, import, &refusal);
        int is_away = refusal != NULL;
        cJSON_Delete(refusal);
        if (is_away) {
            leave_out(run, import);
        } else if (!ready) {
            return 0;
        }
        import = next;
    }
    return 1;
}

int runtime_run_meets_session(runtime_host_run *run, const char *language, cJSON **refusal) {
    const cJSON *crossings = runtime_run_crossings(run);
    cJSON *import;
    if (run->in_process) {
        return meets_ready_layers(run, language);
    }
    int met = awaits_predecessor(run) && published_planned(run, refusal);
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
    const char *fix = !run->in_process                        ? CONTRACT_FIX LAUNCH_FIX
                      : cJSON_IsTrue(member(missing, "unreached")) ? APPLICATION_FIX
                                                                   : CONTRACT_FIX APPLICATION_FIX;
    cJSON *refusal = text == NULL ? NULL : runtime_refusal(text, fix);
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

/** Whether the run got capability from another layer than the one missing names. */
static int is_served_elsewhere(const cJSON *crossings, const cJSON *all_missing, const cJSON *missing) {
    const char *capability = runtime_json_text(missing, "capability");
    const cJSON *import;
    cJSON_ArrayForEach(import, member(crossings, "imports")) {
        const cJSON *each;
        int serves = 0;
        cJSON_ArrayForEach(each, member(import, "capabilities")) {
            serves = serves || strcmp(each->valuestring, capability) == 0;
        }
        cJSON_ArrayForEach(each, all_missing) {
            serves = serves && (strcmp(runtime_json_text(each, "capability"), capability) != 0 ||
                                strcmp(runtime_json_text(each, "layer"), runtime_json_text(import, "layer")) != 0);
        }
        if (serves) {
            return 1;
        }
    }
    return 0;
}

/** Has what the run publishes name, under name, the start of the exporter it got no answer of; 0 when memory runs out. */
static int note_unheard(const runtime_host_run *run, const char *name, const char *layer) {
    const cJSON *import;
    cJSON *session = cJSON_GetObjectItemCaseSensitive(planned_crossings(run), "session");
    cJSON *known = cJSON_GetObjectItemCaseSensitive(session, name);
    cJSON *unheard = known != NULL ? known : cJSON_AddObjectToObject(session, name);
    int noted = unheard != NULL;
    cJSON_ArrayForEach(import, member(planned_crossings(run), "imports")) {
        const cJSON *started = member(import, "started");
        if (noted && started != NULL && strcmp(runtime_json_text(import, "layer"), layer) == 0) {
            noted = member(unheard, layer) != NULL ||
                    cJSON_AddNumberToObject(unheard, layer, started->valuedouble) != NULL;
        }
    }
    return noted;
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
        int is_required = cJSON_IsTrue(member(each, "required")) &&
                          !(run->in_process && is_served_elsewhere(crossings, missing, each));
        if (crosses && is_required) {
            *refusal = missing_refusal(run, each);
            crosses = 0;
        }
        if (cJSON_IsTrue(member(each, "unreached"))) {
            (void)note_unheard(run, !is_required ? "without" : cJSON_IsTrue(member(each, "own")) ? "unasked" : "unreached",
                               runtime_json_text(each, "layer"));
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

/**
 * What one look at the exporter of import counts for: 0 while it runs, LOOKS_BEFORE_LOST once it is surely gone. A record
 * of the same process this version does not understand tells of no loss.
 */
static unsigned missing_looks(const runtime_host_run *run, const cJSON *import) {
    const char *identity = runtime_json_text(import, "identity");
    int out_of_memory = 0;
    runtime_session_layer layer;
    if (!runtime_is_writer_running(import)) {
        return LOOKS_BEFORE_LOST;
    }
    cJSON *record = runtime_read_ready_record(state_of(run), identity, &out_of_memory);
    int is_unread = !runtime_is_known_format(record) &&
                    runtime_number_or_nan(record, "pid") == runtime_number_or_nan(import, "pid");
    int listens = is_unread || listens_for(record, import);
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

/** The number of import's name counted up by more, from 0 again once more is 0; the old one out of memory. */
static unsigned counted(cJSON *import, const char *name, unsigned more) {
    double before = runtime_number_or_nan(import, name);
    unsigned count = more == 0 ? 0 : (isnan(before) ? 0 : (unsigned)before) + more;
    cJSON *kept = member_of(import, name);
    if (kept != NULL) {
        (void)cJSON_SetNumberValue(kept, count);
    } else if (count > 0) {
        (void)cJSON_AddNumberToObject(import, name, count);
    }
    return count;
}

/**
 * Whether the layer import names is gone.
 *
 * @implNote A process id outlives its process when another takes it, and a machine that slept finds every stamp old
 * for a moment, so an exporter whose process runs is lost only after LOOKS_BEFORE_LOST looks without a stamp of it.
 */
static int is_lost(const runtime_host_run *run, cJSON *import) {
    return cJSON_IsTrue(member(import, "lost")) ||
           counted(import, "missing", missing_looks(run, import)) >= LOOKS_BEFORE_LOST;
}

/** Whether the run can go on without the lost import: nothing needs it, or the launch repairs it or told the user. */
static int goes_on_without(const runtime_host_run *run, cJSON *import) {
    runtime_session_place place = {state_of(run), run->host_id, NULL, NULL};
    int out_of_memory = 0;
    if (cJSON_GetArraySize(member(import, "required")) == 0) {
        return 1;
    }
    cJSON *wire = runtime_session_wire(&place, &out_of_memory);
    int kept = out_of_memory ||
               runtime_is_repair_kept(wire, runtime_json_text(import, "layer"), runtime_clock_milliseconds());
    cJSON_Delete(wire);
    return counted(import, "unrepaired", kept ? 0 : 1) < LOOKS_BEFORE_UNREPAIRED;
}

runtime_session_change runtime_run_watches_session(runtime_host_run *run, const char **lost) {
    runtime_session_change change = RUNTIME_SESSION_KEPT;
    cJSON *import;
    cJSON_ArrayForEach(import, member(runtime_run_crossings(run), "imports")) {
        if (!is_lost(run, import)) {
            continue;
        }
        if (!goes_on_without(run, import)) {
            *lost = runtime_json_text(import, "layer");
            return RUNTIME_SESSION_LOST;
        }
        if (member(import, "lost") == NULL && change == RUNTIME_SESSION_KEPT && cJSON_AddTrueToObject(import, "lost") != NULL) {
            *lost = runtime_json_text(import, "layer");
            change = RUNTIME_SESSION_LESS;
        }
    }
    return is_replaced(run) ? RUNTIME_SESSION_REPLACED : change;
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
