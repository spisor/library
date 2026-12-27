#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "cli/output.h"
#include "cli/words.h"
#include "host_commands.h"
#include "host_context.h"
#include "host_output.h"
#include "launch_session.h"
#include "loader_layers.h"
#include "json_members.h"
#include "json_service.h"
#include "loader_start.h"
#include "cli/stops.h"
#include "command_caller.h"
#include "cli/terminal_question.h"
#include "hosts_session.h"
#include "install_run.h"
#include "own_run.h"
#include "pause.h"
#include "process_alive.h"
#include "required_plugins.h"
#include "session_wire.h"
#include "thread.h"

#if defined(_WIN32)
#include <io.h>
#include <windows.h>
#else
#include <errno.h>
#include <poll.h>
#include <unistd.h>
#endif

#define FOR_OPTION "--for"
#define READY_LINE "ready\n"
#define CHANGED_LINE "changed\n"
/** How often it is looked whether the application still runs. */
#define LOOK_MILLISECONDS 100
/** How often it is looked whether the session has a layer it had not. */
#define CHANGE_MILLISECONDS 1000

#if defined(_WIN32)
static int is_more_input(void) {
    char ignored[64];
    return _read(0, ignored, sizeof ignored) > 0;
}

/** Whether nobody holds the other end of this process's input, or it is no pipe and at its end. */
static int is_input_over(void) {
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (GetFileType(input) == FILE_TYPE_PIPE) {
        return !PeekNamedPipe(input, NULL, 0, NULL, NULL, NULL);
    }
    return !GetConsoleMode(input, &mode) && !is_more_input();
}
#else
/** Waits for more input, one that does not block included; 0 at its end. */
static int is_more_input(void) {
    char ignored[64];
    for (;;) {
        ssize_t count = read(0, ignored, sizeof ignored);
        if (count >= 0 || (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)) {
            return count > 0;
        }
        struct pollfd input = {0, POLLIN, 0};
        (void)poll(&input, 1, -1);
    }
}

/** Whether nobody holds the other end of this process's input, or it is no pipe and at its end. */
static int is_input_over(void) {
    struct pollfd input = {0, POLLIN, 0};
    return poll(&input, 1, 0) > 0 && !is_more_input();
}
#endif

/** Whether nobody needs the session any more. That asks for no stop, so what leaves keeps its time. */
static volatile int is_called_off;

static int is_to_stop(void *context, runtime_wait wait) {
    (void)context;
    return cli_stop_code() != 0 || (wait == RUNTIME_WAIT_OPENING && is_called_off);
}

static const runtime_caller keeper = {NULL, host_write_entry, is_to_stop};

/**
 * Waits for the end of this process's input, which the system closes too when whoever holds its other end is killed.
 *
 * @implNote Read past C's streams, whose lock a thread waiting in one would hold while the process exits.
 */
static void await_the_end_of_input(void *unused) {
    (void)unused;
    while (is_more_input()) {
    }
    is_called_off = 1;
}

/** The process a session is kept for, by its id and, 0 where that is not known, when it started. */
typedef struct kept_application {
    double id;
    double started;
} kept_application;

static void await_the_end_of_application(void *argument) {
    const kept_application *application = argument;
    while (runtime_may_be_process(application->id, application->started)) {
        runtime_pause_milliseconds(LOOK_MILLISECONDS);
    }
    is_called_off = 1;
}

/** {<language>: <endpoint>} of every layer that serves others now; NULL when it cannot be told. */
static cJSON *serving_layers(const launch_session *session) {
    runtime_session_place place = {session->place->state, session->loader_id, NULL, NULL};
    int out_of_memory = 0;
    cJSON *wire = runtime_session_wire(&place, &out_of_memory);
    cJSON *serving = out_of_memory ? NULL : cJSON_CreateObject();
    const cJSON *layer;
    cJSON_ArrayForEach(layer, cJSON_GetObjectItemCaseSensitive(wire, "endpoints")) {
        const char *endpoint = runtime_running_endpoint(wire, layer->string);
        if (serving != NULL && endpoint != NULL && cJSON_AddStringToObject(serving, layer->string, endpoint) == NULL) {
            cJSON_Delete(serving);
            serving = NULL;
        }
    }
    cJSON_Delete(wire);
    return serving;
}

/** Whether now has a layer that known has not, or has at another endpoint. */
static int is_any_new(const cJSON *known, const cJSON *now) {
    const cJSON *layer;
    cJSON_ArrayForEach(layer, now) {
        const char *before = runtime_json_text(known, layer->string);
        if (before == NULL || strcmp(before, layer->valuestring) != 0) {
            return 1;
        }
    }
    return 0;
}

/** Writes a line when a layer serves that did not when *known was read, which is then what serves now. */
static void say_what_changed(const launch_session *session, cJSON **known) {
    cJSON *now = serving_layers(session);
    if (now == NULL) {
        return;
    }
    if (is_any_new(*known, now)) {
        cli_write(0, CHANGED_LINE);
    }
    cJSON_Delete(*known);
    *known = now;
}

/** Holds the open session for application until something asks for its end. */
static void keep(launch_session *session, double application) {
    double look_due = runtime_clock_milliseconds() + CHANGE_MILLISECONDS;
    cJSON *serving = serving_layers(session);
    runtime_hold_for_application(session, application);
    runtime_start_watching(session);
    cli_write(0, READY_LINE);
    while (!runtime_asks_to_stop(&keeper, RUNTIME_WAIT_OPENING)) {
        runtime_pause_milliseconds(LOOK_MILLISECONDS);
        if (runtime_clock_milliseconds() >= look_due) {
            say_what_changed(session, &serving);
            look_due = runtime_clock_milliseconds() + CHANGE_MILLISECONDS;
        }
    }
    cJSON_Delete(serving);
}

/** Starts what waits for the end of input and application, *application staying where it is until this process ends. */
static int start_waiting(kept_application *application) {
    static runtime_thread input;
    static runtime_thread process;
    return runtime_thread_start(&process, await_the_end_of_application, application) &&
           runtime_thread_start(&input, await_the_end_of_input, NULL);
}

static int keep_session(const host_context *context, const char *loader_id, const loader_start *loader,
                        const cJSON *layers, double application) {
    static kept_application awaited;
    cJSON *refusal = NULL;
    launch_session session = {.place = context, .loader_id = loader_id, .layers = layers,
                              .home = host_text(loader->registration, "home"), .holder = host_process_id(),
                              .caller = &keeper,
                              .is_told_again = cli_error_is_terminal(), .is_kept = 1};
    awaited.id = application;
    awaited.started = runtime_process_start(application);
    cli_take_stops();
    if (!start_waiting(&awaited)) {
        return cli_refuse(NULL);
    }
    int opened = runtime_open_session(&session, &refusal);
    if (opened) {
        keep(&session, application);
        runtime_close_session(&session);
    }
    if (opened || runtime_asks_to_stop(&keeper, RUNTIME_WAIT_OPENING)) {
        cJSON_Delete(refusal);
        return cli_stop_code();
    }
    return cli_refuse(refusal);
}

static int form_recorded(const host_context *context, const char *loader_id, double application) {
    loader_start loader;
    cJSON *refusal = NULL;
    int started = host_start_loader(context, &keeper, loader_id, &loader, &refusal) &&
                  runtime_check_required_plugins(context->cache, context->portable, loader_id,
                                                 host_text(loader.registration, "home"), loader.registration,
                                                 &refusal);
    cJSON *layers = started ? runtime_layers_to_start(context, &keeper, loader_id, loader.registration,
                                                 loader.plugins, &refusal) : NULL;
    int code = layers == NULL ? cli_refuse(refusal)
                              : keep_session(context, loader_id, &loader, layers, application);
    cJSON_Delete(layers);
    host_finish_loader(&loader);
    return code;
}

/** @implNote Recorded first and then compared with the set, as host_launch is. */
static int form_for(const host_context *context, const char *loader_id, double application) {
    own_run run = {0};
    cJSON *refusal = NULL;
    host_start_own_run(&run, context, &keeper, RUNTIME_ECOSYSTEM_HOST_ID);
    int code = host_is_own_run_current(&run, &refusal) ? form_recorded(context, loader_id, application)
                                                       : cli_refuse(refusal);
    host_finish_own_run(&run);
    return code;
}

/** @implNote An input that is over later is the application's end, but one over from the start would keep nothing. */
static cJSON *input_refusal(void) {
    return runtime_refusal("session holds the layers for as long as its input stays open, and its input is closed",
                           "start it with a pipe as its input and hold that open until the layers are not needed");
}

/** The process id text names whole, 0 for none. */
static double process_id_of(const char *text) {
    char *end = NULL;
    double id = strtod(text, &end);
    return end != text && *end == 0 && id >= 1 && floor(id) == id ? id : 0;
}

/**
 * session <loader id> --for <process id>: forms or joins the loader's session as a launch does and holds it for an
 * application that is not this process's child, until that application or this process's input ends, even while it
 * opens, or a signal asks for its end, which alone cuts short the time a layer that leaves is given. It writes the line
 * `ready` once the session is open, then `changed` each time a layer serves that did not, which a front door that
 * connected before does not reach. The entry of a loader whose front door runs inside its application starts it.
 */
int host_command_session(int count, char **arguments) {
    double application = count == 3 && strcmp(arguments[1], FOR_OPTION) == 0 ? process_id_of(arguments[2]) : 0;
    if (application == 0 || arguments[0][0] == 0) {
        return cli_misuse("session needs the loader id, then " FOR_OPTION " and the id of the process it is held for");
    }
    if (!runtime_process_is_alive(application)) {
        return 0;
    }
    if (is_input_over()) {
        return cli_refuse(input_refusal());
    }
    cli_outlive_readers();
    host_context context;
    cJSON *refusal = NULL;
    int code = host_open_context(&context, &refusal) ? form_for(&context, arguments[0], application)
                                                    : cli_refuse(refusal);
    host_close_context(&context);
    return code;
}
