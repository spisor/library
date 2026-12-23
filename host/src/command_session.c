#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "host_commands.h"
#include "host_context.h"
#include "host_output.h"
#include "launch_session.h"
#include "loader_layers.h"
#include "json_members.h"
#include "loader_start.h"
#include "opening_stop.h"
#include "hosts_session.h"
#include "own_run.h"
#include "pause.h"
#include "process_alive.h"
#include "required_plugins.h"
#include "session_wire.h"
#include "thread.h"

#if defined(_WIN32)
#include <io.h>
#define read_input(buffer, size) _read(0, buffer, size)
#else
#include <unistd.h>
#define read_input(buffer, size) read(0, buffer, size)
#endif

#define FOR_OPTION "--for"
#define READY_LINE "ready\n"
#define CHANGED_LINE "changed\n"
/** How often it is looked whether the application still runs. */
#define LOOK_MILLISECONDS 100
/** How often it is looked whether the session has a layer it had not. */
#define CHANGE_MILLISECONDS 1000

/** Whether the application, or whoever started this process, has ended, so that nobody needs the session. */
static volatile int unneeded;

static void end_the_session(void) {
    unneeded = 1;
    host_ask_to_stop();
}

/**
 * Waits for the end of this process's input, which the system closes too when whoever holds its other end is killed.
 *
 * @implNote Read past C's streams, whose lock a thread waiting in one would hold while the process exits.
 */
static void await_the_end_of_input(void *unused) {
    char ignored[64];
    (void)unused;
    while (read_input(ignored, sizeof ignored) > 0) {
    }
    end_the_session();
}

static void await_the_end_of_application(void *argument) {
    const double *application = argument;
    while (runtime_process_is_alive(*application)) {
        runtime_pause_milliseconds(LOOK_MILLISECONDS);
    }
    end_the_session();
}

/** {<language>: <endpoint>} of every layer that serves others now; NULL when it cannot be told. */
static cJSON *serving_layers(const launch_session *session) {
    runtime_session_place place = {session->context->state, session->loader_id, NULL, NULL};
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
        host_write(0, CHANGED_LINE);
    }
    cJSON_Delete(*known);
    *known = now;
}

/** Holds the open session for application until something asks for its end. */
static void keep(launch_session *session, own_run *run, double application) {
    double stamp_due = runtime_clock_milliseconds() + HOST_OWN_RUN_INTERVAL_MILLISECONDS;
    double look_due = runtime_clock_milliseconds() + CHANGE_MILLISECONDS;
    cJSON *serving = serving_layers(session);
    host_hold_for_application(session, application);
    host_start_watching(session);
    host_write(0, READY_LINE);
    while (host_stop_code() == 0) {
        runtime_pause_milliseconds(LOOK_MILLISECONDS);
        if (runtime_clock_milliseconds() >= look_due) {
            say_what_changed(session, &serving);
            look_due = runtime_clock_milliseconds() + CHANGE_MILLISECONDS;
        }
        if (run->record != NULL && runtime_clock_milliseconds() >= stamp_due) {
            host_stamp_own_run(run);
            stamp_due = runtime_clock_milliseconds() + HOST_OWN_RUN_INTERVAL_MILLISECONDS;
        }
    }
    cJSON_Delete(serving);
}

/** Starts what waits for the end of input and application, *application staying where it is until this process ends. */
static int start_waiting(double *application) {
    static runtime_thread input;
    static runtime_thread process;
    return runtime_thread_start(&process, await_the_end_of_application, application) &&
           runtime_thread_start(&input, await_the_end_of_input, NULL);
}

static int keep_session(const host_context *context, const char *loader_id, const loader_start *loader,
                        const cJSON *layers, const cJSON *starts, double application) {
    static double awaited;
    cJSON *refusal = NULL;
    own_run run = {NULL, NULL, NULL};
    launch_session session = {.context = context, .loader_id = loader_id, .starts = starts, .layers = layers,
                              .home = host_text(loader->registration, "home"), .holder = host_process_id()};
    awaited = application;
    host_take_stops();
    if (!start_waiting(&awaited)) {
        return host_refuse(NULL);
    }
    int opened = host_open_session(&session, &refusal);
    if (opened) {
        host_start_own_run(&run, context);
        keep(&session, &run, application);
        host_finish_own_run(&run);
        host_close_session(&session);
    }
    if (opened || host_stop_code() != 0) {
        cJSON_Delete(refusal);
        return unneeded ? 0 : host_stop_code();
    }
    return host_refuse(refusal);
}

static int form_for(const host_context *context, const char *loader_id, double application) {
    loader_start loader;
    cJSON *refusal = NULL;
    cJSON *layers = NULL;
    int started = host_start_loader(context, loader_id, &loader, &refusal) &&
                  runtime_check_required_plugins(context->cache, context->portable, loader_id,
                                                 host_text(loader.registration, "home"), loader.standard, &refusal);
    cJSON *starts = started ? host_loader_starts(context, loader_id, &loader, &layers, &refusal) : NULL;
    int code = starts == NULL ? host_refuse(refusal)
                              : keep_session(context, loader_id, &loader, layers, starts, application);
    cJSON_Delete(starts);
    cJSON_Delete(layers);
    host_finish_loader(&loader);
    return code;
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
 * opens, or a signal asks for its end. It writes the line `ready` once the session is open, then `changed` each time a
 * layer serves that did not, which a front door that connected before does not reach. The entry of a loader whose front
 * door runs inside its application starts it.
 */
int host_command_session(int count, char **arguments) {
    double application = count == 3 && strcmp(arguments[1], FOR_OPTION) == 0 ? process_id_of(arguments[2]) : 0;
    if (application == 0 || arguments[0][0] == 0) {
        return host_misuse("session needs the loader id, then " FOR_OPTION " and the id of the process it is held for");
    }
    host_context context;
    cJSON *refusal = NULL;
    int code = host_open_context(&context, &refusal) ? form_for(&context, arguments[0], application)
                                                    : host_refuse(refusal);
    host_close_context(&context);
    return code;
}
