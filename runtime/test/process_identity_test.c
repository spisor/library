/**
 * @file
 * Who a process is beyond its id, and that nothing is ended by an id alone: neither the product nor a test ends a
 * program that got the id of one that ended.
 */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "check.h"
#include "directory_tree.h"
#include "child_process.h"
#include "known_process.h"
#include "pause.h"
#include "process_alive.h"
#include "process_image.h"
#include "process_start.h"
#include "processes_ready.h"
#include "scratch_directory.h"
#include "session_layers.h"
#include "allocation.h"
#include "file_times.h"
#include "spisor/file.h"

#if defined(_WIN32)
#include <process.h>
#define current_process_id() _getpid()
#else
#include <unistd.h>
#define current_process_id() getpid()
#endif

#define APART_MILLISECONDS 50
#define ENDING_ROUNDS 50
#define NEVER_AN_ID 4294967295.0

/** A program of this build that runs on for a minute unless ended. */
static child_process start_own(void) {
    static const char *const arguments[] = {"sleep", "60000"};
    child_process child = start_child(RUNTIME_BACKGROUND_FIXTURE_PATH, arguments, 2, 0, NULL);
    CHECK(child.pid > 0);
    runtime_pause_milliseconds(APART_MILLISECONDS);
    return child;
}

#define INSERTED_LIBRARIES "DYLD_INSERT_LIBRARIES"

#if defined(_WIN32)

static int has_child_ended(const child_process *child, char *how, size_t capacity) {
    DWORD code = 0;
    int ended = WaitForSingleObject(child->handle, 0) == WAIT_OBJECT_0;
    snprintf(how, capacity, "exit code %lu", ended && GetExitCodeProcess(child->handle, &code) ? (unsigned long)code : 0UL);
    return ended;
}

#else

static int has_child_ended(const child_process *child, char *how, size_t capacity) {
    int status = 0;
    int ended = waitpid((pid_t)child->pid, &status, WNOHANG) != 0;
    snprintf(how, capacity, "%s %d", WIFSIGNALED(status) ? "signal" : "exit code",
             WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status));
    return ended;
}

#endif

/** Fails naming how child ended, when it did, so that one ended by itself is told from one this test ended. */
static void expect_running(const child_process *child, const char *when) {
    char how[64];
    if (has_child_ended(child, how, sizeof how)) {
        fprintf(stderr, "the stranger ended %s, with %s\n", when, how);
        check_failures++;
    }
}

/**
 * A program that is none of this build's, as one of the user's would be.
 *
 * @implNote Started without the library a sanitizer has every child load on macOS, which a program of the system there
 * may be unable to load and then ends at once.
 */
static child_process start_stranger(void) {
#if defined(_WIN32)
    static const char *const arguments[] = {"-n", "60", "127.0.0.1"};
    char executable[MAX_PATH + 32];
    snprintf(executable, sizeof executable, "%s\\System32\\ping.exe", getenv("SystemRoot"));
    child_process child = start_child(executable, arguments, 3, 0, NULL);
#else
    static const char *const arguments[] = {"60"};
    const char *inserted = getenv(INSERTED_LIBRARIES);
    char *kept = inserted == NULL ? NULL : strdup(inserted);
    unsetenv(INSERTED_LIBRARIES);
    child_process child = start_child("/bin/sleep", arguments, 1, 0, NULL);
    if (kept != NULL) {
        setenv(INSERTED_LIBRARIES, kept, 1);
        free(kept);
    }
#endif
    CHECK(child.pid > 0);
    runtime_pause_milliseconds(APART_MILLISECONDS);
    return child;
}

static void finish_child(child_process *child) {
    kill_child(child);
    release_child(child);
}

static int names_a_start(const char *state, double pid) {
    runtime_processes_publication publication = {state, "fixture", pid, NULL, NULL, NULL, 1, NULL, NULL, 0, 0};
    int out_of_memory = 0;
    cJSON *refusal = NULL;
    CHECK(runtime_processes_ready(&publication, &refusal));
    cJSON *record = runtime_read_ready_record(state, "fixture", &out_of_memory);
    int names = cJSON_HasObjectItem(record, "started");
    cJSON_Delete(record);
    cJSON_Delete(refusal);
    return names;
}

/** Only the process itself is sure to be the one its id names; by the time another looks it up it may be a third's. */
static void a_record_says_when_its_writer_started_and_nothing_of_another(void) {
    static const char state[] = RUNTIME_SCRATCH_PATH "/process-identity";
    child_process other = start_own();
    start_empty_directory(state);
    CHECK(names_a_start(state, (double)current_process_id()));
    CHECK(!names_a_start(state, (double)other.pid));
    runtime_remove_tree(state);
    finish_child(&other);
}

/** Whoever starts a program learns when it started from the start, not from its id once it may have ended. */
static void a_start_answers_who_it_started(void) {
    cJSON *arguments = cJSON_Parse("[\"sleep\", \"60000\"]");
    runtime_detached_start start = {RUNTIME_BACKGROUND_FIXTURE_PATH, arguments, NULL, RUNTIME_SCRATCH_PATH,
                                    RUNTIME_DETACHED_NO_CONSOLE};
    runtime_detached_host host;
    char *problem = NULL;
    CHECK(runtime_start_detached(&start, &host, &problem));
    CHECK(host.started > 0 && host.started == runtime_process_start(host.pid));
    double pid = host.pid;
    double started = host.started;
    CHECK(runtime_release_detached(&host, &problem));
    CHECK(runtime_end_process(pid, started));
    cJSON_Delete(arguments);
}

static void a_process_keeps_its_start_and_no_other_has_it(void) {
    child_process first = start_own();
    child_process second = start_own();
    double started = runtime_process_start((double)first.pid);
    CHECK(started > 0);
    CHECK(runtime_process_start((double)first.pid) == started);
    CHECK(runtime_process_start((double)second.pid) > started);
    CHECK(runtime_is_process((double)first.pid, started));
    CHECK(!runtime_is_process((double)second.pid, started));
    kill_child(&first);
    CHECK(!runtime_is_process((double)first.pid, started));
    CHECK(runtime_process_start((double)first.pid) == 0);
    release_child(&first);
    finish_child(&second);
}

static void what_has_no_start_is_no_process(void) {
    child_process running = start_own();
    CHECK(!runtime_is_process((double)running.pid, 0));
    CHECK(!runtime_is_process((double)running.pid, NAN));
    CHECK(!runtime_end_process((double)running.pid, 0));
    CHECK(!runtime_end_process((double)running.pid, NAN));
    CHECK(runtime_process_is_alive((double)running.pid));
    CHECK(runtime_process_start(0) == 0);
    CHECK(runtime_process_start(-1) == 0);
    CHECK(runtime_process_start(NAN) == 0);
    CHECK(runtime_process_start(NEVER_AN_ID) == 0);
    finish_child(&running);
}

/** The id of one that ended, now another's: the start recorded with it is not the start of who has it now. */
static void a_reused_id_is_never_ended(void) {
    child_process ended = start_own();
    double recorded = runtime_process_start((double)ended.pid);
    child_process reused = start_own();
    CHECK(!runtime_end_process((double)reused.pid, recorded));
    runtime_pause_milliseconds(APART_MILLISECONDS);
    CHECK(runtime_process_is_alive((double)reused.pid));
    CHECK(runtime_end_process((double)ended.pid, recorded));
    double pid = (double)ended.pid;
    CHECK(wait_until(is_gone, &pid, 10000));
    finish_child(&reused);
    finish_child(&ended);
}

static void a_test_ends_the_process_it_met(void) {
    child_process own = start_own();
    meet_process(own.pid);
    CHECK(is_met_running(own.pid));
    CHECK(end_met_process(own.pid) == KNOWN_ENDED);
    CHECK(!is_met_running(own.pid));
    CHECK(end_met_process(own.pid) == KNOWN_GONE);
    finish_child(&own);
}

/** Linux has a program that ends run on for a moment without its image, in which its test takes it for no stranger. */
static void a_test_knows_its_process_while_that_ends(void) {
    static const char *const ends_at_once[] = {"background"};
    char image[4096];
    for (int round = 0; round < ENDING_ROUNDS; round++) {
        child_process brief = start_child(RUNTIME_BACKGROUND_FIXTURE_PATH, ends_at_once, 1, 0, NULL);
        meet_process(brief.pid);
        while (is_met_running(brief.pid) && read_process_image(brief.pid, image, sizeof image)) {
        }
        CHECK(end_met_process(brief.pid) != KNOWN_NOT_PROVEN);
        finish_child(&brief);
    }
}

/** An id read long after it was noted may be another's by then, which only the start noted with it tells. */
static void a_test_takes_nobody_for_a_process_whose_start_was_noted(void) {
    forget_met_processes();
    child_process ended = start_own();
    double noted = runtime_process_start((double)ended.pid);
    finish_child(&ended);
    child_process with_its_id = start_own();
    meet_noted_process(with_its_id.pid, noted);
    CHECK(!is_met_running(with_its_id.pid));
    CHECK(end_met_process(with_its_id.pid) == KNOWN_GONE);
    CHECK(runtime_process_is_alive((double)with_its_id.pid));
    finish_child(&with_its_id);
}

/** @implNote Windows soon gives the id of an ended process on, and one met under it before is gone, not unproven. */
static void a_test_leaves_what_it_cannot_prove_to_be_its_own(void) {
    forget_met_processes();
    child_process never_met = start_own();
    child_process stranger = start_stranger();
    CHECK(end_met_process(never_met.pid) == KNOWN_NOT_PROVEN);
    expect_running(&stranger, "before it was met");
    meet_process(stranger.pid);
    known_end answered = end_met_process(stranger.pid);
    if (answered != KNOWN_NOT_PROVEN) {
        fprintf(stderr, "the stranger was taken for one that %s\n", answered == KNOWN_GONE ? "is gone" : "may be ended");
        check_failures++;
    }
    runtime_pause_milliseconds(APART_MILLISECONDS);
    CHECK(runtime_process_is_alive((double)never_met.pid));
    expect_running(&stranger, "after it was to be left alone");
    CHECK(end_met_process(0) == KNOWN_GONE);
    finish_child(&stranger);
    finish_child(&never_met);
}

/** A program of the user's made to stand still would do so for ever. */
static void a_test_holds_still_only_what_it_met(void) {
    forget_met_processes();
    child_process own = start_own();
    child_process never_met = start_own();
    child_process stranger = start_stranger();
    meet_process(own.pid);
    meet_process(stranger.pid);
    CHECK(hold_met_process(own.pid, 1) == KNOWN_TOLD);
    CHECK(hold_met_process(own.pid, 0) == KNOWN_TOLD);
    CHECK(hold_met_process(never_met.pid, 1) == KNOWN_NOT_PROVEN);
    CHECK(hold_met_process(stranger.pid, 1) == KNOWN_NOT_PROVEN);
    finish_child(&stranger);
    finish_child(&never_met);
    CHECK(end_met_process(own.pid) == KNOWN_ENDED);
    CHECK(hold_met_process(own.pid, 1) == KNOWN_GONE);
    finish_child(&own);
}

/** Linux counts a start from the boot, so without the boot in it one of today would pass for the same tick of yesterday. */
static void a_start_is_told_from_the_same_tick_of_another_boot(void) {
#if defined(__linux__)
    double ticks_of_twenty_years = 20.0 * 366 * 24 * 60 * 60 * (double)sysconf(_SC_CLK_TCK);
    double started = runtime_process_start((double)current_process_id());
    CHECK(started > ticks_of_twenty_years && started < 4503599627370496.0 && floor(started) == started);
#endif
}

/** As on a user's PC, where Windows shows a dialog for such a program and waits for someone to close it. */
static void a_program_that_is_none_is_refused_at_once(void) {
#if defined(_WIN32)
    static const char path[] = RUNTIME_SCRATCH_PATH "/no-program.exe";
    static const char text[] = "no program here";
    runtime_detached_start start = {path, NULL, NULL, RUNTIME_SCRATCH_PATH, RUNTIME_DETACHED_NO_CONSOLE};
    runtime_detached_host host;
    char *problem = NULL;
    UINT mode = SetErrorMode(0);
    CHECK(spisor_replace_file(path, (const uint8_t *)text, sizeof text - 1) == SPISOR_OK);
    double since = runtime_now_milliseconds();
    CHECK(!runtime_start_detached(&start, &host, &problem));
    if (problem == NULL || strstr(problem, "Windows error ") == NULL) {
        fprintf(stderr, "a program that is none was refused with \"%s\"\n", problem == NULL ? "" : problem);
        check_failures++;
    }
    CHECK(runtime_now_milliseconds() - since < 5000);
    CHECK(GetThreadErrorMode() == 0);
    SetErrorMode(mode);
    spisor_memory_release(problem);
    remove(path);
#endif
}

int main(void) {
    a_process_keeps_its_start_and_no_other_has_it();
    a_record_says_when_its_writer_started_and_nothing_of_another();
    a_start_answers_who_it_started();
    what_has_no_start_is_no_process();
    a_reused_id_is_never_ended();
    a_test_ends_the_process_it_met();
    a_test_knows_its_process_while_that_ends();
    a_test_takes_nobody_for_a_process_whose_start_was_noted();
    a_test_leaves_what_it_cannot_prove_to_be_its_own();
    a_start_is_told_from_the_same_tick_of_another_boot();
    a_program_that_is_none_is_refused_at_once();
    a_test_holds_still_only_what_it_met();
    return check_summary("process_identity_test");
}
