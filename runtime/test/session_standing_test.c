#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "check.h"
#include "file_times.h"
#include "thread.h"
#include "process_alive.h"
#include "runtime/session.h"
#include "scratch_directory.h"
#include "session_list.h"
#include "session_repairs.h"
#include "session_standing.h"

#if defined(_WIN32)
#include <process.h>
#define current_process_id() _getpid()
#else
#include <unistd.h>
#define current_process_id() getpid()
#endif

/**
 * @file
 * How a plugin the session was to run stands, told from a run of the front door: each word the records leave of a layer
 * is one state, and what they leave unsaid is refused or given up, never read as a session without that plugin.
 */

#define PLACE RUNTIME_SCRATCH_PATH "/session-standing"
#define SERVICE "acme.provider"
#define LISTENS PLACE "/far.sock"
#define SECRET "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"

static void write_text(const char *rest, const char *text) {
    char path[1200];
    snprintf(path, sizeof path, PLACE "/%s", rest);
    char *end = strrchr(path, '/');
    *end = '\0';
    CHECK(spisor_make_directories(path) == SPISOR_OK);
    *end = '/';
    CHECK(spisor_replace_file(path, (const uint8_t *)text, strlen(text)) == SPISOR_OK);
}

static void write_plugin(const char *id, const char *language, const char *provides) {
    char rest[256];
    char manifest[512];
    snprintf(rest, sizeof rest, "cache/bundles/%s/1.0.0/.stored.json", id);
    write_text(rest, "{\"files\":{}}");
    snprintf(manifest, sizeof manifest, "{\"id\": \"%s\", \"version\": \"1.0.0\", \"language\": \"%s\", %s}", id, language, provides);
    snprintf(rest, sizeof rest, "cache/bundles/%s/1.0.0/plugin.json", id);
    write_text(rest, manifest);
}

/** The layer of `far` as this process runs it: its holders record and, unless record is NULL, its ready record with it. */
static void write_layer(const char *record) {
    char text[1024];
    double now = runtime_now_milliseconds();
    snprintf(text, sizeof text,
             "{\"pid\": %d, \"aliveAt\": %.0f, \"aliveAwake\": %.0f, \"checkMilliseconds\": 60000, \"holders\": [%d], \"holderStarts\": [0]}",
             (int)current_process_id(), now, floor(runtime_clock_milliseconds()), (int)current_process_id());
    write_text("state/processes/loader.far.json", text);
    if (record != NULL) {
        snprintf(text, sizeof text, "{\"pid\": %d, \"publishedAt\": %.0f, %s}", (int)current_process_id(), now, record);
        write_text("state/processes/loader.far.ready.json", text);
    }
}

static cJSON *new_wire(void) {
    return cJSON_Parse("{\"secret\": \"" SECRET "\", \"endpoints\": {\"far\": \"" LISTENS "\"}}");
}

static void write_wire(const cJSON *wire) {
    char *text = cJSON_PrintUnformatted(wire);
    write_text("state/wire/loader.json", text);
    cJSON_free(text);
}

static void start_place(void) {
    start_empty_directory(PLACE);
    write_plugin("door", "near", "\"capabilities\": {\"provides\": [\"acme.door\"]}");
    write_plugin("here", "near", "\"services\": {\"provides\": [\"" SERVICE "\"]}");
    write_plugin("there", "far", "\"capabilities\": {\"provides\": [\"" SERVICE "\"]}");
}

typedef struct asking {
    const char *planned;
    const char *enabled;
    const char *connected;
    int is_active;
    const char *failed;
    const char *own;
    const char *chosen;
} asking;

#define BOTH "{\"door\": \"1.0.0\", \"here\": \"1.0.0\", \"there\": \"1.0.0\", \"near-host\": \"3.0.0\"}"
#define CONNECTED "{\"imports\": [\"" LISTENS "\"]}"

/** Asks and expects `here <state>, there <state>` as expected, or a refusal naming refused. */
static void expect_told(asking asked, const char *expected, const char *refused, const char *label) {
    cJSON *run = cJSON_Parse(asked.planned);
    cJSON *chosen = cJSON_Parse("{\"door\": true, \"here\": true, \"there\": true, \"gone\": true}");
    cJSON *planned = runtime_session_describe(PLACE "/cache", run, chosen);
    cJSON *enabled = cJSON_Parse(asked.enabled == NULL ? asked.planned : asked.enabled);
    cJSON *connected = asked.connected == NULL ? NULL : cJSON_Parse(asked.connected);
    cJSON *failed = asked.failed == NULL ? NULL : cJSON_Parse(asked.failed);
    cJSON *own = cJSON_Parse(asked.own == NULL ? "{\"door\": true, \"here\": true}" : asked.own);
    cJSON *enabled_now = asked.chosen == NULL ? NULL : cJSON_Parse(asked.chosen);
    runtime_session_view view = {PLACE "/state", PLACE "/cache", "loader",        "near", "near",     planned,
                                 own,            connected,      asked.is_active, failed, enabled_now};
    cJSON *refusal = NULL;
    cJSON *told = runtime_session_standing(&view, enabled, SERVICE, &refusal);
    char text[512] = "";
    const cJSON *each;
    cJSON_ArrayForEach(each, told) {
        size_t used = strlen(text);
        snprintf(text + used, sizeof text - used, "%s%s %d", used == 0 ? "" : ", ",
                 cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(each, "id")),
                 (int)cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(each, "state")));
        CHECK(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(each, "reason")) != NULL);
    }
    const char *message = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(refusal, "message"));
    check_text(told == NULL ? "refused" : text, refused != NULL ? "refused" : expected, label);
    if (refused != NULL && (message == NULL || strstr(message, refused) == NULL)) {
        fprintf(stderr, "%s: expected a refusal naming \"%s\", got \"%s\"\n", label, refused, message == NULL ? "(none)" : message);
        check_failures++;
    }
    cJSON_Delete(told);
    cJSON_Delete(refusal);
    cJSON_Delete(failed);
    cJSON_Delete(connected);
    cJSON_Delete(enabled);
    cJSON_Delete(planned);
    cJSON_Delete(chosen);
    cJSON_Delete(enabled_now);
    cJSON_Delete(own);
    cJSON_Delete(run);
}

static void expect_there(runtime_session_state state, const char *label) {
    char expected[64];
    snprintf(expected, sizeof expected, "here 1, there %d", (int)state);
    expect_told((asking){BOTH, NULL, CONNECTED, 1, NULL, NULL, NULL}, expected, NULL, label);
}

static void a_plugin_of_the_runs_own_layer_stands_as_its_activation_went(void) {
    const char *own = "{\"door\": \"1.0.0\", \"here\": \"1.0.0\"}";
    start_place();
    expect_told((asking){own, NULL, NULL, 0, NULL, NULL, NULL}, "here 2", NULL, "not activated yet");
    expect_told((asking){own, NULL, NULL, 1, NULL, NULL, NULL}, "here 1", NULL, "activated, without a session record");
    expect_told((asking){own, NULL, NULL, 1, "{\"here\": \"no key\"}", NULL, NULL}, "here 7", NULL, "failed");
    expect_told((asking){"{\"door\": \"1.0.0\"}", NULL, NULL, 1, NULL, NULL, NULL}, "", NULL, "none that provides it");
    expect_told((asking){"{\"door\": \"1.0.0\"}", own, NULL, 1, NULL, NULL, NULL}, "here 9", NULL, "enabled since");
}

static void a_plugin_of_another_layer_stands_as_the_layer_does(void) {
    cJSON *wire = new_wire();
    start_place();
    expect_told((asking){BOTH, NULL, NULL, 1, NULL, NULL, NULL}, NULL, "has no record", "no session record");
    write_text("state/wire/loader.json", "{\"broken");
    expect_told((asking){BOTH, NULL, NULL, 1, NULL, NULL, NULL}, NULL, "has no record", "a record that cannot be read");
    write_wire(wire);
    expect_there(RUNTIME_SESSION_GIVEN_UP, "no process and no word of it");
    write_layer(NULL);
    expect_there(RUNTIME_SESSION_STARTING, "a process without a record");
    write_layer("\"planned\": true");
    expect_there(RUNTIME_SESSION_STARTING, "planned and not ready");
    write_layer("\"session\": {\"listens\": \"" LISTENS "\"}");
    expect_there(RUNTIME_SESSION_SERVES, "ready and connected");
    expect_told((asking){BOTH, NULL, "{\"imports\": []}", 1, NULL, NULL, NULL}, "here 1, there 5", NULL, "ready before this run could connect");
    expect_told((asking){BOTH, NULL, "{\"imports\": [\"" LISTENS "\"], \"without\": {\"far\": 1}}", 1, NULL, NULL, NULL}, "here 1, there 5",
                NULL, "ready but not reached");
    write_layer("\"refused\": \"no\"");
    expect_there(RUNTIME_SESSION_PAUSED, "ended a moment ago");
    cJSON_Delete(wire);
}

#define HOUR_MILLISECONDS 3600000.0
/** Above every id a system gives a process, so nothing runs under it. */
#define NO_PROCESS 999999999

/** The layer of `far` ready for an hour, its process gone since it last said `silent` milliseconds ago that it runs. */
static void write_ended_layer(double silent) {
    char text[512];
    double now = runtime_now_milliseconds();
    snprintf(text, sizeof text,
             "{\"pid\": %d, \"aliveAt\": %.0f, \"checkMilliseconds\": 5000, \"holders\": [%d], \"holderStarts\": [0]}", NO_PROCESS,
             now - silent, (int)current_process_id());
    write_text("state/processes/loader.far.json", text);
    snprintf(text, sizeof text, "{\"pid\": %d, \"publishedAt\": %.0f, \"session\": {\"listens\": \"" LISTENS "\"}}", NO_PROCESS,
             now - HOUR_MILLISECONDS);
    write_text("state/processes/loader.far.ready.json", text);
}

static void a_layer_that_ran_long_and_just_ended_is_not_given_up_yet(void) {
    cJSON *wire = new_wire();
    start_place();
    write_wire(wire);
    write_ended_layer(1000);
    expect_there(RUNTIME_SESSION_PAUSED, "ready for an hour, ended a second ago");
    write_ended_layer(HOUR_MILLISECONDS);
    expect_there(RUNTIME_SESSION_GIVEN_UP, "ended an hour ago");
    cJSON_Delete(wire);
}

static void a_layer_away_or_started_again_stands_as_the_record_says(void) {
    cJSON *wire = new_wire();
    double now = runtime_clock_milliseconds();
    start_place();
    CHECK(runtime_set_layer_again(wire, "far", LISTENS, "it is late", now) && runtime_set_layer_why(wire, "far", "is late"));
    CHECK(runtime_set_repair_time(wire, "far", "started", now));
    write_wire(wire);
    expect_there(RUNTIME_SESSION_LATE, "late, before a window watches");
    CHECK(runtime_set_repair_time(wire, "far", "until", now + 60000));
    write_wire(wire);
    expect_there(RUNTIME_SESSION_LATE, "late");
    CHECK(runtime_note_layer_end(wire, "far", runtime_now_milliseconds()) == 1);
    write_wire(wire);
    expect_there(RUNTIME_SESSION_PAUSED, "ended and started again");
    CHECK(runtime_set_repair_time(wire, "far", "until", now - 1));
    write_wire(wire);
    expect_there(RUNTIME_SESSION_GIVEN_UP, "a repair nobody renews");
    CHECK(runtime_set_layer_away(wire, "far", RUNTIME_ABSENT_GIVEN_UP, "it ended 4 times"));
    write_wire(wire);
    expect_there(RUNTIME_SESSION_GIVEN_UP, "given up");
    CHECK(runtime_set_layer_away(wire, "far", RUNTIME_ABSENT_COULD_NOT_START, "no program"));
    write_wire(wire);
    expect_there(RUNTIME_SESSION_COULD_NOT_START, "could not start");
    CHECK(runtime_set_layer_away(wire, "far", RUNTIME_ABSENT_LEFT_OUT, "it is not needed"));
    write_wire(wire);
    expect_there(RUNTIME_SESSION_LEFT_OUT, "left out");
    cJSON_Delete(wire);
}

/** Disabling one beside an open window opens no way past it: it stays named, and is no more waited for. */
static void a_plugin_disabled_since_stays_in_the_list(void) {
    const char *without = "{\"door\": true}";
    cJSON *wire = new_wire();
    double now = runtime_clock_milliseconds();
    start_place();
    expect_told((asking){BOTH, NULL, NULL, 1, NULL, "{\"door\": true}", without}, "here 8, there 8", NULL,
                "a front door started since, without a record");
    write_wire(wire);
    write_layer("\"session\": {\"listens\": \"" LISTENS "\"}");
    expect_told((asking){BOTH, NULL, CONNECTED, 1, NULL, NULL, without}, "here 10, there 10", NULL, "both still run");
    write_layer("\"session\": {\"listens\": \"" LISTENS "\", \"run\": {\"plugins\": {\"door\": \"1.0.0\"}}}");
    expect_told((asking){BOTH, NULL, CONNECTED, 1, NULL, NULL, NULL}, "here 1, there 8", NULL, "a layer that runs without it");
    CHECK(runtime_set_layer_again(wire, "far", LISTENS, "it is late", now) && runtime_set_layer_why(wire, "far", "is late"));
    write_wire(wire);
    expect_told((asking){BOTH, NULL, CONNECTED, 1, NULL, NULL, without}, "here 10, there 8", NULL, "disabled while it starts");
    cJSON_Delete(wire);
}

static void a_plugin_whose_bundle_cannot_be_read_is_refused(void) {
    start_place();
    write_text("cache/bundles/there/1.0.0/plugin.json", "{\"id\": \"there\", \"vers");
    expect_told((asking){BOTH, NULL, NULL, 1, NULL, NULL, NULL}, NULL, "there: it cannot be told", "a damaged bundle");
    expect_told((asking){"{\"door\": \"1.0.0\", \"gone\": \"1.0.0\"}", NULL, NULL, 1, NULL, NULL, NULL}, NULL, "it is not installed",
                "a bundle that is gone");
    expect_told((asking){"{\"door\": \"1.0.0\"}", BOTH, NULL, 1, NULL, NULL, NULL}, "here 9", NULL, "one enabled since cannot be read");
}

int main(void) {
    a_plugin_of_the_runs_own_layer_stands_as_its_activation_went();
    a_plugin_of_another_layer_stands_as_the_layer_does();
    a_layer_that_ran_long_and_just_ended_is_not_given_up_yet();
    a_layer_away_or_started_again_stands_as_the_record_says();
    a_plugin_disabled_since_stays_in_the_list();
    a_plugin_whose_bundle_cannot_be_read_is_refused();
    return check_summary("session_standing_test");
}
