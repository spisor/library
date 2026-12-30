#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "cache_folders.h"
#include "catalog_call.h"
#include "directory_tree.h"
#include "file_times.h"
#include "holders.h"
#include "host_path.h"
#include "install_holds.h"
#include "process_alive.h"
#include "processes_ready.h"
#include "record_head.h"
#include "run_records.h"
#include "scratch_directory.h"
#include "spisor/allocation.h"
#include "spisor/file.h"

#if defined(_WIN32)
#include <process.h>
#define own_process_id() _getpid()
#else
#include <unistd.h>
#define own_process_id() getpid()
#endif

/**
 * @file
 * The frozen head of every record of a running process, as the files hold it, and what follows from it for a record of a
 * newer version. A change that turns this test red parts this version from every other: change the rest of a record.
 */

#define STATE RUNTIME_SCRATCH_PATH "/record-head"
#define HOST "head-host"
/** Past every process id a system gives. */
#define NO_PROCESS 4194304001.0

/** path is under STATE at place, or in that folder where place ends as one, as a JSON file. */
static void expect_place(const char *path, const char *place, const char *label) {
    char expected[1024];
    size_t length = (size_t)snprintf(expected, sizeof expected, "%s%s", STATE, place);
    int is_folder = expected[length - 1] == '/';
    char plain[1024];
    snprintf(plain, sizeof plain, "%s", path == NULL ? "" : path);
    for (char *each = plain; *each != 0; each++) {
        *each = *each == '\\' ? '/' : *each;
    }
    size_t whole = strlen(plain);
    int is_there = is_folder ? strncmp(plain, expected, length) == 0 && strchr(plain + length, '/') == NULL &&
                                   whole > length + 5 && strcmp(plain + whole - 5, ".json") == 0
                             : strcmp(plain, expected) == 0;
    if (!is_there) {
        fprintf(stderr, "%s: moved to %s from %s\n", label, plain, expected);
        check_failures++;
    }
}

static double own_pid(void) {
    return (double)own_process_id();
}

/** The record at path begins with `format`, `pid` and `started`, in that order, about this process. */
static void expect_head(const char *path, const char *label) {
    static const char *const NAMES[] = {"format", "pid", "started"};
    const double values[] = {1, own_pid(), runtime_process_start(own_pid())};
    cJSON *record = read_json_file(path);
    const cJSON *member = record == NULL ? NULL : record->child;
    for (size_t index = 0; index < 3; index++) {
        if (member == NULL || strcmp(member->string, NAMES[index]) != 0 || cJSON_GetNumberValue(member) != values[index]) {
            fprintf(stderr, "%s: member %zu is %s and not %s\n", label, index, member == NULL ? "missing" : member->string,
                    NAMES[index]);
            check_failures++;
        }
        member = member == NULL ? NULL : member->next;
    }
    cJSON_Delete(record);
}

static void every_record_of_a_running_process_begins_with_the_head(void) {
    cJSON *refusal = NULL;
    int out_of_memory = 0;
    spisor_prepared_path removal;
    cJSON *run = parsed("{\"a\": \"1.0.0\"}");
    start_empty_directory(STATE);
    runtime_processes_publication publication = {STATE, HOST, own_pid(), NULL, NULL, NULL, 0, NULL, NULL, 0, 0};
    CHECK(runtime_processes_ready(&publication, &refusal));
    expect_head(STATE "/processes/" HOST ".ready.json", "the ready record");

    runtime_holders_record holders = runtime_no_holders();
    holders.pid = own_pid();
    holders.process_start = runtime_process_start(own_pid());
    CHECK(runtime_write_holders(STATE "/processes/" HOST ".json", &holders) == SPISOR_OK);
    expect_head(STATE "/processes/" HOST ".json", "the holders");

    char *record = runtime_record_run(STATE, HOST, run, 5000, &removal, &out_of_memory);
    CHECK(record != NULL);
    expect_head(record, "the run record");
    spisor_release_prepared_path(&removal);
    spisor_memory_release(record);

    char *hold = runtime_hold_path(STATE);
    CHECK(runtime_hold_versions(hold, run) == SPISOR_OK);
    expect_head(hold, "the install's hold");
    spisor_memory_release(hold);
    cJSON_Delete(run);
    runtime_remove_tree(STATE);
}

/** The action its record names after a stamp, NULL for a start of any other kind. */
static void expect_action_kept(const char *action, const char *label) {
    int out_of_memory = 0;
    double stamped_at = 4000000000000.0;
    spisor_prepared_path removal;
    cJSON *run = parsed("{\"a\": \"1.0.0\"}");
    start_empty_directory(STATE);
    char *path = runtime_record_action(STATE, HOST, run, action, &removal, &out_of_memory);
    CHECK(path != NULL && runtime_stamp_run(STATE, HOST, path, run, 5000, &stamped_at) == RUNTIME_RUN_STAMPED);
    cJSON *record = read_json_file(path);
    CHECK(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(record, "aliveAt")) == stamped_at);
    const char *kept = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(record, "action"));
    CHECK(action == NULL ? kept == NULL : check_text(kept, action, label));
    cJSON_Delete(record);
    spisor_release_prepared_path(&removal);
    spisor_memory_release(path);
    cJSON_Delete(run);
    runtime_remove_tree(STATE);
}

static void expect_judged(const char *format, double pid, double started, int expected, const char *label) {
    char text[256];
    snprintf(text, sizeof text, format, pid, started);
    cJSON *record = parsed(text);
    if (runtime_is_newer_running(record) != expected) {
        fprintf(stderr, "%s: judged %s\n", label, expected ? "over" : "running");
        check_failures++;
    }
    cJSON_Delete(record);
}

static void a_newer_record_counts_while_its_process_runs(void) {
    double started = runtime_process_start(own_pid());
    expect_judged("{\"format\":2,\"pid\":%.0f,\"started\":%.0f}", own_pid(), started, 1, "a newer one that runs");
    expect_judged("{\"format\":2,\"pid\":%.0f,\"started\":%.0f}", own_pid(), started + 1, 0, "one whose id another process has");
    expect_judged("{\"format\":2,\"pid\":%.0f,\"started\":%.0f}", NO_PROCESS, started, 0, "one whose process is gone");
    expect_judged("{\"format\":2,\"pid\":%.0f}", own_pid(), 0, 1, "one that does not say when it started");
    expect_judged("{\"format\":2}", 0, 0, 0, "one that does not say which process");
    expect_judged("{\"format\":2,\"pid\":\"%.0f\"}", own_pid(), 0, 0, "one whose process is no number");
    expect_judged("{\"format\":2,\"pid\":null}", 0, 0, 0, "one of no process");
    expect_judged("{\"format\":1,\"pid\":%.0f,\"started\":%.0f}", own_pid(), started, 0, "one of this version");
    expect_judged("{\"pid\":%.0f,\"started\":%.0f}", own_pid(), started, 0, "one that states no format");
    CHECK(!runtime_is_newer_running(NULL));
}

/** Where every other version looks for the records and their locks: a path that changes here parts this one from them. */
static void the_records_and_their_locks_stay_where_every_version_looks(void) {
    static const struct {
        const char *id;
        const char *extension;
        const char *path;
    } PLACES[] = {
        {HOST, RUNTIME_JSON_EXTENSION, "/processes/head-host.json"},
        {HOST ".c", RUNTIME_JSON_EXTENSION, "/processes/head-host.c.json"},
        {HOST, RUNTIME_LAUNCH_LOCK_EXTENSION, "/processes/head-host.launch.lock"},
        {HOST, RUNTIME_HOLDERS_LOCK_EXTENSION, "/processes/head-host.lock"},
    };
    for (size_t index = 0; index < sizeof PLACES / sizeof PLACES[0]; index++) {
        char *problem = NULL;
        char *path = runtime_holders_path(STATE, PLACES[index].id, PLACES[index].extension, &problem);
        expect_place(path, PLACES[index].path, PLACES[index].path);
        spisor_memory_release(problem);
        spisor_memory_release(path);
    }
    start_empty_directory(STATE);
    cJSON *refusal = NULL;
    runtime_processes_publication publication = {STATE, HOST, own_pid(), NULL, NULL, NULL, 0, NULL, NULL, 0, 0};
    CHECK(runtime_processes_ready(&publication, &refusal));
    CHECK(spisor_probe_file(STATE "/processes/head-host.ready.json") == SPISOR_FILE_PRESENT);
    int out_of_memory = 0;
    spisor_prepared_path removal;
    cJSON *run = parsed("{\"a\": \"1.0.0\"}");
    char *record = runtime_record_run(STATE, HOST, run, 5000, &removal, &out_of_memory);
    char *hold = runtime_hold_path(STATE);
    expect_place(record, "/bundles/runs/head-host/", "a run record");
    expect_place(hold, "/bundles/installs/", "an install's hold");
    spisor_release_prepared_path(&removal);
    spisor_memory_release(hold);
    spisor_memory_release(record);
    cJSON_Delete(run);
    runtime_remove_tree(STATE);
}

/** Memory for a path is taken by its length, so an install would otherwise take more or less the later it comes. */
static void a_later_install_s_hold_has_as_long_a_name(void) {
    char *first = runtime_hold_path(STATE);
    size_t length = first == NULL ? 0 : strlen(first);
    CHECK(length > 0);
    for (int later = 0; later < 1000; later++) {
        char *hold = runtime_hold_path(STATE);
        CHECK(hold != NULL && strlen(hold) == length && strcmp(hold, first) != 0);
        spisor_memory_release(hold);
    }
    spisor_memory_release(first);
}

#if defined(_WIN32) || defined(__APPLE__)
#define DAY_MILLISECONDS 86400000.0

/** @implNote Linux counts from the system's own start, so nothing there tells the count from outside. */
static void a_process_s_start_is_counted_in_microseconds_since_1970(void) {
    double age = runtime_now_milliseconds() - runtime_process_start(own_pid()) / 1000.0;
    CHECK(age > -1000 && age < DAY_MILLISECONDS);
}
#endif

static void put(const char *path, const char *text) {
    CHECK(spisor_make_directories(STATE "/processes") == SPISOR_OK);
    CHECK(spisor_replace_file(path, (const uint8_t *)text, strlen(text)) == SPISOR_OK);
}

/** Only the loader's own records tell of its session, not those of one whose id goes on after a dot. */
static void a_newer_session_is_that_of_the_loader_alone(void) {
    static const char *const OWN[] = {HOST ".json", HOST ".ready.json", HOST ".c.json", HOST ".c.ready.json"};
    static const char *const OTHERS[] = {HOST ".more.c.json", HOST "-two.json", "other.json"};
    char text[128];
    char path[512];
    snprintf(text, sizeof text, "{\"format\":2,\"pid\":%.0f}", own_pid());
    for (size_t index = 0; index < sizeof OWN / sizeof OWN[0] + sizeof OTHERS / sizeof OTHERS[0]; index++) {
        int is_own = index < sizeof OWN / sizeof OWN[0];
        cJSON *refusal = NULL;
        start_empty_directory(STATE);
        snprintf(path, sizeof path, "%s/processes/%s", STATE, is_own ? OWN[index] : OTHERS[index - sizeof OWN / sizeof OWN[0]]);
        put(path, text);
        CHECK(runtime_is_newer_session_running(STATE, HOST, &refusal) == is_own && (refusal != NULL) == is_own);
        cJSON_Delete(refusal);
    }
    runtime_remove_tree(STATE);
}

/** What a power cut leaves of a record, whoever wrote it, is nobody's, and is written over. */
static void a_record_left_empty_or_cut_off_blocks_nobody(void) {
    static const char *const LEFT[] = {"", "{", "{\"format\":2", "{\"format\":2,\"pid\":", "{\"format\":2,\"pid\":null}"};
    static const char *const FILES[] = {STATE "/processes/" HOST ".json", STATE "/processes/" HOST ".ready.json"};
    for (size_t left = 0; left < sizeof LEFT / sizeof LEFT[0]; left++) {
        cJSON *refusal = NULL;
        start_empty_directory(STATE);
        for (size_t file = 0; file < sizeof FILES / sizeof FILES[0]; file++) {
            put(FILES[file], LEFT[left]);
        }
        CHECK(runtime_is_newer_session_running(STATE, HOST, &refusal) == 0 && refusal == NULL);
        runtime_holders_record holders;
        CHECK(runtime_read_holders(FILES[0], &holders) && isnan(holders.pid));
        runtime_free_holders(&holders);
        runtime_processes_publication publication = {STATE, HOST, own_pid(), NULL, NULL, NULL, 0, NULL, NULL, 0, 0};
        CHECK(runtime_processes_ready(&publication, &refusal) && refusal == NULL);
        expect_head(FILES[1], "the ready record written over what was left");
    }
    runtime_remove_tree(STATE);
}

/** A run, an install and a ready record a newer version left as it was ended are cleared as this version's own are. */
static void what_a_gone_newer_process_left_blocks_nobody(void) {
    static const char left[] = "{\"format\":2,\"pid\":4194304001,\"started\":5}";
    static const char *const FOLDERS[] = {STATE "/bundles/runs/" HOST, STATE "/bundles/installs", STATE "/processes"};
    static const char *const FILES[] = {STATE "/bundles/runs/" HOST "/5.json", STATE "/bundles/installs/5.json",
                                        STATE "/processes/" HOST ".ready.json", STATE "/processes/" HOST ".json"};
    cJSON *refusal = NULL;
    int has_newer = 0;
    start_empty_directory(STATE);
    for (size_t index = 0; index < sizeof FOLDERS / sizeof FOLDERS[0]; index++) {
        CHECK(spisor_make_directories(FOLDERS[index]) == SPISOR_OK);
    }
    for (size_t index = 0; index < sizeof FILES / sizeof FILES[0]; index++) {
        CHECK(spisor_replace_file(FILES[index], (const uint8_t *)left, sizeof left - 1) == SPISOR_OK);
    }
    CHECK(runtime_is_newer_session_running(STATE, HOST, &refusal) == 0 && refusal == NULL);
    cJSON *processes = NULL;
    cJSON *running = runtime_running_hosts(STATE, runtime_now_milliseconds(), &processes);
    CHECK(cJSON_GetArraySize(running) == 0 && processes != NULL && processes->child == NULL);
    cJSON_Delete(processes);
    cJSON *held = runtime_held_versions(STATE, runtime_now_milliseconds(), &has_newer);
    CHECK(cJSON_GetArraySize(held) == 0 && !has_newer);
    CHECK(spisor_probe_file(FILES[0]) == SPISOR_FILE_MISSING && spisor_probe_file(FILES[1]) == SPISOR_FILE_MISSING);
    runtime_processes_publication publication = {STATE, HOST, own_pid(), NULL, NULL, NULL, 0, NULL, NULL, 0, 0};
    CHECK(runtime_processes_ready(&publication, &refusal) && refusal == NULL);
    runtime_holders_record holders;
    CHECK(runtime_read_holders(FILES[3], &holders) && isnan(holders.pid) && holders.count == 0);
    runtime_free_holders(&holders);
    cJSON_Delete(held);
    cJSON_Delete(running);
    runtime_remove_tree(STATE);
}

int main(void) {
    every_record_of_a_running_process_begins_with_the_head();
    expect_action_kept("a", "a stamped action");
    expect_action_kept(NULL, "a stamped session");
    the_records_and_their_locks_stay_where_every_version_looks();
    a_later_install_s_hold_has_as_long_a_name();
#if defined(_WIN32) || defined(__APPLE__)
    a_process_s_start_is_counted_in_microseconds_since_1970();
#endif
    a_newer_record_counts_while_its_process_runs();
    a_newer_session_is_that_of_the_loader_alone();
    a_record_left_empty_or_cut_off_blocks_nobody();
    what_a_gone_newer_process_left_blocks_nobody();
    return check_summary("record_head_test");
}
