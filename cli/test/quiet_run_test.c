#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <pthread.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif

#include "allocation.h"
#include "allocation_failure.h"
#include "cJSON.h"
#include "check.h"
#include "cli/quiet_run.h"
#include "quiet_process.h"
#include "spisor/file.h"
#include "spisor/json_allocation.h"

/** @file What a quiet run of graft (graft.c) says, and what is left of it when it is stopped, times out or ends. */

#define PATIENT_MILLISECONDS 60000
#define MOST_BYTES 100000
/** A little more than graft waits before it marks that it outlived. */
#define OUTLIVED_MILLISECONDS 8000

static void pause_milliseconds(unsigned milliseconds) {
#if defined(_WIN32)
    Sleep(milliseconds);
#else
    struct timespec pause = {milliseconds / 1000, (long)(milliseconds % 1000) * 1000000L};
    nanosleep(&pause, NULL);
#endif
}

/** A run of graft with the NULL-ended words, its arguments freed by finish. */
static cli_quiet_run run_of(const char *const *words) {
    cJSON *arguments = cJSON_CreateArray();
    for (; *words != NULL; words++) {
        cJSON_AddItemToArray(arguments, cJSON_CreateString(*words));
    }
    cli_quiet_run run = {.executable = GRAFT_PATH,
                         .arguments = arguments,
                         .timeout_milliseconds = PATIENT_MILLISECONDS,
                         .most_bytes = MOST_BYTES};
    return run;
}

/** Makes run one that can be left, which only one with a stop is, or with 0 one that cannot. */
static void let_be_left(cli_quiet_run *run, int may_be_left) {
    run->stop = may_be_left ? cli_open_quiet_stop() : NULL;
    run->may_be_left = may_be_left;
    CHECK(!may_be_left || run->stop != NULL);
}

static void finish(cli_quiet_run *run, cli_quiet_answer *answer) {
    cJSON_Delete((cJSON *)run->arguments);
    cli_free_quiet_stop(run->stop);
    cli_free_quiet_answer(answer);
}

/** Runs run, expected to answer, showing the refusal of one that did not. */
static cli_quiet_answer answer_of(const cli_quiet_run *run) {
    cli_quiet_answer answer;
    cJSON *refusal = NULL;
    if (!cli_run_quietly(run, &answer, &refusal)) {
        char *shown = cJSON_PrintUnformatted(refusal);
        fprintf(stderr, "no answer: %s\n", shown == NULL ? "out of memory" : shown);
        cJSON_free(shown);
        check_failures++;
    }
    cJSON_Delete(refusal);
    return answer;
}

/** Runs run, expected to give no answer, its refusal holding said. */
static void expect_refusal(const cli_quiet_run *run, const char *said) {
    cli_quiet_answer answer;
    cJSON *refusal = NULL;
    CHECK(!cli_run_quietly(run, &answer, &refusal));
    CHECK(answer.output == NULL && answer.errors == NULL);
    const char *message = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(refusal, "message"));
    if (message == NULL || strstr(message, said) == NULL || strstr(message, run->executable) == NULL) {
        fprintf(stderr, "refused with \"%s\", expected \"%s\"\n", message == NULL ? "(nothing)" : message, said);
        check_failures++;
    }
    cJSON_Delete(refusal);
}

static void answers_both_streams_and_the_exit_code(void) {
    cli_quiet_run run = run_of((const char *const[]){"say", "a pear\n\xC3\xA9", "too ripe", "3", NULL});
    cli_quiet_answer answer = answer_of(&run);
    CHECK(answer.exit_code == 3);
    check_text(answer.output, "a pear\n\xC3\xA9", "output");
    check_text(answer.errors, "too ripe", "errors");
    CHECK(!answer.is_output_cut && !answer.is_errors_cut);
    finish(&run, &answer);
}

static void has_a_standard_input_that_is_at_its_end(void) {
    cli_quiet_run run = run_of((const char *const[]){"count-input", NULL});
    cli_quiet_answer answer = answer_of(&run);
    check_text(answer.output, "0", "bytes of standard input");
    finish(&run, &answer);
}

static void cuts_what_is_too_long_of(int may_be_left) {
    cli_quiet_run run = run_of((const char *const[]){"flood", "200000", NULL});
    let_be_left(&run, may_be_left);
    cli_quiet_answer answer = answer_of(&run);
    CHECK(answer.output != NULL && strlen(answer.output) == MOST_BYTES && answer.is_output_cut);
    CHECK(answer.errors != NULL && strlen(answer.errors) == CLI_QUIET_ERRORS_BYTES && answer.is_errors_cut);
    finish(&run, &answer);

    run = run_of((const char *const[]){"flood", "4096", NULL});
    let_be_left(&run, may_be_left);
    run.most_bytes = 4096;
    answer = answer_of(&run);
    CHECK(answer.output != NULL && strlen(answer.output) == 4096 && !answer.is_output_cut && !answer.is_errors_cut);
    finish(&run, &answer);

    run = run_of((const char *const[]){"say", "\xC3\xA9\xC3\xA9", "", "0", NULL});
    let_be_left(&run, may_be_left);
    run.most_bytes = 3;
    answer = answer_of(&run);
    check_text(answer.output, "\xC3\xA9", "whole characters");
    CHECK(answer.is_output_cut);
    finish(&run, &answer);
}

static void cuts_what_is_too_long_and_says_so(void) {
    cuts_what_is_too_long_of(0);
    cuts_what_is_too_long_of(1);
}

static void ends_one_that_fills_the_disk(void) {
    cli_quiet_run run = run_of((const char *const[]){"flood-on", "160000000", NULL});
    cli_quiet_answer none = {0};
    let_be_left(&run, 1);
    expect_refusal(&run, "it wrote more than anybody reads and was stopped");
    finish(&run, &none);
}

#if defined(_WIN32)
#define TEMPORARY_FOLDER_NAME "TMP"
#else
#define TEMPORARY_FOLDER_NAME "TMPDIR"
#endif

/** Names folder, NULL for none, as the system's temporary folder of this process. */
static void name_temporary_folder(const char *folder) {
#if defined(_WIN32)
    CHECK(_putenv_s(TEMPORARY_FOLDER_NAME, folder == NULL ? "" : folder) == 0);
#else
    CHECK((folder == NULL ? unsetenv(TEMPORARY_FOLDER_NAME) : setenv(TEMPORARY_FOLDER_NAME, folder, 1)) == 0);
#endif
}

static void names_the_temporary_folder_that_takes_no_file(void) {
    const char *named = getenv(TEMPORARY_FOLDER_NAME);
    char before[4096];
    snprintf(before, sizeof before, "%s", named == NULL ? "" : named);
    cli_quiet_run run = run_of((const char *const[]){"say", "a pear", "", "0", NULL});
    let_be_left(&run, 1);
    name_temporary_folder(SCRATCH_PATH "/no shed");
    expect_refusal(&run, "no shed");
    expect_refusal(&run, "the temporary folder takes no file");
    run.may_be_left = 0;
    cli_quiet_answer answer = answer_of(&run);
    check_text(answer.output, "a pear", "one that needs no file");
    name_temporary_folder(named == NULL ? NULL : before);
    finish(&run, &answer);
}

static void runs_in_the_folder_it_is_given(void) {
    cli_quiet_run run = run_of((const char *const[]){"name-folder", NULL});
    CHECK(spisor_make_directories(SCRATCH_PATH "/an orchard") == SPISOR_OK);
    run.directory = SCRATCH_PATH "/an orchard";
    cli_quiet_answer answer = answer_of(&run);
    CHECK(answer.output != NULL && strstr(answer.output, "an orchard") != NULL);
    cli_free_quiet_answer(&answer);
    run.directory = SCRATCH_PATH "/no orchard";
    expect_refusal(&run, "there is no folder " SCRATCH_PATH "/no orchard");
    finish(&run, &answer);
}

static void runs_under_the_environment_it_is_given(void) {
#if defined(_WIN32)
    cli_quiet_run run = {.executable = SCRATCH_PATH "/tell.cmd"};
    static const char batch[] = "@\"" GRAFT_PATH "\" say %FRUIT%-%1 \"\" 0\r\n";
    CHECK(spisor_replace_file(run.executable, (const uint8_t *)batch, sizeof batch - 1) == SPISOR_OK);
    cJSON *arguments = cJSON_CreateStringArray((const char *const[]){"tree"}, 1);
    const char *said = "pear-tree";
#else
    cli_quiet_run run = {.executable = "/bin/sh"};
    cJSON *arguments = cJSON_CreateStringArray((const char *const[]){"-c", "printf %s-tree $FRUIT"}, 2);
    const char *said = "pear-tree";
#endif
    cJSON *environment = cJSON_CreateObject();
    cJSON_AddStringToObject(environment, "FRUIT", "pear");
    run.arguments = arguments;
    run.environment = environment;
    run.timeout_milliseconds = PATIENT_MILLISECONDS;
    run.most_bytes = MOST_BYTES;
    cli_quiet_answer answer = answer_of(&run);
    check_text(answer.output, said, "a variable");
    finish(&run, &answer);
    cJSON_Delete(environment);
}

static void refuses_a_program_that_is_not_there(void) {
    cli_quiet_run run = {.executable = SCRATCH_PATH "/no-tree.exe", .most_bytes = 1};
    expect_refusal(&run, "could not be started");
}

#if defined(_WIN32)
static void refuses_an_argument_that_is_no_utf8(void) {
    static const char *const WORDS[] = {"plum\xFF", NULL};
    cli_quiet_run run = run_of(WORDS);
    expect_refusal(&run, "one of its arguments is no valid UTF-8");
    cJSON_Delete((cJSON *)run.arguments);
}
#endif

/** The folder name below the scratch folder, emptied of the marks of a run before. */
static char *fresh_folder(const char *name) {
    static char paths[4][4096];
    static int next = 0;
    static const char *const marks[] = {"started", "outlived"};
    char *folder = paths[next++];
    char mark[8192];
    snprintf(folder, sizeof paths[0], "%s/%s", SCRATCH_PATH, name);
    CHECK(spisor_make_directories(folder) == SPISOR_OK);
    for (int index = 0; index < 2; index++) {
        snprintf(mark, sizeof mark, "%s/%s", folder, marks[index]);
        remove(mark);
    }
    return folder;
}

static int is_marked(const char *folder, const char *name) {
    char mark[8192];
    snprintf(mark, sizeof mark, "%s/%s", folder, name);
    return spisor_probe_file(mark) == SPISOR_FILE_PRESENT;
}

/** The time is up after graft started another, which has marked that by then. */
static const char *times_out(void) {
    char *folder = fresh_folder("timed-out");
    cli_quiet_run run = run_of((const char *const[]){"stay", folder, NULL});
    cli_quiet_answer none = {0};
    run.timeout_milliseconds = 3000;
    expect_refusal(&run, "took longer than 3000 ms");
    CHECK(is_marked(folder, "started"));
    finish(&run, &none);
    return folder;
}

typedef struct stop_request {
    cli_quiet_stop *stop;
    const char *folder;
} stop_request;

/** Stops the run once what it started has marked that. */
static void stop_once_started(const stop_request *request) {
    for (int waited = 0; !is_marked(request->folder, "started") && waited < PATIENT_MILLISECONDS; waited += 20) {
        pause_milliseconds(20);
    }
    cli_request_quiet_stop(request->stop);
}

#if defined(_WIN32)
typedef HANDLE test_thread;

static DWORD WINAPI stop_run(LPVOID request) {
    stop_once_started(request);
    return 0;
}

static test_thread start_thread(stop_request *request) {
    return CreateThread(NULL, 0, stop_run, request, 0, NULL);
}

static void join_thread(test_thread thread) {
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
}
#else
typedef pthread_t test_thread;

static void *stop_run(void *request) {
    stop_once_started(request);
    return NULL;
}

static test_thread start_thread(stop_request *request) {
    pthread_t thread;
    CHECK(pthread_create(&thread, NULL, stop_run, request) == 0);
    return thread;
}

static void join_thread(test_thread thread) {
    pthread_join(thread, NULL);
}
#endif

#define HELD_TIMEOUT_MILLISECONDS 5000
#define HELD_MILLISECONDS 6000

static void await_mark(const char *folder) {
    while (!is_marked(folder, "started")) {
        pause_milliseconds(10);
    }
}

#if defined(_WIN32)
#define LATE_BYTES "3000"
typedef HANDLE holder;

typedef struct hold_request {
    HANDLE held;
    const char *folder;
} hold_request;

static hold_request asked_hold;

static DWORD WINAPI hold_it(void *request) {
    const hold_request *asked = request;
    await_mark(asked->folder);
    SuspendThread(asked->held);
    Sleep(HELD_MILLISECONDS);
    ResumeThread(asked->held);
    CloseHandle(asked->held);
    return 0;
}

/** Holds this thread still from the mark in folder on, past the time of the run. */
static holder hold_this(const char *folder) {
    asked_hold.held = OpenThread(THREAD_SUSPEND_RESUME, FALSE, GetCurrentThreadId());
    asked_hold.folder = folder;
    return CreateThread(NULL, 0, hold_it, &asked_hold, 0, NULL);
}

static void end_holder(holder thread) {
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
}
#else
#define LATE_BYTES "20000"
typedef pid_t holder;

/** Holds this process still from the mark in folder on, past the time of the run. */
static holder hold_this(const char *folder) {
    pid_t held = getpid();
    pid_t child = fork();
    if (child == 0) {
        await_mark(folder);
        kill(held, SIGSTOP);
        pause_milliseconds(HELD_MILLISECONDS);
        kill(held, SIGCONT);
        _exit(0);
    }
    return child;
}

static void end_holder(holder process) {
    waitpid(process, NULL, 0);
}
#endif

/** Of a run that ended in time and is looked at only later, as after a Ctrl+Z, no part of the answer is missing. */
static void answers_whole_when_its_end_is_seen_late(void) {
    char *folder = fresh_folder("late");
    cli_quiet_run run = run_of((const char *const[]){"say-late", folder, LATE_BYTES, NULL});
    run.timeout_milliseconds = HELD_TIMEOUT_MILLISECONDS;
    holder holding = hold_this(folder);
    cli_quiet_answer answer = answer_of(&run);
    end_holder(holding);
    if (answer.output == NULL || strlen(answer.output) != (size_t)atoi(LATE_BYTES) || answer.is_output_cut) {
        fprintf(stderr, "%zu bytes came of " LATE_BYTES "\n", answer.output == NULL ? 0 : strlen(answer.output));
        check_failures++;
    }
    finish(&run, &answer);
}

static const char *is_stopped_from_another_thread(void) {
    char *folder = fresh_folder("stopped");
    cli_quiet_run run = run_of((const char *const[]){"stay", folder, NULL});
    cli_quiet_answer none = {0};
    stop_request request = {cli_open_quiet_stop(), folder};
    run.stop = request.stop;
    test_thread thread = start_thread(&request);
    expect_refusal(&run, "it was stopped");
    join_thread(thread);
    CHECK(is_marked(folder, "started"));
    expect_refusal(&run, "it was stopped");
    finish(&run, &none);
    return folder;
}

static const char *leaves_what_it_started_when_it_ends(void) {
    char *folder = fresh_folder("left");
    cli_quiet_run run = run_of((const char *const[]){"leave", folder, NULL});
    cli_quiet_answer answer = answer_of(&run);
    CHECK(answer.exit_code == 0);
    finish(&run, &answer);
    return folder;
}

static void ends_all_it_started_unless_it_ends_itself(void) {
    const char *timed_out = times_out();
    const char *stopped = is_stopped_from_another_thread();
    const char *left = leaves_what_it_started_when_it_ends();
    pause_milliseconds(OUTLIVED_MILLISECONDS);
    CHECK(!is_marked(timed_out, "outlived"));
    CHECK(!is_marked(stopped, "outlived"));
    CHECK(is_marked(left, "outlived"));
}

#if defined(_WIN32)
#define SHIM_HEAD                                                                                                      \
    "@ECHO off\r\nGOTO start\r\n:find_dp0\r\nSET dp0=%~dp0\r\nEXIT /b\r\n:start\r\nSETLOCAL\r\nCALL :find_dp0\r\n"

static void opens_no_window(void) {
    cli_quiet_run run = run_of((const char *const[]){"window", NULL});
    cli_quiet_answer answer = answer_of(&run);
    check_text(answer.output, "none", "window");
    finish(&run, &answer);
}

/** An argument the command shell would act on comes through whole, since no shell stands between. */
static void starts_the_program_behind_an_npm_shim(void) {
    static const char shim[] = SHIM_HEAD "\"%dp0%\\graft.exe\"   %*\r\n";
    cli_quiet_run run = run_of((const char *const[]){"say", "a\nb & \"c\" %PATH%", "", "4", NULL});
    CHECK(CopyFileA(GRAFT_PATH, SCRATCH_PATH "/graft.exe", FALSE));
    CHECK(spisor_replace_file(SCRATCH_PATH "/graft.cmd", (const uint8_t *)shim, sizeof shim - 1) == SPISOR_OK);
    run.executable = SCRATCH_PATH "/graft.cmd";
    cli_quiet_answer answer = answer_of(&run);
    check_text(answer.output, "a\nb & \"c\" %PATH%", "through a shim");
    CHECK(answer.exit_code == 4);
    finish(&run, &answer);
}

static void refuses_what_another_batch_file_would_cut(void) {
    cli_quiet_run run = run_of((const char *const[]){"a\nb", NULL});
    run.executable = SCRATCH_PATH "/tell.cmd";
    cli_quiet_answer none = {0};
    expect_refusal(&run, "is a batch file");
    finish(&run, &none);
}
#endif

/** Fails each allocation in turn: the run answers, or says that memory ran out and leaves nothing. */
static void answers_or_says_that_memory_ran_out_of(int may_be_left, allocation_failure_mode mode) {
    cli_quiet_run run = run_of((const char *const[]){"say", "a pear", "ripe", "0", NULL});
    let_be_left(&run, may_be_left);
    int has_failed = 1;
    for (uint64_t attempt = 1; has_failed && check_failures == 0; attempt++) {
        cli_quiet_answer answer;
        cJSON *refusal = NULL;
        int64_t blocks = spisor_memory_live_blocks();
        fail_allocation(mode, attempt);
        int answered = cli_run_quietly(&run, &answer, &refusal);
        has_failed = spisor_memory_failed();
        spisor_memory_fail_at(0);
        if (has_failed ? answered || refusal != NULL : !answered) {
            fprintf(stderr, "failing allocation %llu%s: answered %d\n", (unsigned long long)attempt,
                    allocation_failure_mode_name(mode), answered);
            check_failures++;
        }
        cJSON_Delete(refusal);
        cli_free_quiet_answer(&answer);
        CHECK(spisor_memory_live_blocks() == blocks);
    }
    finish(&run, &(cli_quiet_answer){0});
}

static void answers_or_says_that_memory_ran_out(allocation_failure_mode mode) {
    answers_or_says_that_memory_ran_out_of(0, mode);
    answers_or_says_that_memory_ran_out_of(1, mode);
}

static void says_of_a_program_not_started_that_it_may_still_run(void) {
    char reason[SPISOR_QUIET_REASON_BYTES];
    spisor_quiet_end end = {SPISOR_QUIET_NOT_STARTED, 0, 5, 1};
    spisor_quiet_reason(&end, reason);
    CHECK(strstr(reason, SPISOR_QUIET_MAY_STILL_RUN) != NULL);
    end.may_still_run = 0;
    spisor_quiet_reason(&end, reason);
    CHECK(strstr(reason, SPISOR_QUIET_MAY_STILL_RUN) == NULL);
}

int main(void) {
    spisor_json_use_library_allocator();
    int64_t blocks = spisor_memory_live_blocks();
    CHECK(spisor_make_directories(SCRATCH_PATH) == SPISOR_OK);
    answers_both_streams_and_the_exit_code();
    has_a_standard_input_that_is_at_its_end();
    cuts_what_is_too_long_and_says_so();
    ends_one_that_fills_the_disk();
    names_the_temporary_folder_that_takes_no_file();
    runs_in_the_folder_it_is_given();
    runs_under_the_environment_it_is_given();
    refuses_a_program_that_is_not_there();
#if defined(_WIN32)
    refuses_an_argument_that_is_no_utf8();
#endif
    says_of_a_program_not_started_that_it_may_still_run();
    in_every_failure_mode(answers_or_says_that_memory_ran_out);
#if defined(_WIN32)
    opens_no_window();
    starts_the_program_behind_an_npm_shim();
    refuses_what_another_batch_file_would_cut();
#endif
    answers_whole_when_its_end_is_seen_late();
    ends_all_it_started_unless_it_ends_itself();
    CHECK(spisor_memory_live_blocks() == blocks);
    return check_summary("cli_quiet_run_test");
}
