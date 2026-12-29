#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "host_run_leaving.h"

#if defined(_WIN32)
#include <process.h>
#include <windows.h>
#define current_process_id() _getpid()
#else
#include <unistd.h>
#define current_process_id() getpid()
#endif

#include "allocation.h"
#include "definition_support.h"
#include "file_times.h"
#include "host_run_log.h"
#include "host_run_session.h"
#include "hosts_start.h"
#include "json_members.h"
#include "open_scopes.h"
#include "processes_ready.h"
#include "session_endpoint.h"
#include "stop_signals.h"

#include <string.h>

#include <weivel/host.h>

/** What the last line and taking the records away may take before the process ends without them. */
#define CLEARING_MILLISECONDS 1000.0

/** Ends this process where it stands. @implNote No exit handler runs, as one would wait for the thread that hangs. */
static void end_this_process(void) {
#if defined(_WIN32)
    TerminateProcess(GetCurrentProcess(), RUNTIME_HOST_EXIT_FAILED);
#else
    _exit(RUNTIME_HOST_EXIT_FAILED);
#endif
}

#if defined(RUNTIME_HOST_RUN_TEST_HOOKS)
#include "host_run_hooks.h"

static double leaving_milliseconds = RUNTIME_LEAVING_MILLISECONDS;
static void (*end_process)(void) = end_this_process;
static void (*hold_last_line)(void);

void runtime_host_run_holds_last_line(void (*hold)(void)) {
    hold_last_line = hold;
}

static void await_last_line(void) {
    if (hold_last_line != NULL) {
        hold_last_line();
    }
}

void runtime_host_run_leaves_within(double milliseconds, void (*end)(void)) {
    leaving_milliseconds = milliseconds;
    end_process = end;
}
void runtime_host_run_hears_stop(void) {
    runtime_count_stop_signal();
}
#define LEAVING_MILLISECONDS leaving_milliseconds
#define END_PROCESS end_process
#define AWAIT_LAST_LINE() await_last_line()
#else
#define LEAVING_MILLISECONDS RUNTIME_LEAVING_MILLISECONDS
#define END_PROCESS end_this_process
#define AWAIT_LAST_LINE() ((void)0)
#endif

/** @implNote Not on stderr, which may be a pipe nobody reads any more. */
static void log_unleft(const runtime_host_run *run) {
    runtime_log_console unshown = {NULL, NULL};
    char *plugin = runtime_last_open_plugin();
    const char *parts[4] = {run->run_id, " did not end within 10 seconds, so its process is ended: ",
                            plugin == NULL ? "its plugins" : plugin, plugin == NULL ? " left, but it did not"
                                                                                    : " has not left"};
    AWAIT_LAST_LINE();
    if (run->leaving.log_start[0] != '\0') {
        runtime_write_run_warning(run, run->leaving.log_start, (int64_t)runtime_now_milliseconds(), parts, 4, &unshown);
    }
    runtime_release_storage(unshown.storage);
    spisor_memory_release(plugin);
}

static void take_records_away(const runtime_host_run *run) {
    const cJSON *places = cJSON_GetObjectItemCaseSensitive(run->started, "places");
    const char *endpoint = runtime_json_text(runtime_run_session(run), "listens");
    runtime_withdraw_ready(runtime_json_text(places, "state"), run->run_id, (double)current_process_id());
    if (endpoint != NULL) {
        runtime_remove_endpoint(endpoint);
    }
    runtime_hosts_start_undo(cJSON_GetObjectItemCaseSensitive(run->started, "plan"));
}

/**
 * Clears up after a run whose time is up; does nothing for one that left.
 *
 * @implNote On a thread of its own, as a folder on a drive that is gone would hold it, and with it the end. The records go
 * last, since whoever finds none takes the process for gone; those that stay are told from a living run's by its id.
 */
static void clear_once_time_is_up(void *argument) {
    runtime_host_run *run = argument;
    runtime_leaving_time *leaving = &run->leaving;
    spisor_mutex_lock(&leaving->lock);
    while (!leaving->is_over && !leaving->is_up) {
        runtime_condition_wait(&leaving->changed, &leaving->lock);
    }
    int is_up = leaving->is_up;
    spisor_mutex_unlock(&leaving->lock);
    if (is_up) {
        log_unleft(run);
        take_records_away(run);
        spisor_mutex_lock(&leaving->lock);
        leaving->is_cleared = 1;
        runtime_condition_wake_all(&leaving->changed);
        spisor_mutex_unlock(&leaving->lock);
    }
}

/** Waits, under the lock, until *is_reached or milliseconds passed; 1 for the first. */
static int is_reached_within(runtime_leaving_time *leaving, const int *is_reached, double milliseconds) {
    double until = runtime_clock_milliseconds() + milliseconds;
    while (!*is_reached && runtime_clock_milliseconds() < until) {
        runtime_condition_wait_for(&leaving->changed, &leaving->lock, until - runtime_clock_milliseconds());
    }
    return *is_reached;
}

/** Its time runs from now on, unless it does already. @implNote When its log began is known only until its scopes end. */
static void begin(runtime_leaving_time *leaving) {
    char log_start[RUNTIME_CATALOG_TIME_SIZE] = "";
    if (!runtime_read_log_start(log_start)) {
        log_start[0] = '\0';
    }
    spisor_mutex_lock(&leaving->lock);
    if (!leaving->has_begun) {
        leaving->has_begun = 1;
        memcpy(leaving->log_start, log_start, sizeof log_start);
    }
    spisor_mutex_unlock(&leaving->lock);
}

/** Waits until the run ended or its program was asked to stop; 0 when it left before. */
static int awaits_its_time(runtime_leaving_time *leaving) {
    for (;;) {
        if (runtime_stop_signals() > 0) {
            begin(leaving);
        }
        spisor_mutex_lock(&leaving->lock);
        int has_begun = leaving->has_begun;
        int is_over = leaving->is_over;
        spisor_mutex_unlock(&leaving->lock);
        if (has_begun || is_over) {
            return !is_over;
        }
        runtime_await_stop_signal();
    }
}

/** @implNote A run that leaves at this very moment is not freed meanwhile, as that joins this thread first. */
static void end_once_time_is_up(void *argument) {
    runtime_host_run *run = argument;
    runtime_leaving_time *leaving = &run->leaving;
    if (!awaits_its_time(leaving)) {
        return;
    }
    spisor_mutex_lock(&leaving->lock);
    int has_left = is_reached_within(leaving, &leaving->is_over, LEAVING_MILLISECONDS);
    if (!has_left) {
        leaving->is_up = 1;
        runtime_condition_wake_all(&leaving->changed);
        (void)is_reached_within(leaving, &leaving->is_cleared, CLEARING_MILLISECONDS);
    }
    spisor_mutex_unlock(&leaving->lock);
    if (!has_left) {
        END_PROCESS();
    }
}

static void tell_that_it_is_over(runtime_leaving_time *leaving) {
    spisor_mutex_lock(&leaving->lock);
    leaving->is_over = 1;
    runtime_condition_wake_all(&leaving->changed);
    spisor_mutex_unlock(&leaving->lock);
    runtime_end_stop_signal_wait();
}

int runtime_run_will_leave(uint32_t mode, int in_process) {
    return mode == WEIVEL_STANDARD_HOST_SERVE && !in_process && runtime_hear_stop_signals();
}

void runtime_run_did_not_start(void) {
    runtime_forget_stop_signals();
}

/** @implNote Its threads live as long as the run, and a signal one of them took would end no wait of the program's own. */
void runtime_run_may_leave(runtime_host_run *run) {
    runtime_leaving_time *leaving = &run->leaving;
    leaving->lock = (spisor_mutex)SPISOR_MUTEX_INIT;
    runtime_condition_init(&leaving->changed);
    if (!runtime_thread_start_beside_signals(&leaving->clears, clear_once_time_is_up, run)) {
        runtime_forget_stop_signals();
        runtime_condition_destroy(&leaving->changed);
        return;
    }
    leaving->is_running = runtime_thread_start_beside_signals(&leaving->thread, end_once_time_is_up, run);
    if (!leaving->is_running) {
        runtime_forget_stop_signals();
        tell_that_it_is_over(leaving);
        runtime_thread_join(&leaving->clears);
        runtime_condition_destroy(&leaving->changed);
    }
}

void runtime_run_begins_to_leave(runtime_host_run *run) {
    if (run->leaving.is_running) {
        begin(&run->leaving);
        runtime_end_stop_signal_wait();
    }
}

void runtime_run_has_left(runtime_host_run *run) {
    runtime_leaving_time *leaving = &run->leaving;
    if (!leaving->is_running) {
        return;
    }
    tell_that_it_is_over(leaving);
    runtime_thread_join(&leaving->thread);
    runtime_thread_join(&leaving->clears);
    runtime_forget_stop_signals();
    runtime_condition_destroy(&leaving->changed);
    leaving->is_running = 0;
}
