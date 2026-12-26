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

#include <weivel/host.h>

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

void runtime_host_run_leaves_within(double milliseconds, void (*end)(void)) {
    leaving_milliseconds = milliseconds;
    end_process = end;
}
#define LEAVING_MILLISECONDS leaving_milliseconds
#define END_PROCESS end_process
#else
#define LEAVING_MILLISECONDS RUNTIME_LEAVING_MILLISECONDS
#define END_PROCESS end_this_process
#endif

/** @implNote Not on stderr, which may be a pipe nobody reads any more and would hold this thread up too. */
static void log_unleft(const runtime_host_run *run) {
    runtime_log_console unshown = {NULL, NULL};
    char *plugin = runtime_last_open_plugin();
    const char *parts[4] = {run->run_id, " did not end within 10 seconds, so its process is ended: ",
                            plugin == NULL ? "its plugins" : plugin, plugin == NULL ? " left, but it did not"
                                                                                    : " has not left"};
    runtime_write_run_warning(run, (int64_t)runtime_now_milliseconds(), parts, 4, &unshown);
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

/** @implNote The lock is held to the end, so that a run that leaves at this very moment is not freed meanwhile. */
static void end_once_time_is_up(void *argument) {
    runtime_host_run *run = argument;
    runtime_leaving_time *leaving = &run->leaving;
    double until = runtime_clock_milliseconds() + LEAVING_MILLISECONDS;
    spisor_mutex_lock(&leaving->lock);
    while (!leaving->is_over && runtime_clock_milliseconds() < until) {
        runtime_condition_wait_for(&leaving->changed, &leaving->lock, until - runtime_clock_milliseconds());
    }
    if (!leaving->is_over) {
        log_unleft(run);
        take_records_away(run);
        END_PROCESS();
    }
    spisor_mutex_unlock(&leaving->lock);
}

void runtime_run_begins_to_leave(runtime_host_run *run) {
    runtime_leaving_time *leaving = &run->leaving;
    if (run->mode != WEIVEL_STANDARD_HOST_SERVE || run->in_process || leaving->is_running) {
        return;
    }
    leaving->lock = (spisor_mutex)SPISOR_MUTEX_INIT;
    runtime_condition_init(&leaving->changed);
    leaving->is_running = runtime_thread_start(&leaving->thread, end_once_time_is_up, run);
    if (!leaving->is_running) {
        runtime_condition_destroy(&leaving->changed);
    }
}

void runtime_run_has_left(runtime_host_run *run) {
    runtime_leaving_time *leaving = &run->leaving;
    if (!leaving->is_running) {
        return;
    }
    spisor_mutex_lock(&leaving->lock);
    leaving->is_over = 1;
    runtime_condition_wake_all(&leaving->changed);
    spisor_mutex_unlock(&leaving->lock);
    runtime_thread_join(&leaving->thread);
    runtime_condition_destroy(&leaving->changed);
    leaving->is_running = 0;
}
