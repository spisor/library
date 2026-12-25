#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "holders_lock.h"
#include "allocation.h"

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cache_refusal.h"
#include "directory_tree.h"
#include "file_stream.h"
#include "file_times.h"
#include "prepared_undo.h"
#include "process_alive.h"
#include "spisor/file.h"
#include "atomic.h"
#include "pause.h"

#if defined(_WIN32)
#include <process.h>
#include <windows.h>

#define current_process_id() _getpid()
#else
#include <time.h>
#include <unistd.h>
#define current_process_id() getpid()
#endif

#define STALE_LOCK_MILLISECONDS 10000.0
#define LOCK_RETRY_MILLISECONDS 25
#define LONGEST_WAIT_MILLISECONDS (3.0 * STALE_LOCK_MILLISECONDS)

#define TOKEN_CAPACITY 64
/** How often in a row linking a lock that was not seen may fail before the file system is taken to know no links. */
#define LINKS_BEFORE_NONE 5

/**
 * The lock's token and the name `own` of the file that is linked as the lock, with the lock and its stale name
 * prepared at lock time, so neither unlocking nor moving a stale lock aside and back allocates (prepared_undo.h).
 */
struct runtime_holders_guard {
    char *token;
    spisor_prepared_path own;
    spisor_prepared_path lock;
    spisor_prepared_path stale;
};

static unsigned long next_token_number(void) {
    static volatile long token_number = 0;
    return (unsigned long)runtime_atomic_increment(&token_number);
}

/** A text no other taker of any lock writes: the pid, a space, then a number and the time. */
static char *new_token(double now) {
    char *token = spisor_memory_allocate(TOKEN_CAPACITY);
    if (token != NULL) {
        snprintf(token, TOKEN_CAPACITY, "%d %lu-%.0f", (int)current_process_id(), next_token_number(), floor(now));
    }
    return token;
}

/** The lock's token, freed; NULL when there is none to read, with *out_of_memory set when memory ran out. */
static char *read_lock(const char *path, int *out_of_memory) {
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    char *token = (char *)spisor_read_file_reporting(path, &length, &outcome);
    *out_of_memory = outcome == SPISOR_READ_OUT_OF_MEMORY;
    return token;
}

/** parseInt(token, 10): leading whitespace, an optional sign, then digits; NaN when there are none. */
static double leading_integer(const char *token) {
    const char *cursor = token;
    while (isspace((unsigned char)*cursor)) {
        cursor++;
    }
    int negative = *cursor == '-';
    cursor += *cursor == '-' || *cursor == '+';
    if (!isdigit((unsigned char)*cursor)) {
        return NAN;
    }
    double value = 0;
    while (isdigit((unsigned char)*cursor)) {
        value = value * 10 + (*cursor++ - '0');
    }
    return negative ? -value : value;
}

static int is_old(const char *path, double now) {
    double changed = 0;
    return runtime_newest_change(path, &changed) && now - changed > STALE_LOCK_MILLISECONDS;
}

static int is_stale(const char *path, const char *held, double now) {
    if (*held != 0 && !runtime_process_is_alive(leading_integer(held))) {
        return 1;
    }
    return is_old(path, now);
}

/** Whether the prepared file holds exactly text, read without allocating. */
static int holds_text(const spisor_prepared_path *file, const char *text) {
    uint8_t held[TOKEN_CAPACITY];
    size_t length = 0;
    return spisor_read_prepared_file(file, held, sizeof held, &length) && length == strlen(text) &&
           memcmp(held, text, length) == 0;
}

/** Moves the lock judged stale away, putting it back when what was moved is not the lock judged. */
static void remove_stale_lock(const runtime_holders_guard *guard, const char *judged) {
    if (!spisor_move_prepared_file(&guard->lock, &guard->stale)) {
        return;
    }
    if (!holds_text(&guard->stale, judged)) {
        spisor_link_prepared_file(&guard->stale, &guard->lock);
    }
    spisor_remove_prepared_file(&guard->stale);
}

static void release_guard(runtime_holders_guard *guard) {
    spisor_release_prepared_path(&guard->own);
    spisor_release_prepared_path(&guard->lock);
    spisor_release_prepared_path(&guard->stale);
    spisor_memory_release(guard->token);
    spisor_memory_release(guard);
}

/** Prepares the name beside path that the guard's token and ending give, no other taker's. */
static spisor_status prepare_beside(const char *path, const runtime_holders_guard *guard, const char *ending,
                                    spisor_prepared_path *beside) {
    const char *parts[4] = {path, ".", guard->token, ending};
    char *name = runtime_cache_text(parts, 4);
    spisor_status prepared = name == NULL ? SPISOR_OUT_OF_MEMORY : spisor_prepare_path(name, beside);
    spisor_memory_release(name);
    return prepared;
}

/** The guard for path, taking token: NULL holding nothing when memory ran out, *status saying why. */
static runtime_holders_guard *guard_of(const char *path, char *token, spisor_status *status) {
    runtime_holders_guard *guard = spisor_memory_allocate_zeroed(1, sizeof *guard);
    if (guard == NULL) {
        spisor_memory_release(token);
        *status = SPISOR_OUT_OF_MEMORY;
        return NULL;
    }
    guard->token = token;
    *status = spisor_prepare_path(path, &guard->lock);
    if (*status == SPISOR_OK) {
        *status = prepare_beside(path, guard, ".stale", &guard->stale);
    }
    if (*status == SPISOR_OK) {
        *status = prepare_beside(path, guard, ".new", &guard->own);
    }
    if (*status != SPISOR_OK) {
        release_guard(guard);
        return NULL;
    }
    return guard;
}

/**
 * Whether waiting on longer cannot help: something not a file stands at path, or the wait outlived any lock;
 * SPISOR_OUT_OF_MEMORY when memory ran out asking, SPISOR_OK to wait on.
 */
static spisor_status hopelessness(const char *path, double started) {
    runtime_entry_kind found = runtime_probe_entry(path);
    if (found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY) {
        return SPISOR_OUT_OF_MEMORY;
    }
    int hopeless = found == RUNTIME_ENTRY_DIRECTORY || runtime_now_milliseconds() - started > LONGEST_WAIT_MILLISECONDS;
    return hopeless ? SPISOR_REFUSED : SPISOR_OK;
}

static spisor_status refused_creating(runtime_entry_outcome created, const char *path, double started) {
    if (created == RUNTIME_ENTRY_OUT_OF_MEMORY) {
        return SPISOR_OUT_OF_MEMORY;
    }
    return created == RUNTIME_ENTRY_EXISTS ? hopelessness(path, started) : SPISOR_REFUSED;
}

static runtime_entry_outcome write_token(const char *path, const char *token) {
    return runtime_create_new_file(path, (const uint8_t *)token, strlen(token), 0);
}

/**
 * Has a file with the guard's token stand as the lock, never replacing one there, *unlinked counting how often in a row
 * that failed although no lock was seen.
 *
 * @implNote Linked whole rather than created and then written: a process ended in between would leave an empty lock,
 * which names nobody, so everyone would wait until it is old. A file system without links leaves no other way. The
 * file is written anew each time, as its age becomes the lock's.
 */
static runtime_entry_outcome place_lock(const runtime_holders_guard *guard, const char *path, int *unlinked) {
    runtime_entry_kind found = runtime_probe_entry(path);
    if (found != RUNTIME_ENTRY_MISSING) {
        *unlinked = 0;
        return found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY ? RUNTIME_ENTRY_OUT_OF_MEMORY : RUNTIME_ENTRY_EXISTS;
    }
    runtime_entry_outcome written = write_token(guard->own.path, guard->token);
    if (written != RUNTIME_ENTRY_DONE) {
        return written == RUNTIME_ENTRY_OUT_OF_MEMORY ? written : RUNTIME_ENTRY_FAILED;
    }
    int linked = spisor_link_prepared_file(&guard->own, &guard->lock);
    spisor_remove_prepared_file(&guard->own);
    if (linked) {
        return RUNTIME_ENTRY_DONE;
    }
    return ++*unlinked < LINKS_BEFORE_NONE ? RUNTIME_ENTRY_EXISTS : write_token(path, guard->token);
}

/** Waits for the lock at path and places the guard's there; as runtime_lock_holders answers. */
static spisor_status wait_for_lock(const runtime_holders_guard *guard, const char *path, double now) {
    double started = runtime_now_milliseconds();
    int unlinked = 0;
    for (;;) {
        runtime_entry_outcome placed = place_lock(guard, path, &unlinked);
        spisor_status refused = placed == RUNTIME_ENTRY_DONE ? SPISOR_OK : refused_creating(placed, path, started);
        if (placed == RUNTIME_ENTRY_DONE || refused != SPISOR_OK) {
            return refused;
        }
        int out_of_memory = 0;
        char *held = read_lock(path, &out_of_memory);
        if (out_of_memory) {
            return SPISOR_OUT_OF_MEMORY;
        }
        int stale = held != NULL && is_stale(path, held, now + (runtime_now_milliseconds() - started));
        if (stale) {
            remove_stale_lock(guard, held);
        }
        spisor_memory_release(held);
        if (!stale && unlinked == 0) {
            runtime_pause_milliseconds(LOCK_RETRY_MILLISECONDS);
        }
    }
}

/** @implNote The guard is made before the lock file, so memory running out never leaves a lock nobody holds. */
spisor_status runtime_lock_holders(const char *path, double now, runtime_holders_guard **guard) {
    *guard = NULL;
    char *token = new_token(now);
    spisor_status prepared = SPISOR_OUT_OF_MEMORY;
    runtime_holders_guard *made = token == NULL ? NULL : guard_of(path, token, &prepared);
    if (made == NULL) {
        return prepared;
    }
    spisor_status locked = wait_for_lock(made, path, now);
    if (locked != SPISOR_OK) {
        release_guard(made);
        return locked;
    }
    *guard = made;
    return SPISOR_OK;
}

void runtime_unlock_holders(runtime_holders_guard *guard) {
    if (guard == NULL) {
        return;
    }
    if (holds_text(&guard->lock, guard->token)) {
        spisor_remove_prepared_file(&guard->lock);
    }
    release_guard(guard);
}
