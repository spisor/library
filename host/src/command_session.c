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
#include "loader_start.h"
#include "own_run.h"
#include "pause.h"
#include "process_alive.h"
#include "required_plugins.h"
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
/** How often it is looked whether the application still runs. */
#define LOOK_MILLISECONDS 100

/** Whether whoever started this process has closed its input, which the system does too when that process ends. */
static volatile int input_closed;

/** @implNote Read past C's streams, whose lock a thread waiting in one would hold while the process exits. */
static void await_the_end_of_input(void *unused) {
    char ignored[64];
    (void)unused;
    while (read_input(ignored, sizeof ignored) > 0) {
    }
    input_closed = 1;
}

/** Holds the session for application until that ends or this process's input does. */
static void keep(launch_session *session, own_run *run, double application) {
    runtime_thread reader;
    double stamp_due = runtime_clock_milliseconds() + HOST_OWN_RUN_INTERVAL_MILLISECONDS;
    host_hold_for_application(session, application);
    host_start_watching(session);
    host_write(0, READY_LINE);
    int reads = runtime_thread_start(&reader, await_the_end_of_input, NULL);
    while (reads && !input_closed && runtime_process_is_alive(application)) {
        runtime_pause_milliseconds(LOOK_MILLISECONDS);
        if (run->record != NULL && runtime_clock_milliseconds() >= stamp_due) {
            host_stamp_own_run(run);
            stamp_due = runtime_clock_milliseconds() + HOST_OWN_RUN_INTERVAL_MILLISECONDS;
        }
    }
}

static int keep_session(const host_context *context, const char *loader_id, const cJSON *layers, const cJSON *starts,
                        double application) {
    cJSON *refusal = NULL;
    own_run run = {NULL, NULL, NULL};
    launch_session session = {.context = context, .loader_id = loader_id, .starts = starts, .layers = layers,
                              .holder = host_process_id()};
    if (!host_open_session(&session, &refusal)) {
        return host_refuse(refusal);
    }
    host_start_own_run(&run, context);
    keep(&session, &run, application);
    host_finish_own_run(&run);
    host_close_session(&session);
    return 0;
}

static int form_for(const host_context *context, const char *loader_id, double application) {
    loader_start loader;
    cJSON *refusal = NULL;
    cJSON *layers = NULL;
    int started = host_start_loader(context, loader_id, &loader, &refusal) &&
                  runtime_check_required_plugins(context->cache, context->portable, loader_id,
                                                 host_text(loader.registration, "home"), loader.standard, &refusal);
    cJSON *starts = started ? host_loader_starts(context, loader_id, &loader, &layers, &refusal) : NULL;
    int code = starts == NULL ? host_refuse(refusal) : keep_session(context, loader_id, layers, starts, application);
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
 * application that is not this process's child, writing one line once each layer is ready, until that application or
 * this process's input ends. The entry of a loader whose front door runs inside its application starts it.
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
