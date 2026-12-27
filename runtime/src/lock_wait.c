#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "lock_wait.h"

#include "pause.h"
#include "refusal_json.h"
#include "thread.h"

/** Longer than a launch takes whose layers all start as they should, and than any write of settings. */
#define LONGEST_WAIT_MILLISECONDS 10000.0
#define POLL_MILLISECONDS 10

spisor_status runtime_await_lock(const char *path, spisor_lock **guard) {
    double deadline = runtime_clock_milliseconds() + LONGEST_WAIT_MILLISECONDS;
    spisor_status status = spisor_try_lock_file(path, guard);
    while (status == SPISOR_NONE && runtime_clock_milliseconds() < deadline) {
        runtime_pause_milliseconds(POLL_MILLISECONDS);
        status = spisor_try_lock_file(path, guard);
    }
    return status;
}

spisor_lock_removal runtime_remove_lock_file(const spisor_prepared_path *path) {
    double deadline = runtime_clock_milliseconds() + LONGEST_WAIT_MILLISECONDS;
    spisor_lock_removal removal = spisor_try_remove_lock_file(path);
    while (removal == SPISOR_LOCK_HELD && runtime_clock_milliseconds() < deadline) {
        runtime_pause_milliseconds(POLL_MILLISECONDS);
        removal = spisor_try_remove_lock_file(path);
    }
    return removal;
}

cJSON *runtime_lock_held_refusal(const char *path) {
    const char *message[2] = {"another program has kept the settings locked for 10 seconds, by ", path};
    return spisor_refusal_json(message, 2, "end the program that is writing these settings, then try again");
}
