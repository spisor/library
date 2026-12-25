#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "catalog_call.h"
#include "check.h"
#include "directory_tree.h"
#include "cache_call.h"
#include "file_times.h"
#include "processes_call.h"
#include "processes_ready.h"
#include "scratch_directory.h"
#include "spisor/file.h"

#define HOST "session-fixture"

static char state[1024];

static void fresh_state(const char *name) {
    snprintf(state, sizeof state, "%s/processes-ready-%s", RUNTIME_SCRATCH_PATH, name);
    start_empty_directory(state);
}

static cJSON *call_with(const char *tail) {
    char text[2400];
    snprintf(text, sizeof text, "{\"state\":\"%s\",\"hostId\":\"" HOST "\",%s}", state, tail);
    for (char *at = text; *at != 0; at++) {
        *at = *at == '\\' ? '/' : *at;
    }
    return parsed(text);
}

static catalog_answer publish_call(cJSON *call) {
    return processes_call(PROCESSES_READY, call);
}

static catalog_answer publish(const char *tail) {
    return publish_call(call_with(tail));
}

static catalog_answer await_ready(const char *tail) {
    return processes_call(PROCESSES_AWAIT_READY, call_with(tail));
}

static void it_writes_the_record_with_the_environment_it_publishes(void) {
    fresh_state("write");
    catalog_answer answer = publish("\"pid\":7,\"environment\":{\"SPISOR_TEST\":\"1\"}");
    CHECK(answer.status == SPISOR_OK);
    cJSON_Delete(answer.tree);
    char path[1100];
    snprintf(path, sizeof path, "%s/processes/" HOST ".ready.json", state);
    cJSON *record = read_json_file(path);
    CHECK(value_at(record, "pid")->valuedouble == 7);
    check_text(text_at(value_at(record, "environment"), "SPISOR_TEST"), "1", "published variable");
    cJSON_Delete(record);
    runtime_remove_tree(state);
}

static void it_answers_the_environment_published_for_the_pid_awaited(void) {
    fresh_state("answer");
    cJSON_Delete(publish("\"pid\":7,\"environment\":{\"A\":\"b\"}").tree);
    catalog_answer answer = await_ready("\"pid\":7,\"timeoutMilliseconds\":2000");
    CHECK(answer.status == SPISOR_OK);
    check_text(text_at(value_at(answer.tree, "environment"), "A"), "b", "environment answered");
    cJSON_Delete(answer.tree);
    runtime_remove_tree(state);
}

static void it_answers_an_empty_environment_for_a_host_with_nothing_to_publish(void) {
    fresh_state("empty");
    cJSON_Delete(publish("\"pid\":7").tree);
    catalog_answer answer = await_ready("\"pid\":7,\"timeoutMilliseconds\":2000");
    CHECK(answer.status == SPISOR_OK);
    CHECK(cJSON_IsObject(value_at(answer.tree, "environment")) && value_at(answer.tree, "environment")->child == NULL);
    cJSON_Delete(answer.tree);
    runtime_remove_tree(state);
}

static void it_ignores_a_record_of_another_pid_and_times_out_naming_the_host(void) {
    fresh_state("stale");
    cJSON_Delete(publish("\"pid\":7,\"environment\":{\"A\":\"b\"}").tree);
    catalog_answer answer = await_ready("\"pid\":8,\"timeoutMilliseconds\":300");
    expect_cache_refusal(answer, SPISOR_REFUSED, "the session host of " HOST " did not become ready within 0.3 seconds",
                         "stale record");
    cJSON_Delete(answer.tree);
    runtime_remove_tree(state);
}

static void it_times_out_when_nothing_was_published(void) {
    fresh_state("nothing");
    catalog_answer answer = await_ready("\"pid\":8,\"timeoutMilliseconds\":1000");
    expect_cache_refusal(answer, SPISOR_REFUSED, "did not become ready within 1 seconds", "no record");
    cJSON_Delete(answer.tree);
    runtime_remove_tree(state);
}

static void it_answers_a_published_refusal_as_it_is(void) {
    fresh_state("refused");
    cJSON_Delete(publish("\"pid\":7,\"refused\":\"the proxy could not bind\",\"fix\":\"free the port\"").tree);
    catalog_answer answer = await_ready("\"pid\":7,\"timeoutMilliseconds\":2000");
    expect_cache_refusal(answer, SPISOR_REFUSED, "the proxy could not bind", "refusal message");
    check_text(text_at(answer.tree, "fix"), "free the port", "refusal fix");
    cJSON_Delete(answer.tree);
    runtime_remove_tree(state);
}

static void it_refuses_a_record_that_is_no_usable_publication(void) {
    fresh_state("invalid");
    catalog_answer numeric = publish("\"pid\":7,\"environment\":{\"A\":1}");
    expect_cache_refusal(numeric, SPISOR_MALFORMED, "environment", "non-string value");
    cJSON_Delete(numeric.tree);
    catalog_answer unfixed = publish("\"pid\":7,\"refused\":\"no\"");
    expect_cache_refusal(unfixed, SPISOR_MALFORMED, "fix", "refusal without a fix");
    cJSON_Delete(unfixed.tree);
    catalog_answer both = publish("\"pid\":7,\"environment\":{},\"refused\":\"no\",\"fix\":\"yes\"");
    expect_cache_refusal(both, SPISOR_MALFORMED, "environment", "environment and refusal together");
    cJSON_Delete(both.tree);
    runtime_remove_tree(state);
}

#if defined(_WIN32)
#include <process.h>
#define fixture_process_id() _getpid()
#else
#include <unistd.h>
#define fixture_process_id() getpid()
#endif

/** The definition's answer to an unusable environment: a refusal naming it, never memory running out. */
static void expect_environment_refused(const char *label, cJSON *environment) {
    cJSON *argument = call_with("\"pid\":7");
    cJSON_AddItemToObject(argument, "environment", environment);
    catalog_answer answer = publish_call(argument);
    const char *message = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(answer.tree, "message"));
    if (answer.status != SPISOR_MALFORMED || message == NULL || strstr(message, "environment") == NULL) {
        fprintf(stderr, "ready with %s did not refuse its environment\n", label);
        check_failures++;
    }
    cJSON_Delete(answer.tree);
}

static void it_refuses_an_unusable_environment_writing_nothing(void) {
    fresh_state("environment");
    cJSON *holding_equals = cJSON_CreateObject();
    cJSON *empty_name = cJSON_CreateObject();
    cJSON *named_twice = cJSON_CreateObject();
    cJSON_AddStringToObject(holding_equals, "A=B", "1");
    cJSON_AddStringToObject(empty_name, "", "1");
    cJSON_AddStringToObject(named_twice, "A", "1");
    cJSON_AddStringToObject(named_twice, "A", "2");
    expect_environment_refused("a name holding =", holding_equals);
    expect_environment_refused("an empty name", empty_name);
    expect_environment_refused("a name given twice", named_twice);
    char record[1200];
    snprintf(record, sizeof record, "%s/processes/" HOST ".ready.json", state);
    CHECK(spisor_probe_file(record) != SPISOR_FILE_PRESENT);
    runtime_remove_tree(state);
}

static void it_replaces_the_record_of_an_earlier_pid(void) {
    fresh_state("replace");
    cJSON_Delete(publish("\"pid\":7,\"environment\":{\"A\":\"old\"}").tree);
    cJSON_Delete(publish("\"pid\":9,\"environment\":{\"A\":\"new\"}").tree);
    catalog_answer old = await_ready("\"pid\":7,\"timeoutMilliseconds\":300");
    expect_cache_refusal(old, SPISOR_REFUSED, "did not become ready", "earlier pid");
    cJSON_Delete(old.tree);
    catalog_answer current = await_ready("\"pid\":9,\"timeoutMilliseconds\":2000");
    check_text(text_at(value_at(current.tree, "environment"), "A"), "new", "later pid");
    cJSON_Delete(current.tree);
    runtime_remove_tree(state);
}

static void publish_planned_as(double pid) {
    runtime_processes_publication publication = {state, HOST, pid, NULL, NULL, NULL, 1, NULL, NULL, 0, 0};
    cJSON *refusal = NULL;
    CHECK(runtime_processes_ready(&publication, &refusal));
    cJSON_Delete(refusal);
}

/** A planned run is recorded, not serving, so whoever waits for it to be ready has no application to start yet. */
static void it_waits_past_a_planned_record(void) {
    fresh_state("planned");
    publish_planned_as(7);
    catalog_answer waited = await_ready("\"pid\":7,\"timeoutMilliseconds\":300");
    CHECK(waited.status == SPISOR_REFUSED);
    cJSON_Delete(publish("\"pid\":7,\"environment\":{\"A\":\"b\"}").tree);
    catalog_answer ready = await_ready("\"pid\":7,\"timeoutMilliseconds\":2000");
    CHECK(ready.status == SPISOR_OK);
    check_text(text_at(value_at(ready.tree, "environment"), "A"), "b", "a ready record settles the wait");
    cJSON_Delete(ready.tree);
    cJSON_Delete(waited.tree);
    runtime_remove_tree(state);
}

static cJSON *ready_record(void) {
    char path[1100];
    snprintf(path, sizeof path, "%s/processes/" HOST ".ready.json", state);
    return read_json_file(path);
}

/** Whoever reads the record next finds no layer, but why one could not serve stays for the launch that waits on it. */
static void a_run_that_ends_takes_its_own_record_away_but_no_refusal_and_no_other_s(void) {
    fresh_state("withdraw");
    publish_planned_as(7);
    runtime_withdraw_ready(state, HOST, 8);
    cJSON *kept = ready_record();
    CHECK(kept != NULL);
    cJSON_Delete(kept);
    runtime_withdraw_ready(state, HOST, 7);
    char path[1100];
    snprintf(path, sizeof path, "%s/processes/" HOST ".ready.json", state);
    CHECK(spisor_probe_file(path) == SPISOR_FILE_MISSING);
    cJSON_Delete(publish("\"pid\":7,\"refused\":\"it broke\",\"fix\":\"mend it\"").tree);
    runtime_withdraw_ready(state, HOST, 7);
    kept = ready_record();
    check_text(text_at(kept, "refused"), "it broke", "the refusal kept");
    cJSON_Delete(kept);
    runtime_remove_tree(state);
}

static void a_record_of_a_newer_version_is_told_as_such_and_never_written_over(void) {
    char newer[128];
    char wait[64];
    int own = (int)fixture_process_id();
    snprintf(newer, sizeof newer, "{\"format\": 2, \"pid\": %d, \"serves\": []}", own);
    snprintf(wait, sizeof wait, "\"pid\":%d,\"timeoutMilliseconds\":50", own);
    char path[1100];
    fresh_state("newer");
    snprintf(path, sizeof path, "%s/processes", state);
    CHECK(spisor_make_directories(path) == SPISOR_OK);
    snprintf(path, sizeof path, "%s/processes/" HOST ".ready.json", state);
    CHECK(spisor_replace_file(path, (const uint8_t *)newer, strlen(newer)) == SPISOR_OK);
    catalog_answer answers[] = {await_ready(wait), publish("\"pid\":9,\"environment\":{}")};
    for (size_t index = 0; index < sizeof answers / sizeof answers[0]; index++) {
        const char *message = text_at(answers[index].tree, "message");
        CHECK(answers[index].status == SPISOR_REFUSED && message != NULL && strstr(message, "written by a newer version") != NULL);
        cJSON_Delete(answers[index].tree);
    }
    runtime_withdraw_ready(state, HOST, own);
    cJSON *kept = read_json_file(path);
    CHECK(value_at(kept, "format") != NULL && value_at(kept, "serves") != NULL);
    cJSON_Delete(kept);
    runtime_remove_tree(state);
}

int main(void) {
    a_record_of_a_newer_version_is_told_as_such_and_never_written_over();
    it_waits_past_a_planned_record();
    a_run_that_ends_takes_its_own_record_away_but_no_refusal_and_no_other_s();
    it_writes_the_record_with_the_environment_it_publishes();
    it_answers_the_environment_published_for_the_pid_awaited();
    it_answers_an_empty_environment_for_a_host_with_nothing_to_publish();
    it_ignores_a_record_of_another_pid_and_times_out_naming_the_host();
    it_times_out_when_nothing_was_published();
    it_answers_a_published_refusal_as_it_is();
    it_refuses_a_record_that_is_no_usable_publication();
    it_refuses_an_unusable_environment_writing_nothing();
    it_replaces_the_record_of_an_earlier_pid();
    return check_summary("processes_ready_test");
}
