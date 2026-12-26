#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "host_run_progress.h"
#include "allocation.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "refusal_json.h"
#include "boot_restore.h"
#include "catalog_time.h"
#include "definition_support.h"
#include "file_times.h"
#include "held_secrets.h"
#include "host_front_door.h"
#include "host_run_session.h"
#include "session_view.h"
#include "log.h"
#include "platform_key.h"
#include "processes.h"
#include "processes_ready.h"
#include "run_result.h"
#include "scope_host.h"
#include "spisor/definition.h"
#include "updates.h"
#include "json_members.h"

#if defined(_WIN32)
#include <process.h>
#define current_process_id() _getpid()
#else
#include <unistd.h>
#define current_process_id() getpid()
#endif

#define UNHELD_FIX "hold the loader again to run it"
#define ORDER_FIX "call started once after start, tick in a SERVE run after started answered OK, and finished once"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static const cJSON *plan_of(const runtime_host_run *run) {
    return member(run->started, "plan");
}

static const char *state_of(const runtime_host_run *run) {
    return runtime_json_text(member(run->started, "places"), "state");
}

/** Refuses with the message `parts` join, so a plugin's detail is never cut short. */
static spisor_status refuse_joined(spisor_refusal *refusal, const char *const *parts, size_t count, const char *fix) {
    char *message = spisor_joined_text(parts, count);
    spisor_status status = message == NULL ? SPISOR_OUT_OF_MEMORY
                                           : spisor_refuse_as(refusal, SPISOR_REFUSED, message, fix);
    spisor_memory_release(message);
    return status;
}

static spisor_status refuse_out_of_order(spisor_refusal *refusal, const char *detail) {
    return spisor_refuse_as(refusal, SPISOR_REFUSED, detail, ORDER_FIX);
}

static int is_plugin_state(uint32_t state) {
    return state == WEIVEL_STANDARD_HOST_ACTIVATED || state == WEIVEL_STANDARD_HOST_REFUSED ||
           state == WEIVEL_STANDARD_HOST_FAILED;
}

/** Whether the outcomes are one per plugin of the plan, each naming that plugin's manifest and a plugin state. */
static int are_plan_outcomes(const runtime_host_run *run, const weivel_standard_host_outcome *outcomes, size_t count) {
    const cJSON *located = member(run->located, "located");
    const cJSON *plugin;
    size_t index = 0;
    if (count != (size_t)cJSON_GetArraySize(located)) {
        return 0;
    }
    cJSON_ArrayForEach(plugin, located) {
        const weivel_standard_host_outcome *outcome = &outcomes[index++];
        if (outcome->manifest == NULL || strcmp(outcome->manifest, runtime_json_text(plugin, "manifest")) != 0 ||
            !is_plugin_state(outcome->state)) {
            return 0;
        }
    }
    return 1;
}

/** The first plugin of the plan that was not activated, its id in `*plugin_id`, or NULL when every one was. */
static const weivel_standard_host_outcome *first_not_activated(const runtime_host_run *run,
                                                               const weivel_standard_host_outcome *outcomes,
                                                               const char **plugin_id) {
    const cJSON *plugin;
    size_t index = 0;
    cJSON_ArrayForEach(plugin, member(run->located, "located")) {
        const weivel_standard_host_outcome *outcome = &outcomes[index++];
        if (outcome->state != WEIVEL_STANDARD_HOST_ACTIVATED) {
            *plugin_id = runtime_json_text(plugin, "id");
            return outcome;
        }
    }
    return NULL;
}

/**
 * Publishes to the loader's ready record that the SERVE run is ready with `environment` and `warnings` for the user,
 * NULL for none, or that it is `refused`.
 */
static spisor_status publish(const runtime_host_run *run, const cJSON *environment, const cJSON *warnings,
                             const char *refused, const char *fix, spisor_refusal *refusal) {
    cJSON *json_refusal = NULL;
    int asks_entry = 0;
    if (!runtime_front_door_asks_entry(run, &asks_entry)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    runtime_processes_publication publication = {state_of(run), run->run_id, (double)current_process_id(),
                                                 environment, refused, fix, 0,
                                                 runtime_run_session(run), warnings, 0,
                                                 environment != NULL && asks_entry};
    return runtime_processes_ready(&publication, &json_refusal) ? SPISOR_OK
                                                                : runtime_refuse_json(refusal, json_refusal);
}

/**
 * Publishes that the enabled plugin `plugin_id` did not start: a refusal naming it, never an empty environment, since
 * a loader told it is ready would serve the user without what they enabled.
 */
static spisor_status publish_not_started(const runtime_host_run *run, const weivel_standard_host_outcome *outcome,
                                         const char *plugin_id, spisor_refusal *refusal) {
    int has_detail = outcome->detail != NULL && outcome->detail[0] != '\0';
    const char *parts[3] = {plugin_id, " is enabled but did not start: ",
                            has_detail ? outcome->detail : "it is not running"};
    const char *fix_parts[2] = {"fix or disable ", plugin_id};
    char *refused = spisor_joined_text(parts, 3);
    char *fix = refused == NULL ? NULL : spisor_joined_text(fix_parts, 2);
    spisor_status status = fix == NULL ? SPISOR_OUT_OF_MEMORY : publish(run, NULL, NULL, refused, fix, refusal);
    spisor_memory_release(fix);
    spisor_memory_release(refused);
    return status;
}

static spisor_status publish_refused(const runtime_host_run *run, const cJSON *refused, spisor_refusal *refusal) {
    return refused == NULL ? SPISOR_OUT_OF_MEMORY
                           : publish(run, NULL, NULL, runtime_json_text(refused, "message"),
                                     runtime_json_text(refused, "fix"), refusal);
}

/** Adds what the run's start tells the user to *warnings, made when there are none; 0 when memory runs out. */
static int add_notice(const runtime_host_run *run, cJSON **warnings) {
    if (run->notice == NULL) {
        return 1;
    }
    *warnings = *warnings == NULL ? cJSON_CreateArray() : *warnings;
    cJSON *notice = cJSON_CreateString(run->notice);
    if (*warnings == NULL || !cJSON_AddItemToArray(*warnings, notice)) {
        cJSON_Delete(notice);
        return 0;
    }
    return 1;
}

/**
 * Publishes a SERVE run's ready record: ready, with the environment its front door hands the application, when every
 * plugin activated and every layer it imports from offers what its plugins cannot do without, else a refusal naming
 * the first that did not, or why the front door's address cannot be handed.
 */
static spisor_status publish_serving(const runtime_host_run *run, const weivel_standard_host_outcome *outcomes,
                                     spisor_refusal *refusal) {
    const char *plugin_id = NULL;
    const weivel_standard_host_outcome *stopped = first_not_activated(run, outcomes, &plugin_id);
    cJSON *unserved = NULL;
    cJSON *warnings = NULL;
    cJSON *environment;
    spisor_status status;
    if (stopped != NULL) {
        return publish_not_started(run, stopped, plugin_id, refusal);
    }
    if (run->anchored) {
        environment = cJSON_CreateObject();
    } else {
        environment = runtime_run_crosses(run, &warnings, &unserved) && add_notice(run, &warnings)
                          ? runtime_front_door_environment(run, &unserved)
                          : NULL;
    }
    status = environment != NULL ? publish(run, environment, warnings, NULL, NULL, refusal)
                                 : publish_refused(run, unserved, refusal);
    cJSON_Delete(unserved);
    cJSON_Delete(warnings);
    cJSON_Delete(environment);
    return status;
}

void runtime_host_run_fail(runtime_host_run *run) {
    if (run->phase != RUNTIME_HOST_ENDED) {
        run->exit_code = RUNTIME_HOST_EXIT_FAILED;
    }
    run->phase = RUNTIME_HOST_ENDED;
}

static spisor_status failed_unless_ok(runtime_host_run *run, spisor_status status) {
    if (status != SPISOR_OK) {
        runtime_host_run_fail(run);
    }
    return status;
}

/**
 * Writes a warning about the run to the loader's own log, under the loader's id at `now`, as the archived host wrote
 * one to stderr, printing the console line runtime's log answers.
 *
 * @implNote Best effort, and synchronous, so it costs the tick what one log write costs: a line that cannot be written,
 * memory running out included, leaves the tick's answer as it was, since what it reports already happened.
 */
static void log_warning(const runtime_host_run *run, int64_t now, const char *const *parts, size_t count) {
    runtime_owned_scope_host host;
    runtime_log_request entry;
    runtime_log_console console = {NULL, NULL};
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    char at[RUNTIME_CATALOG_TIME_SIZE];
    char *message;
    if (!runtime_catalog_format_time((double)now, at) || runtime_scopes_host(&host) != SPISOR_OK) {
        return;
    }
    message = spisor_joined_text(parts, count);
    memset(&entry, 0, sizeof entry);
    entry.home = runtime_json_text(member(run->started, "identity"), "home");
    entry.portable = runtime_json_text(member(run->started, "places"), "portable");
    entry.plugin = run->host_id;
    entry.start = host.start;
    entry.time = at;
    entry.message = message;
    entry.level = RUNTIME_LOG_WARN;
    entry.no_color = cJSON_IsTrue(member(run->started, "noColor"));
    if (message != NULL && runtime_write_log(&entry, &console, &refusal) == SPISOR_OK && console.line != NULL) {
        fprintf(stderr, "%s\n", console.line);
    }
    runtime_release_storage(console.storage);
    spisor_refusal_release(&refusal);
    spisor_memory_release(message);
    runtime_scope_host_free(&host);
}

/**
 * Refuses an in-process run whose layers do not offer what its plugins cannot do without, and logs what else they lack,
 * as no launch is there to tell it.
 */
static spisor_status check_in_process(const runtime_host_run *run, spisor_refusal *refusal) {
    cJSON *unserved = NULL;
    cJSON *warnings = NULL;
    const cJSON *warning;
    int crosses = runtime_run_crosses(run, &warnings, &unserved);
    cJSON_ArrayForEach(warning, warnings) {
        log_warning(run, (int64_t)runtime_now_milliseconds(), (const char *const *)&warning->valuestring, 1);
    }
    cJSON_Delete(warnings);
    return crosses ? SPISOR_OK : runtime_refuse_json(refusal, unserved);
}

/** Keeps why the action's own plugin did not start, which the program tells `finished` no more of; 0 when memory runs out. */
static int keep_unstarted(runtime_host_run *run, const weivel_standard_host_outcome *outcomes) {
    const char *own = runtime_json_text(run->action, "plugin");
    const cJSON *plugin;
    size_t index = 0;
    cJSON_ArrayForEach(plugin, member(run->located, "located")) {
        const weivel_standard_host_outcome *outcome = &outcomes[index++];
        if (own != NULL && strcmp(outcome->manifest, own) == 0 && outcome->state != WEIVEL_STANDARD_HOST_ACTIVATED &&
            outcome->detail != NULL && outcome->detail[0] != '\0') {
            const char *parts[3] = {runtime_json_text(plugin, "id"), " did not start: ", outcome->detail};
            run->unstarted = spisor_joined_text(parts, 3);
            return run->unstarted != NULL;
        }
    }
    return 1;
}

spisor_status runtime_host_run_started(runtime_host_run *run, const weivel_standard_host_outcome *outcomes,
                                       size_t outcome_count, spisor_refusal *refusal) {
    spisor_status status;
    if (run->phase != RUNTIME_HOST_PLANNED) {
        return failed_unless_ok(run, refuse_out_of_order(refusal, "host's started was called a second time"));
    }
    if (!are_plan_outcomes(run, outcomes, outcome_count)) {
        status = spisor_refuse_as(refusal, SPISOR_MALFORMED,
                                  "host's started was not told one outcome per plugin of the plan, in its order",
                                  "pass each plugin's outcome, naming the manifest the plan named and its state");
        return failed_unless_ok(run, status);
    }
    int is_inside = run->mode == WEIVEL_STANDARD_HOST_SERVE && run->in_process;
    status = is_inside ? check_in_process(run, refusal) : SPISOR_OK;
    if (status == SPISOR_OK && !(runtime_session_view_activated(run, outcomes, outcome_count) && keep_unstarted(run, outcomes))) {
        return failed_unless_ok(run, SPISOR_OUT_OF_MEMORY);
    }
    if (run->mode == WEIVEL_STANDARD_HOST_SERVE && !is_inside) {
        status = publish_serving(run, outcomes, refusal);
    }
    if (status == SPISOR_OK) {
        run->phase = RUNTIME_HOST_RUNNING;
    }
    return failed_unless_ok(run, status);
}

/** A number of hosts.start's timers, or 0 when it answered none that is 1 or more. */
static int64_t timer_number(const runtime_host_run *run, const char *name) {
    const cJSON *interval = member(member(run->started, "timers"), name);
    double milliseconds = cJSON_IsNumber(interval) ? interval->valuedouble : 0;
    return milliseconds >= 1 && milliseconds <= 9007199254740991.0 ? (int64_t)floor(milliseconds) : 0;
}

static int64_t later_by(int64_t now, int64_t interval) {
    return now > INT64_MAX - interval ? INT64_MAX : now + interval;
}

static int is_due(const runtime_host_run *run, int64_t interval, int64_t due, int64_t now) {
    return interval > 0 && (!run->timers.ticked || now >= due);
}

/** Ends a SERVE run on its holders' word: REFUSED, so the program stops, with the exit code left 0. */
static spisor_status end_unheld(runtime_host_run *run, const char *const *parts, size_t count,
                                spisor_refusal *refusal) {
    spisor_status status = refuse_joined(refusal, parts, count, UNHELD_FIX);
    if (status == SPISOR_REFUSED) {
        run->phase = RUNTIME_HOST_ENDED;
    }
    return status;
}

/**
 * Stamps the run record and, unless the run is in-process, prunes the holders; `*unheld` the prune's exit,
 * `*failure` the refusal of either.
 */
static spisor_status stamp_and_prune(const runtime_host_run *run, int64_t now, int64_t interval, int *unheld,
                                     cJSON **failure) {
    const cJSON *plan = plan_of(run);
    double at = (double)now;
    runtime_processes_record_request record = {state_of(run), run->host_id, member(plan, "run"), (double)interval,
                                               runtime_json_text(plan, "runRecord"), &at};
    runtime_processes_prune_request prune = {state_of(run), run->run_id, (double)current_process_id(), &at,
                                             (double)interval, runtime_is_run_needed(run)};
    cJSON *stamped = runtime_processes_record_run(&record, failure);
    cJSON *pruned = stamped == NULL || run->in_process ? NULL : runtime_processes_prune(&prune, failure);
    spisor_status status = (stamped == NULL || (pruned == NULL && !run->in_process)) && *failure == NULL
                               ? SPISOR_OUT_OF_MEMORY
                               : SPISOR_OK;
    *unheld = cJSON_IsTrue(member(pruned, "exit"));
    cJSON_Delete(stamped);
    cJSON_Delete(pruned);
    return status;
}

/** One turn: a missing starter put back, the run record stamped and the holders pruned, which may end the run. */
static spisor_status take_turn(runtime_host_run *run, int64_t now, int64_t interval, spisor_refusal *refusal) {
    cJSON *failure = NULL;
    int unheld = 0;
    const char *cache = runtime_json_text(member(run->started, "places"), "cache");
    spisor_status status = runtime_restore_starter(cache, state_of(run))
                               ? stamp_and_prune(run, now, interval, &unheld, &failure)
                               : SPISOR_OUT_OF_MEMORY;
    int64_t allowed = timer_number(run, "pruneFailuresBeforeExit");
    const char *message = runtime_json_text(failure, "message");
    const char *warning[4] = {"spisor could not check the holders of ", run->host_id, ": ",
                              message == NULL ? "its holders file could not be used" : message};
    if (failure != NULL) {
        log_warning(run, now, warning, 4);
    }
    if (status == SPISOR_OK && failure != NULL && ++run->timers.failed_turns >= (uint64_t)(allowed < 1 ? 1 : allowed)) {
        const char *parts[4] = {"the holders of ", run->host_id, " could not be checked, so its run ends: ",
                                message == NULL ? "" : message};
        status = end_unheld(run, parts, 4, refusal);
    } else if (status == SPISOR_OK && failure == NULL) {
        const char *parts[3] = {"no holder of ", run->host_id, " is alive, or another process runs it, so it ends"};
        run->timers.failed_turns = 0;
        status = unheld ? end_unheld(run, parts, 3, refusal) : SPISOR_OK;
    }
    cJSON_Delete(failure);
    return status;
}

static const char *text_or_empty(const cJSON *object, const char *name) {
    const char *text = runtime_json_text(object, name);
    return text == NULL ? "" : text;
}

/** Logs the check's refusal, or each version its answer says it refused. */
static void log_check(const runtime_host_run *run, int64_t now, const cJSON *checked, const cJSON *failure) {
    const cJSON *refused;
    if (failure != NULL) {
        const char *parts[4] = {"spisor could not check for updates of ", run->host_id, ": ",
                                text_or_empty(failure, "message")};
        log_warning(run, now, parts, 4);
    }
    cJSON_ArrayForEach(refused, member(checked, "refused")) {
        const char *parts[6] = {"spisor could not update ", text_or_empty(refused, "id"), ": ",
                                text_or_empty(refused, "message"), "; fix: ", text_or_empty(refused, "fix")};
        log_warning(run, now, parts, 6);
    }
}

static int is_check_over(void *context) {
    runtime_update_check *check = context;
    spisor_mutex_lock(&check->lock);
    int over = check->ending;
    spisor_mutex_unlock(&check->lock);
    return over;
}

/**
 * The updates.check that is due, its problems the versions the run could not locate; a refused check changes nothing
 * but the loader's log, which it and each version it refused are written to.
 */
static spisor_status check_updates(runtime_host_run *run) {
    const cJSON *places = member(run->started, "places");
    runtime_work_end end = {is_check_over, &run->update_check};
    runtime_updates_check_request request = {{state_of(run), runtime_json_text(places, "cache"), run->host_id,
                                              runtime_platform_key()},
                                             run->update_check.at, member(run->started, "settings"), NULL,
                                             member(run->located, "problems"), &end};
    cJSON *failure = NULL;
    cJSON *checked;
    spisor_status status;
    checked = runtime_updates_check(&request, &failure);
    status = checked == NULL && failure == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
    log_check(run, run->update_check.now, checked, failure);
    cJSON_Delete(failure);
    cJSON_Delete(checked);
    return status;
}

static void check_beside(void *argument) {
    runtime_host_run *run = argument;
    spisor_status status = check_updates(run);
    spisor_mutex_lock(&run->update_check.lock);
    run->update_check.finished = 1;
    run->update_check.status = status;
    spisor_mutex_unlock(&run->update_check.lock);
}

static spisor_status join_check(runtime_update_check *check) {
    runtime_thread_join(&check->thread);
    check->started = 0;
    check->finished = 0;
    return check->status;
}

/** Joins a check beside the ticks once it finished, answering how it ended; OK while one runs, or none does. */
static spisor_status finish_check_beside(runtime_host_run *run) {
    runtime_update_check *check = &run->update_check;
    spisor_mutex_lock(&check->lock);
    int finished = check->finished;
    spisor_mutex_unlock(&check->lock);
    return check->started && finished ? join_check(check) : SPISOR_OK;
}

#if defined(RUNTIME_HOST_RUN_TEST_HOOKS)
#include "host_run_hooks.h"

static int are_checks_awaited;
static int has_no_thread_for_checks;

void runtime_host_run_await_checks(int awaited) {
    are_checks_awaited = awaited;
}

void runtime_host_run_refuse_check_threads(int refused) {
    has_no_thread_for_checks = refused;
}
#define ARE_CHECKS_AWAITED are_checks_awaited
#define HAS_THREAD_FOR_CHECKS (!has_no_thread_for_checks)
#else
#define ARE_CHECKS_AWAITED 0
#define HAS_THREAD_FOR_CHECKS 1
#endif

/** @implNote Not made in the tick instead, which would then say for as long as it takes nothing of the run being alive. */
static void log_skipped_check(const runtime_host_run *run, int64_t now) {
    const char *parts[3] = {"spisor could not check for updates of ", run->host_id,
                            ": no thread could be started for it, so it is left to the next check"};
    log_warning(run, now, parts, 3);
}

/**
 * Checks for updates beside the ticks, unless the check before still runs. A run inside an application leaves them to
 * the anchor, as they are the loader's and not its own.
 */
static spisor_status check_when_due(runtime_host_run *run, int64_t now, spisor_refusal *refusal) {
    runtime_update_check *check = &run->update_check;
    if (run->in_process || check->started) {
        return SPISOR_OK;
    }
    if (!runtime_catalog_format_time((double)now, check->at)) {
        return spisor_refuse_as(refusal, SPISOR_REFUSED, "host's tick was given a now outside the years 0 to 9999",
                                "pass the milliseconds since the Unix epoch the program's clock reads");
    }
    check->now = now;
    check->started = HAS_THREAD_FOR_CHECKS && runtime_thread_start(&check->thread, check_beside, run);
    if (!check->started) {
        log_skipped_check(run, now);
    }
    return check->started && ARE_CHECKS_AWAITED ? join_check(check) : SPISOR_OK;
}

static spisor_status refuse_untickable(const runtime_host_run *run, spisor_refusal *refusal) {
    return refuse_out_of_order(refusal, run->mode != WEIVEL_STANDARD_HOST_SERVE
                                            ? "host's tick was called in an ACTION run, which never ticks"
                                            : "host's tick was called before started answered OK, or after the run "
                                              "ended");
}

/** Takes due as the next tick when interval is timed and nothing earlier was taken. */
static void take_earlier(runtime_host_next_tick *next, int64_t interval, int64_t due) {
    if (interval > 0 && (!next->has_next || due < next->next)) {
        next->has_next = 1;
        next->next = due;
    }
}

static void answer_next(const runtime_host_run *run, int64_t turn, int64_t check, int64_t watch,
                        runtime_host_next_tick *next) {
    take_earlier(next, turn, run->timers.next_turn);
    take_earlier(next, check, run->timers.next_check);
    take_earlier(next, watch, run->timers.next_watch);
}

/**
 * Looks at the layers the run depends on: ends it once one it imports from is lost, giving up its place first so the
 * next launch starts it anew, and sets *turn_due when another process took that place, for the turn to end it.
 */
static spisor_status watch_layers(runtime_host_run *run, int64_t now, int *turn_due, spisor_refusal *refusal) {
    const char *lost = NULL;
    runtime_session_change change = runtime_run_watches_session(run, &lost);
    const char *parts[4] = {"the ", lost, " layer it imports from has ended, and a run connects to it only once, so this "
                                          "run ends too: ", run->run_id};
    const char *less[4] = {"the ", lost, " layer it imports from has ended, so calls to it fail from now on: ", run->run_id};
    *turn_due = *turn_due || change == RUNTIME_SESSION_REPLACED;
    if (change == RUNTIME_SESSION_LESS) {
        log_warning(run, now, less, 4);
    }
    if (change != RUNTIME_SESSION_LOST) {
        return SPISOR_OK;
    }
    log_warning(run, now, parts, 4);
    runtime_processes_step_down(state_of(run), run->run_id, (double)current_process_id());
    return end_unheld(run, parts, 4, refusal);
}

spisor_status runtime_host_run_tick(runtime_host_run *run, int64_t now, runtime_host_next_tick *next,
                                    spisor_refusal *refusal) {
    int64_t turn = timer_number(run, "recordRunMilliseconds");
    int64_t check = timer_number(run, "updateCheckMilliseconds");
    int64_t watch = runtime_is_run_replaceable(run) && !run->in_process ? RUNTIME_SESSION_WATCH_MILLISECONDS : 0;
    int check_due = is_due(run, check, run->timers.next_check, now);
    int turn_due = is_due(run, turn, run->timers.next_turn, now);
    spisor_status status = SPISOR_OK;
    memset(next, 0, sizeof *next);
    if (run->mode != WEIVEL_STANDARD_HOST_SERVE || run->phase != RUNTIME_HOST_RUNNING) {
        return failed_unless_ok(run, refuse_untickable(run, refusal));
    }
    if (is_due(run, watch, run->timers.next_watch, now)) {
        status = watch_layers(run, now, &turn_due, refusal);
        run->timers.next_watch = later_by(now, watch);
    }
    if (status == SPISOR_OK && turn_due) {
        status = take_turn(run, now, turn, refusal);
        run->timers.next_turn = later_by(now, turn);
    }
    if (status == SPISOR_OK) {
        status = finish_check_beside(run);
    }
    if (status == SPISOR_OK && check_due) {
        status = check_when_due(run, now, refusal);
        run->timers.next_check = later_by(now, check);
    }
    run->timers.ticked = 1;
    if (status == SPISOR_OK) {
        answer_next(run, turn, check, watch, next);
    }
    return failed_unless_ok(run, status);
}

/** failure without the secrets the run was handed, freed; NULL when there is none, or with *out_of_memory set. */
static char *failure_without_secrets(const char *failure, int *out_of_memory) {
    char *hidden = failure == NULL ? NULL : runtime_text_without_held_secrets(failure);
    *out_of_memory = failure != NULL && hidden == NULL;
    return hidden;
}

/** Writes how the action ended to the run's result path, when it has one: its result, or why it failed as a text. */
static spisor_status write_result(const runtime_host_run *run, const spisor_value *result, const char *failure,
                                  spisor_refusal *refusal) {
    const cJSON *places = cJSON_GetObjectItemCaseSensitive(run->started, "places");
    spisor_value reason;
    if (run->result_path == NULL) {
        return SPISOR_OK;
    }
    if (failure != NULL) {
        memset(&reason, 0, sizeof reason);
        reason.kind = SPISOR_VALUE_TEXT;
        reason.text = failure;
        reason.length = strlen(failure);
        result = &reason;
    }
    return runtime_write_result(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(places, "state")),
                                run->result_path, result, refusal);
}

spisor_status runtime_host_run_finished(runtime_host_run *run, const spisor_value *result, const char *failure,
                                        spisor_refusal *refusal) {
    spisor_status status;
    if (run->mode != WEIVEL_STANDARD_HOST_ACTION) {
        return failed_unless_ok(run, refuse_out_of_order(refusal, "host's finished was called in a SERVE run, which "
                                                                  "runs no action"));
    }
    if (run->phase != RUNTIME_HOST_RUNNING) {
        return failed_unless_ok(run, refuse_out_of_order(refusal, "host's finished was called before started "
                                                                  "answered OK, or a second time"));
    }
    int out_of_memory = 0;
    char *told = failure_without_secrets(failure != NULL && run->unstarted != NULL ? run->unstarted : failure, &out_of_memory);
    status = out_of_memory ? SPISOR_OUT_OF_MEMORY : write_result(run, result, told, refusal);
    spisor_memory_release(told);
    if (status != SPISOR_OK) {
        return failed_unless_ok(run, status);
    }
    run->phase = RUNTIME_HOST_ENDED;
    run->exit_code = failure == NULL ? 0 : RUNTIME_HOST_EXIT_FAILED;
    return SPISOR_OK;
}
