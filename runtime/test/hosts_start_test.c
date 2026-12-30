#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "host_facts.h"
#include "hosts_call.h"
#include "spisor/allocation.h"
#include "updates_fixture.h"
#include "recorded_hints.h"
#include "required_plugins.h"

#include "host_references.h"
#include "held_file.h"
#include "hosts_start.h"
#include "install_run.h"
#include "pause.h"
#include "platform_key.h"
#include "run_records.h"

#include "file_times.h"
#include "holders.h"
#include "hosts_crossings.h"
#include "processes_ready.h"
#include "session_endpoint.h"
#include "session_list.h"
#include "session_repairs.h"
#include "session_wire.h"
#include "text_copy.h"
#include "thread.h"

#include <math.h>
#if defined(_WIN32)
#include <windows.h>

#include <aclapi.h>
#else
#include <sys/stat.h>
#endif

#define TEST_HOST "test-host"
#define LAYER "typescript-host"
#define TYPESCRIPT "typescript"
#define FIXTURE "fixture-one"
/** So many starts of both outcomes, or as many as there is time for. */
#define STARTS 200
#define STARTING_MILLISECONDS 20000
#define RECORDED_RUN                                                                                                \
    "{\"test-host\":\"1.0.0\",\"typescript-host\":\"2.0.0\",\"runtime\":\"0.1.0\",\"a\":\"0.9.0\"}"

static int record_out_of_memory;

static char *written_run_record(const char *at, const char *host, const cJSON *run, double check_milliseconds) {
    spisor_prepared_path removal;
    char *record = runtime_record_run(at, host, run, check_milliseconds, &removal, &record_out_of_memory);
    if (record != NULL) {
        spisor_release_prepared_path(&removal);
    }
    return record;
}

static char user_home[1400];
static char application_home[1400];
static char portable[1400];

/** Lists `<language>-host` as a language-host item started under `runtime`, at 2.0.0. */
static void list_language_host(const char *language, const char *runtime) {
    char id[128];
    snprintf(id, sizeof id, "%s-host", language);
    cJSON *item = cJSON_AddObjectToObject(catalog_items, id);
    cJSON_AddStringToObject(item, "kind", "language-host");
    cJSON_AddStringToObject(item, "language", language);
    cJSON_AddStringToObject(item, "runtime", runtime);
    cJSON_AddStringToObject(item, "latest", "2.0.0");
    cJSON_AddObjectToObject(cJSON_AddObjectToObject(cJSON_AddObjectToObject(item, "versions"), "2.0.0"), "files");
}

/** A world whose catalog hosts TypeScript on javascript and the fixture language on native, and lists plugin a. */
static void start_world(const char *label) {
    start_base(label);
    snprintf(user_home, sizeof user_home, "%s/user", scratch);
    snprintf(application_home, sizeof application_home, "%s/application", scratch);
    snprintf(portable, sizeof portable, "%s/portable", scratch);
    list_language_host("typescript", "javascript");
    list_language_host("fixture-one", "native");
    list_plugin("a", "1.0.0", "1.0.0");
    write_catalog();
    use("a", "1.0.0");
}

static void write_tree(const char *base, const char *rest, cJSON *tree) {
    char *text = cJSON_PrintUnformatted(tree);
    write_in(base, rest, text);
    cJSON_free(text);
    cJSON_Delete(tree);
}

static void register_test_host(const char *version) {
    cJSON *registration = cJSON_CreateObject();
    cJSON_AddStringToObject(registration, "id", TEST_HOST);
    cJSON_AddStringToObject(registration, "kind", "host");
    if (version != NULL) {
        cJSON_AddStringToObject(registration, "version", version);
    }
    cJSON_AddStringToObject(registration, "home", application_home);
    write_tree(state, "hosts/" TEST_HOST ".json", registration);
}

static void register_facts(const char *facts) {
    register_facts_in(state, TEST_HOST, facts);
}

/** The registered loader's front door is `plugin`. */
static void require_front_door(const char *plugin) {
    char facts[256];
    snprintf(facts, sizeof facts, "{\"frontDoor\":\"%s\"}", plugin);
    register_facts(facts);
}

static void write_settings(const char *home, const char *extra_json) {
    write_tree(home, "config/settings.json", settings_with(extra_json));
}

static void enable_plugin_a(void) {
    write_settings(application_home, "{\"plugins\":{\"a\":{\"enabled\":true}}}");
}

static cJSON *environment_json(void) {
    cJSON *environment = cJSON_CreateObject();
    cJSON_AddStringToObject(environment, "HOME", user_home);
    cJSON_AddStringToObject(environment, "USERPROFILE", user_home);
    cJSON_AddStringToObject(environment, "SPISOR_HOME", portable);
    cJSON_AddStringToObject(environment, "SPISOR_STATE", state);
    cJSON_AddStringToObject(environment, "SPISOR_CACHE", cache);
    return environment;
}

/** A start of TEST_HOST's `layer_language` layer, and of an action of `action_plugin` when it is not NULL. */
static catalog_answer start_layer_in(cJSON *environment, int session, const char *layer_language,
                                     const char *action_plugin) {
    cJSON *argument = cJSON_CreateObject();
    cJSON_AddItemToObject(argument, "environment", environment);
    cJSON_AddStringToObject(argument, "hostId", TEST_HOST);
    cJSON_AddItemToObject(argument, "layer", parsed("{\"id\":\"" LAYER "\",\"version\":\"2.0.0\"}"));
    cJSON_AddItemToObject(argument, "libraries", parsed("{\"runtime\":\"0.1.0\"}"));
    cJSON_AddBoolToObject(argument, "session", session);
    cJSON_AddStringToObject(argument, "layerLanguage", layer_language);
    if (action_plugin != NULL) {
        cJSON_AddStringToObject(argument, "actionPlugin", action_plugin);
    }
    return hosts_call(HOSTS_START, argument);
}

static catalog_answer start_host_in(cJSON *environment, int session) {
    return start_layer_in(environment, session, TYPESCRIPT, NULL);
}

static catalog_answer start_host(int session) {
    return start_host_in(environment_json(), session);
}

static int is_true_at(const cJSON *tree, const char *slashed) {
    return cJSON_IsTrue(value_at(tree, slashed));
}

static int is_false_at(const cJSON *tree, const char *slashed) {
    return cJSON_IsFalse(value_at(tree, slashed));
}

static void record_a_previous_start(void) {
    record_references(TEST_HOST, "{\"run\":" RECORDED_RUN ",\"next\":{}}");
}

static char *record_a_live_run(void) {
    cJSON *run = parsed(RECORDED_RUN);
    char *record = written_run_record(state, TEST_HOST, run, RUNTIME_DEFAULT_CHECK_MILLISECONDS);
    cJSON_Delete(run);
    CHECK(record != NULL);
    return record;
}

static void record_a_dead_run(void) {
    char content[512];
    snprintf(content, sizeof content, "{\"pid\":%d,\"aliveAt\":1,\"checkMilliseconds\":5000,\"run\":" RECORDED_RUN "}\n",
             (int)current_process_id());
    write_in(state, "bundles/runs/" TEST_HOST "/stopped.json", content);
}

static void a_session_start_applies_updates(void) {
    start_world("start-session");
    register_test_host("1.0.0");
    enable_plugin_a();
    record_a_previous_start();
    spisor_memory_release(record_a_live_run());
    catalog_answer started = start_host(1);
    expect_success(started, "session start");
    CHECK(is_false_at(started.tree, "reusedRecordedRun"));
    expect_member_json(started.tree, "plan/plugins", "{\"a\":\"1.0.0\"}", "session plugins");
    CHECK(cJSON_IsObject(value_at(started.tree, "plan/next")));
    CHECK(cJSON_IsArray(value_at(started.tree, "plan/unrecorded")));
    CHECK(text_at(value_at(started.tree, "plan"), "runRecord") != NULL);
    expect_member_json(started.tree, "plan/run",
                       "{\"test-host\":\"1.0.0\",\"typescript-host\":\"2.0.0\",\"runtime\":\"0.1.0\",\"a\":\"1.0.0\"}",
                       "session run");
    char *identity = NULL;
    cJSON *expected_identity = cJSON_CreateObject();
    cJSON_AddStringToObject(expected_identity, "version", "1.0.0");
    cJSON_AddStringToObject(expected_identity, "home", application_home);
    cJSON_AddBoolToObject(expected_identity, "requiresCommand", 0);
    identity = cJSON_PrintUnformatted(expected_identity);
    expect_member_json(started.tree, "identity", identity, "identity");
    cJSON_free(identity);
    cJSON_Delete(expected_identity);
    check_text(text_at(value_at(started.tree, "places"), "home"), user_home, "user home");
    check_text(text_at(value_at(started.tree, "places"), "state"), state, "places state");
    check_text(text_at(value_at(started.tree, "places"), "cache"), cache, "places cache");
    check_text(text_at(value_at(started.tree, "places"), "portable"), portable, "places portable");
    cJSON_Delete(started.tree);
    finish_base();
}

static void a_start_answers_the_path_entries_place_its_environment_names(void) {
    start_world("start-path-entries");
    register_test_host("1.0.0");
    enable_plugin_a();
    char entries[1500];
    snprintf(entries, sizeof entries, "%s/path-entries", user_home);
    cJSON *environment = environment_json();
    cJSON_AddStringToObject(environment, "SPISOR_PATH_ENTRIES", entries);
    catalog_answer placed = start_host_in(environment, 0);
    expect_success(placed, "placed start");
    check_text(text_at(value_at(placed.tree, "places"), "pathEntries"), entries, "places pathEntries");
    cJSON_Delete(placed.tree);
    catalog_answer unplaced = start_host(0);
    expect_success(unplaced, "unplaced start");
    CHECK(value_at(unplaced.tree, "places/pathEntries") == NULL);
    cJSON_Delete(unplaced.tree);
    finish_base();
}

static void a_non_session_start_reuses_a_live_recorded_run(void) {
    start_world("start-reuse");
    register_test_host("1.0.0");
    enable_plugin_a();
    record_a_previous_start();
    char *live = record_a_live_run();
    catalog_answer started = start_host(0);
    expect_success(started, "reuse");
    CHECK(is_true_at(started.tree, "reusedRecordedRun"));
    expect_member_json(started.tree, "plan/plugins", "{\"a\":\"0.9.0\"}", "reused plugins");
    expect_member_json(started.tree, "plan/run", RECORDED_RUN, "reused run");
    expect_member_json(started.tree, "plan/unrecorded", "[]", "reused unrecorded");
    const char *record = text_at(value_at(started.tree, "plan"), "runRecord");
    CHECK(record != NULL && spisor_probe_file(record) == SPISOR_FILE_PRESENT);
    CHECK(record != NULL && live != NULL && strcmp(record, live) != 0);
    cJSON *stamped = record == NULL ? NULL : read_json_file(record);
    expect_member_json(stamped, "run", RECORDED_RUN, "stamped run");
    CHECK(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(stamped, "pid")) == (double)current_process_id());
    cJSON_Delete(stamped);
    expect_references(TEST_HOST, "{\"run\":" RECORDED_RUN ",\"next\":{}}", "references untouched");
    spisor_memory_release(live);
    cJSON_Delete(started.tree);
    finish_base();
}

static void a_non_session_start_plans_afresh_when_the_recorded_run_is_dead(void) {
    start_world("start-dead");
    register_test_host("1.0.0");
    enable_plugin_a();
    record_a_previous_start();
    record_a_dead_run();
    catalog_answer started = start_host(0);
    expect_success(started, "dead run");
    CHECK(is_false_at(started.tree, "reusedRecordedRun"));
    expect_member_json(started.tree, "plan/plugins", "{\"a\":\"1.0.0\"}", "planned afresh");
    cJSON_Delete(started.tree);
    finish_base();
}

/** The host's own program runs, with the libraries the set has it load, as while it shows its pages. */
static void record_the_host_s_program(void) {
    cJSON *run = parsed("{\"test-host\":\"1.0.0\",\"runtime\":\"0.1.0\"}");
    write_hint(TEST_HOST, "{\"libraries\":{\"runtime\":{\"version\":\"0.1.0\",\"directory\":\"/libraries/runtime\"}},"
                          "\"host\":\"1.0.0\"}");
    spisor_memory_release(written_run_record(state, TEST_HOST, run, RUNTIME_DEFAULT_CHECK_MILLISECONDS));
    cJSON_Delete(run);
}

/** Its program is no session, so what the last session ran, which an update replaced since, holds for nobody. */
static void a_start_beside_the_host_s_own_program_alone_runs_what_is_in_use(void) {
    start_world("start-beside-program");
    register_test_host("1.0.0");
    enable_plugin_a();
    record_a_previous_start();
    record_the_host_s_program();
    catalog_answer started = start_host(0);
    expect_success(started, "beside the program");
    CHECK(is_false_at(started.tree, "reusedRecordedRun"));
    expect_member_json(started.tree, "plan/plugins", "{\"a\":\"1.0.0\"}", "the plugins in use");
    cJSON_Delete(started.tree);
    finish_base();
}

static void a_start_beside_the_host_s_program_and_a_session_keeps_to_the_session(void) {
    start_world("start-beside-both");
    register_test_host("1.0.0");
    enable_plugin_a();
    record_a_previous_start();
    record_the_host_s_program();
    spisor_memory_release(record_a_live_run());
    catalog_answer started = start_host(0);
    expect_success(started, "beside a session");
    CHECK(is_true_at(started.tree, "reusedRecordedRun"));
    expect_member_json(started.tree, "plan/plugins", "{\"a\":\"0.9.0\"}", "the session's plugins");
    cJSON_Delete(started.tree);
    finish_base();
}

static cJSON *start_in_process(void) {
    cJSON *environment = environment_json();
    cJSON *libraries = parsed("{\"runtime\":\"0.1.0\"}");
    runtime_hosts_start_request request = {environment, TEST_HOST, LAYER, "2.0.0", libraries, 1, 1,
                                           TYPESCRIPT, NULL, 0};
    cJSON *refusal = NULL;
    cJSON *answer = runtime_hosts_start(&request, &refusal);
    CHECK(answer != NULL && refusal == NULL);
    cJSON_Delete(refusal);
    cJSON_Delete(libraries);
    cJSON_Delete(environment);
    return answer;
}

/** The last session ran a at 0.9.0, 1.0.0 was installed since, and the host's own program is open. */
static void start_updated_world(const char *label) {
    start_world(label);
    register_test_host("1.0.0");
    enable_plugin_a();
    list_plugin("a", "0.9.0", "1.0.0");
    write_catalog();
    install_listed("a", "0.9.0");
    record_a_previous_start();
    record_the_host_s_program();
}

/** Starts an action of a, and expects it at version, in the run of the host's last session when reused is not 0. */
static catalog_answer start_action_at(const char *version, int reused, const char *label) {
    catalog_answer started = start_layer_in(environment_json(), 0, TYPESCRIPT, "a");
    expect_success(started, label);
    check_text(text_at(value_at(started.tree, "plan/plugins"), "a"), version, label);
    CHECK(reused ? is_true_at(started.tree, "reusedRecordedRun") : is_false_at(started.tree, "reusedRecordedRun"));
    return started;
}

static void end_start(catalog_answer started) {
    const cJSON *plan = value_at(started.tree, "plan");
    if (plan != NULL) {
        runtime_hosts_start_undo(plan);
    }
    cJSON_Delete(started.tree);
}

/** The record of a live start of this process, which members, each ending in a comma, begin. */
static void write_live_record(const char *name, const char *members, const char *run) {
    char rest[128];
    char content[512];
    snprintf(rest, sizeof rest, "bundles/runs/" TEST_HOST "/%s", name);
    snprintf(content, sizeof content,
             "{%s\"pid\":%d,\"aliveAt\":%.0f,\"checkMilliseconds\":600000,\"run\":%s}\n", members,
             (int)current_process_id(), runtime_now_milliseconds(), run);
    write_in(state, rest, content);
}

#define REFERENCES "bundles/" TEST_HOST ".json"

/** An action says nothing of what the host runs next, so what the last session ran before stays there to go back to. */
static void actions_record_nothing_for_the_next_session(int actions) {
    start_updated_world("start-actions-then-session");
    char *references = text_in(state, REFERENCES);
    char *set = text_in(cache, "hosts/spisor-host.json");
    for (int action = 0; action < actions; action++) {
        end_start(start_action_at("1.0.0", 0, "an action after an update"));
        expect_text_in(state, REFERENCES, references, "the references after an action");
        expect_text_in(cache, "hosts/spisor-host.json", set, "the set in use after an action");
    }
    end_start(start_host(1));
    char *recorded = text_in(state, REFERENCES);
    cJSON *kept = parsed(recorded);
    const cJSON *rollback = cJSON_GetObjectItemCaseSensitive(kept, "rollback");
    check_text(text_at(rollback, "a"), "0.9.0", "what the session can go back to");
    cJSON_Delete(kept);
    spisor_memory_release(recorded);
    spisor_memory_release(set);
    spisor_memory_release(references);
    finish_base();
}

/** A plugin installed at a newer version than the set holds moves with the next session, and the set with it. */
static void an_action_of_a_newer_plugin_leaves_the_set_in_use(void) {
    start_updated_world("start-action-moves");
    list_plugin("a", "2.0.0", "2.0.0");
    write_catalog();
    install_listed("a", "2.0.0");
    end_start(start_action_at("2.0.0", 0, "an action of the newest"));
    expect_active("a", "1.0.0", "the set after the action");
    end_start(start_host(1));
    expect_active("a", "2.0.0", "the set after the session");
    finish_base();
}

/** What the user went back from stays installed and is the newest, so only what the rollback recorded tells. */
static void an_action_after_a_rollback_runs_what_was_gone_back_to(void) {
    start_updated_world("start-action-rolled-back");
    end_start(start_host(1));
    catalog_answer rolled = rollback_of(TEST_HOST, "a");
    expect_success(rolled, "a rollback");
    cJSON_Delete(rolled.tree);
    end_start(start_action_at("0.9.0", 0, "an action after a rollback"));
    finish_base();
}

/** A login may wait for its user for minutes, while the pages start other actions. */
static void an_action_beside_a_running_one_runs_what_is_installed(void) {
    start_updated_world("start-actions-overlap");
    catalog_answer first = start_action_at("1.0.0", 0, "the first action");
    catalog_answer second = start_action_at("1.0.0", 0, "the second beside it");
    end_start(first);
    end_start(second);
    write_live_record("older.json", "\"action\":\"a\",", RECORDED_RUN);
    end_start(start_action_at("1.0.0", 0, "one beside an action that runs the version before"));
    finish_base();
}

static void an_action_beside_a_session_and_an_action_keeps_to_the_session(void) {
    start_updated_world("start-action-of-both");
    end_start(start_action_at("1.0.0", 0, "before the session"));
    spisor_memory_release(record_a_live_run());
    catalog_answer first = start_action_at("0.9.0", 1, "beside the session");
    end_start(start_action_at("0.9.0", 1, "beside the session and an action"));
    end_start(first);
    expect_references(TEST_HOST, "{\"run\":" RECORDED_RUN ",\"next\":{}}", "the session's references");
    finish_base();
}

/** The action of a session that ended meanwhile is no session either. */
static void an_action_started_beside_a_session_is_none_once_that_ended(void) {
    start_updated_world("start-action-outlives");
    char *session = record_a_live_run();
    catalog_answer first = start_action_at("0.9.0", 1, "beside the session");
    spisor_remove_file_in_place(session);
    end_start(start_action_at("1.0.0", 0, "after the session"));
    end_start(first);
    spisor_memory_release(session);
    finish_base();
}

static void an_action_starts_while_the_references_cannot_be_written(void) {
    held_file held;
    start_updated_world("start-action-unwritable");
    char *path = runtime_joined(state, REFERENCES);
    if (hold_file(&held, path)) {
        end_start(start_action_at("1.0.0", 0, "with references that cannot be written"));
        let_go(&held);
    }
    spisor_memory_release(path);
    finish_base();
}

/** What an action runs stays until it ends, though nothing else names it. */
static void a_sweep_keeps_what_an_action_runs(void) {
    start_updated_world("start-action-swept");
    char *session = record_a_live_run();
    catalog_answer action = start_action_at("0.9.0", 1, "an action of the version before");
    spisor_remove_file_in_place(session);
    spisor_memory_release(session);
    record_references(TEST_HOST, "{\"run\":{\"a\":\"1.0.0\"},\"next\":{}}");
    const char *record = text_at(value_at(action.tree, "plan"), "runRecord");
    cJSON *written = record == NULL ? NULL : read_json_file(record);
    check_text(text_at(written, "action"), "a", "the action its record names");
    cJSON_Delete(written);
    cJSON_Delete(sweep_cache().tree);
    CHECK(exists_in(cache, "bundles/a/0.9.0/.stored.json"));
    end_start(action);
    cJSON_Delete(sweep_cache().tree);
    CHECK(!exists_in(cache, "bundles/a/0.9.0/.stored.json"));
    finish_base();
}

static void expect_start_beside(const char *members, const char *run, int reused, const char *label) {
    start_updated_world("start-beside-record");
    write_live_record("beside.json", members, run);
    end_start(start_action_at(reused ? "0.9.0" : "1.0.0", reused, label));
    finish_base();
}

static void only_what_may_be_a_session_keeps_a_start_to_its_versions(void) {
    expect_start_beside("\"format\":2,", "{}", 1, "a record of a newer version, which says no more");
    expect_start_beside("", "{\"test-host\":\"1.0.0\",\"typescript-host\":\"2.0.0\"}", 1, "a layer without a plugin");
    expect_start_beside("", "{\"test-host\":\"1.0.0\",\"runtime\":\"0.0.9\"}", 0,
                        "the host's program with the library before");
}

/** A session formed inside its application asks for what is in use as an action does. */
static void a_session_start_beside_the_host_s_program_alone_applies(void) {
    start_updated_world("start-inside-beside-program");
    cJSON *started = start_in_process();
    CHECK(cJSON_IsFalse(value_at(started, "reusedRecordedRun")));
    check_text(text_at(value_at(started, "plan/plugins"), "a"), "1.0.0", "a session beside the program alone");
    char *recorded = text_in(state, REFERENCES);
    cJSON *kept = parsed(recorded);
    check_text(text_at(cJSON_GetObjectItemCaseSensitive(kept, "run"), "a"), "1.0.0", "what the session records");
    cJSON_Delete(kept);
    spisor_memory_release(recorded);
    cJSON_Delete(started);
    finish_base();
}

static void a_live_recorded_run_with_a_version_that_is_no_text_is_refused_as_unreadable(void) {
    start_world("start-run-number");
    register_test_host("1.0.0");
    enable_plugin_a();
    record_references(TEST_HOST, "{\"run\":{\"test-host\":\"1.0.0\",\"a\":1},\"next\":{}}");
    spisor_memory_release(record_a_live_run());
    catalog_answer started = start_host(0);
    CHECK(started.status == SPISOR_REFUSED);
    const char *message = text_at(started.tree, "message");
    CHECK(message != NULL && strstr(message, "could not be read, so what its last start ran is unknown") != NULL);
    cJSON_Delete(started.tree);
    finish_base();
}

static void the_running_map_names_the_host_the_layer_and_every_library(void) {
    start_world("start-running");
    register_test_host("1.0.0");
    enable_plugin_a();
    catalog_answer started = start_host(1);
    expect_success(started, "running");
    expect_member_json(started.tree, "plan/plugins", "{\"a\":\"1.0.0\"}", "running excluded from plugins");
    expect_references(TEST_HOST,
                      "{\"run\":{\"test-host\":\"1.0.0\",\"typescript-host\":\"2.0.0\",\"runtime\":\"0.1.0\","
                      "\"a\":\"1.0.0\"},\"next\":{}}",
                      "running recorded");
    cJSON_Delete(started.tree);
    finish_base();
}

static void expect_not_registered(catalog_answer answer, const char *label) {
    char message[2000];
    snprintf(message, sizeof message, "the host " TEST_HOST " is not registered in %s", state);
    CHECK(answer.status == SPISOR_REFUSED);
    check_text(text_at(answer.tree, "message"), message, label);
    expect_fix(answer, REINSTALL_FIX, label);
}

static void an_unregistered_host_is_refused_with_the_reinstall_fix(void) {
    start_world("start-unregistered");
    catalog_answer started = start_host(1);
    expect_not_registered(started, "unregistered");
    cJSON_Delete(started.tree);
    finish_base();
}

static void a_registration_without_a_version_is_refused(void) {
    start_world("start-versionless");
    register_test_host(NULL);
    catalog_answer started = start_host(1);
    expect_not_registered(started, "versionless");
    cJSON_Delete(started.tree);
    finish_base();
}

static void expect_refused_with(catalog_answer started, const char *message_part, const char *fix, const char *label) {
    const char *message = text_at(started.tree, "message");
    if (started.status != SPISOR_REFUSED || message == NULL || strstr(message, message_part) == NULL) {
        fprintf(stderr, "%s: expected a refusal naming \"%s\", got status %d and \"%s\"\n", label, message_part,
                (int)started.status, message == NULL ? "(none)" : message);
        check_failures++;
    }
    expect_fix(started, fix, label);
}

/** Has the set keep rows, the hosts an install stopped after its switch has still to register. */
static void leave_unregistered(const char *rows_json) {
    cJSON *set = recorded_set(cache);
    cJSON *unfinished = cJSON_AddObjectToObject(set, "unfinished");
    cJSON_AddItemToObject(unfinished, "nativeHosts", parsed(rows_json));
    write_recorded_set(cache, set);
    cJSON_Delete(set);
}

/** Only the version the host is registered at says whether its layers may start, whatever finishing answered. */
static void a_layer_of_a_native_host_starts_only_once_that_is_registered_at_the_version_in_use(void) {
    start_world("start-registered-before");
    register_test_host("1.0.0");
    use(TEST_HOST, "1.1.0");
    write_in(cache, "bundles/" TEST_HOST "/1.1.0/host.json", "{\"label\": \"Quill\"}");
    enable_plugin_a();
    catalog_answer refused = start_host(1);
    expect_refused_with(refused, "the last update of " TEST_HOST " is not finished",
                        "close every window, then run spisor-host update", "nothing left but registered before");
    cJSON_Delete(refused.tree);
    leave_unregistered("[{\"id\": \"" TEST_HOST "\"}]");
    refused = start_host(1);
    expect_refused_with(refused, "the last update of " TEST_HOST " is not finished",
                        "close every window, then run spisor-host update", "its row is left");
    cJSON_Delete(refused.tree);
    register_test_host("1.1.0");
    catalog_answer started = start_host(1);
    expect_success(started, "registered, its row still left");
    cJSON_Delete(started.tree);
    finish_base();
}

static void the_settings_come_from_the_registrations_home(void) {
    start_world("start-settings");
    register_test_host("1.0.0");
    write_settings(application_home, "{\"marker\":\"application\"}");
    write_settings(user_home, "{\"marker\":\"user\"}");
    catalog_answer started = start_host(1);
    expect_success(started, "settings");
    check_text(text_at(value_at(started.tree, "settings"), "marker"), "application", "settings home");
    cJSON_Delete(started.tree);
    finish_base();
}

/** no-color.org's rule: NO_COLOR counts only when it is set to a value that is not empty. */
static void no_color_counts_only_when_set_and_not_empty(void) {
    start_world("start-no-color");
    register_test_host("1.0.0");
    enable_plugin_a();
    cJSON *empty = environment_json();
    cJSON_AddStringToObject(empty, "NO_COLOR", "");
    catalog_answer emptied = start_host_in(empty, 1);
    expect_success(emptied, "an empty no color");
    CHECK(is_false_at(emptied.tree, "noColor"));
    cJSON *set = environment_json();
    cJSON_AddStringToObject(set, "NO_COLOR", "1");
    catalog_answer colorless = start_host_in(set, 1);
    expect_success(colorless, "no color");
    CHECK(is_true_at(colorless.tree, "noColor"));
    catalog_answer colored = start_host(1);
    CHECK(is_false_at(colored.tree, "noColor"));
    cJSON_Delete(colored.tree);
    cJSON_Delete(colorless.tree);
    cJSON_Delete(emptied.tree);
    finish_base();
}

/** An environment is the OS's, every value text, so a NO_COLOR that is no text is a malformed call, never colour. */
static void a_no_color_that_is_no_text_is_refused_as_no_usable_environment(void) {
    start_world("start-no-color-number");
    register_test_host("1.0.0");
    enable_plugin_a();
    cJSON *environment = environment_json();
    cJSON_AddNumberToObject(environment, "NO_COLOR", 1);
    cJSON *libraries = parsed("{\"runtime\":\"0.1.0\"}");
    runtime_hosts_start_request request = {environment, TEST_HOST, LAYER, "2.0.0", libraries, 1, 1,
                                           TYPESCRIPT, NULL, 0};
    cJSON *refusal = NULL;
    cJSON *answer = runtime_hosts_start(&request, &refusal);
    CHECK(answer == NULL);
    check_text(text_at(refusal, "message"), "the call carries no usable environment", "a number for NO_COLOR");
    cJSON_Delete(answer);
    cJSON_Delete(refusal);
    cJSON_Delete(libraries);
    cJSON_Delete(environment);
    finish_base();
}

static void no_color_ignores_case_on_windows(void) {
    start_world("start-no-color-case");
    register_test_host("1.0.0");
    enable_plugin_a();
    cJSON *environment = environment_json();
    cJSON_AddStringToObject(environment, "no_color", "1");
    catalog_answer started = start_host_in(environment, 1);
    expect_success(started, "lowercase no color");
    CHECK(cJSON_IsTrue(value_at(started.tree, "noColor")) == RUNTIME_HOST_IS_WINDOWS);
    cJSON_Delete(started.tree);
    finish_base();
}

static void a_recorded_plugin_differing_only_in_case_from_a_running_id_is_kept(void) {
    start_world("start-plugin-case");
    register_test_host("1.0.0");
    enable_plugin_a();
    cJSON *run = parsed(RECORDED_RUN);
    cJSON_AddStringToObject(run, "Runtime", "3.0.0");
    char *text = cJSON_PrintUnformatted(run);
    char references[1024];
    snprintf(references, sizeof references, "{\"run\":%s,\"next\":{}}", text);
    record_references(TEST_HOST, references);
    spisor_memory_release(written_run_record(state, TEST_HOST, run, RUNTIME_DEFAULT_CHECK_MILLISECONDS));
    catalog_answer started = start_host(0);
    expect_success(started, "plugin case");
    check_text(text_at(value_at(started.tree, "plan/run"), "Runtime"), "3.0.0", "the recorded id in its own case kept");
    check_text(text_at(value_at(started.tree, "plan/run"), "runtime"), "0.1.0", "the running library beside it");
    cJSON_free(text);
    cJSON_Delete(run);
    cJSON_Delete(started.tree);
    finish_base();
}

static void a_live_run_naming_the_host_in_another_case_does_not_keep_its_recorded_run(void) {
    start_world("start-host-case");
    register_test_host("1.0.0");
    enable_plugin_a();
    record_a_previous_start();
    cJSON *other = parsed("{\"Test-Host\":\"1.0.0\"}");
    spisor_memory_release(written_run_record(state, "other-host", other, RUNTIME_DEFAULT_CHECK_MILLISECONDS));
    cJSON_Delete(other);
    catalog_answer started = start_host(0);
    expect_success(started, "host case");
    CHECK(is_false_at(started.tree, "reusedRecordedRun"));
    cJSON_Delete(started.tree);
    finish_base();
}

static void the_timers_are_the_runtimes_own(void) {
    start_world("start-timers");
    register_test_host("1.0.0");
    enable_plugin_a();
    catalog_answer started = start_host(1);
    expect_success(started, "timers");
    expect_member_json(started.tree, "timers",
                       "{\"recordRunMilliseconds\":5000,\"pruneFailuresBeforeExit\":6,\"updateCheckMilliseconds\":3600000}",
                       "timers");
    cJSON_Delete(started.tree);
    finish_base();
}

static void a_non_session_start_answers_no_timers(void) {
    start_world("start-no-timers");
    register_test_host("1.0.0");
    enable_plugin_a();
    catalog_answer started = start_host(0);
    expect_success(started, "no timers");
    CHECK(value_at(started.tree, "timers") == NULL);
    CHECK(value_at(started.tree, "home") == NULL);
    cJSON_Delete(started.tree);
    finish_base();
}

/** A library version installed for the platform this build of the runtime resolves for. */
static void install_library_here(const char *id, const char *version) {
    char rest[512];
    snprintf(rest, sizeof rest, "libraries/%s/%s/%s/.stored.json", id, version, runtime_platform_key());
    list_library(id, version, version);
    write_in(cache, rest, "{\"files\":{}}");
}

static void a_start_writes_no_hint_for_the_registered_host(void) {
    start_world("start-no-hint");
    install_library_here("runtime", "0.1.0");
    install_library_here("runtime", "0.2.0");
    write_catalog();
    register_test_host("1.0.0");
    enable_plugin_a();
    catalog_answer started = start_host(1);
    expect_success(started, "no hint");
    CHECK(!has_hint(cache, TEST_HOST));
    cJSON_Delete(started.tree);
    finish_base();
}

static void the_identity_version_is_the_one_the_plan_runs(void) {
    start_world("start-identity-version");
    register_test_host("1.0.0");
    enable_plugin_a();
    use(TEST_HOST, "2.0.0");
    catalog_answer started = start_host(1);
    expect_success(started, "identity version");
    check_text(text_at(value_at(started.tree, "plan/run"), TEST_HOST), "2.0.0", "switched run");
    check_text(text_at(value_at(started.tree, "identity"), "version"), "2.0.0", "identity runs the switched version");
    cJSON_Delete(started.tree);
    finish_base();
}

/**
 * A second in-process host in one home, as a second Plum starts, reuses the run the first recorded while the
 * first's run record is live, whatever the set in use holds by then.
 */
static void a_second_in_process_start_reuses_the_live_run_beside_a_newer_set(void) {
    start_world("start-in-process-twice");
    register_test_host("1.0.0");
    enable_plugin_a();
    use(TEST_HOST, "1.0.0");
    cJSON *first = start_in_process();
    CHECK(cJSON_IsFalse(value_at(first, "reusedRecordedRun")));
    check_text(text_at(value_at(first, "plan/run"), TEST_HOST), "1.0.0", "the first runs the version in use");
    use(TEST_HOST, "2.0.0");
    cJSON *second = start_in_process();
    CHECK(cJSON_IsTrue(value_at(second, "reusedRecordedRun")));
    check_text(text_at(value_at(second, "plan/run"), TEST_HOST), "1.0.0", "the second reuses the running version");
    cJSON_Delete(first);
    cJSON_Delete(second);
    finish_base();
}

static void a_refused_session_start_publishes_its_refusal(void) {
    start_world("start-refusal-published");
    catalog_answer started = start_host(1);
    CHECK(started.status == SPISOR_REFUSED);
    char *path = runtime_joined(state, "processes/" TEST_HOST ".ready.json");
    cJSON *record = read_json_file(path);
    CHECK(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(record, "pid")) == (double)current_process_id());
    check_text(text_at(record, "refused"), text_at(started.tree, "message"), "published refusal");
    check_text(text_at(record, "fix"), REINSTALL_FIX, "published fix");
    cJSON_Delete(record);
    spisor_memory_release(path);
    cJSON_Delete(started.tree);
    finish_base();
}

static void a_refused_non_session_start_publishes_nothing(void) {
    start_world("start-refusal-unpublished");
    catalog_answer started = start_host(0);
    CHECK(started.status == SPISOR_REFUSED);
    CHECK(!exists_in(state, "processes/" TEST_HOST ".ready.json"));
    cJSON_Delete(started.tree);
    finish_base();
}

/**
 * Lists plugin `id` at 1.0.0 written in `language` and installs it with a manifest declaring `capabilities` and,
 * unless NULL, `actions`, both JSON objects; the catalog is written by the caller.
 */
/** A plugin in language installed with capabilities, its actions or NULL, and its access list or NULL. */
static void install_granted_plugin(const char *id, const char *language, const char *capabilities, const char *actions,
                                   const char *access) {
    char manifest[1024];
    char rest[512];
    list_plugin(id, "1.0.0", "1.0.0");
    cJSON *item = cJSON_GetObjectItemCaseSensitive(catalog_items, id);
    cJSON_ReplaceItemInObjectCaseSensitive(item, "language", cJSON_CreateString(language));
    use(id, "1.0.0");
    snprintf(manifest, sizeof manifest, "{\"id\":\"%s\",\"version\":\"1.0.0\",\"capabilities\":%s%s%s%s%s}", id,
             capabilities, actions == NULL ? "" : ",\"actions\":", actions == NULL ? "" : actions,
             access == NULL ? "" : ",\"access\":", access == NULL ? "" : access);
    snprintf(rest, sizeof rest, "bundles/%s/1.0.0/plugin.json", id);
    write_in(cache, rest, manifest);
}

static void install_layered_plugin(const char *id, const char *language, const char *capabilities, const char *actions) {
    install_granted_plugin(id, language, capabilities, actions, NULL);
}

#define NO_CAPABILITIES "{\"provides\":[],\"consumes\":[]}"
#define GREET_ACTION "{\"greet\":{\"call\":{\"service\":\"plugin-stub\",\"method\":\"greet\"}}}"
#define LOGIN_ACTION "{\"login\":{\"call\":{\"service\":\"provider:accounts\",\"method\":\"login\"}}}"

/** plugin-stub with an action, a SERVE-only proxy consuming forebay.connector, and its provider, all TypeScript. */
static void lay_out_proxy_world(const char *label) {
    start_world(label);
    register_test_host("1.0.0");
    install_layered_plugin("plugin-stub", TYPESCRIPT, NO_CAPABILITIES, GREET_ACTION);
    install_layered_plugin("proxy", TYPESCRIPT, "{\"provides\":[],\"consumes\":[\"forebay.connector\"]}", NULL);
    install_layered_plugin("provider", TYPESCRIPT, "{\"provides\":[\"forebay.connector\"],\"consumes\":[]}",
                           LOGIN_ACTION);
    write_catalog();
    write_settings(application_home, "{\"plugins\":{\"plugin-stub\":{\"enabled\":true},\"proxy\":{\"enabled\":true},"
                                     "\"provider\":{\"enabled\":true}}}");
}

static void lay_out_two_layers(const char *label) {
    start_world(label);
    register_test_host("1.0.0");
    require_front_door("scripted");
    install_layered_plugin("scripted", TYPESCRIPT, NO_CAPABILITIES, NULL);
    install_layered_plugin("compiled", FIXTURE, NO_CAPABILITIES, NULL);
    write_catalog();
    write_settings(application_home, "{\"plugins\":{\"scripted\":{\"enabled\":true},\"compiled\":{\"enabled\":true}}}");
}

static void install_front_door(const char *id) {
    char rest[512];
    char manifest[512];
    install_layered_plugin(id, TYPESCRIPT, NO_CAPABILITIES, NULL);
    snprintf(manifest, sizeof manifest, "{\"id\":\"%s\",\"version\":\"1.0.0\",\"frontDoor\":{}}", id);
    snprintf(rest, sizeof rest, "bundles/%s/1.0.0/plugin.json", id);
    write_in(cache, rest, manifest);
}

/** Two front doors and plugin a, all enabled for every loader, the registered one saying `facts` of itself. */
static void lay_out_two_front_doors(const char *label, const char *facts) {
    start_world(label);
    register_test_host("1.0.0");
    register_facts(facts);
    install_front_door("mine");
    install_front_door("theirs");
    write_catalog();
    write_settings(application_home, "{}");
    write_in(portable, "settings.json", "{\"plugins\":{\"mine\":{\"enabled\":true},\"theirs\":{\"enabled\":true},"
                                        "\"a\":{\"enabled\":true}}}");
}

static void expect_plugins(int session, const char *expected, const char *label) {
    catalog_answer started = start_host(session);
    expect_success(started, label);
    expect_member_json(started.tree, "plan/plugins", expected, label);
    cJSON_Delete(started.tree);
}

static void a_front_door_the_loader_does_not_require_is_in_no_session_of_it(void) {
    lay_out_two_front_doors("start-other-door", "{\"frontDoor\":\"mine\"}");
    expect_plugins(1, "{\"a\":\"1.0.0\",\"mine\":\"1.0.0\"}", "a session start beside another loader's front door");
    expect_references(TEST_HOST,
                      "{\"run\":{\"test-host\":\"1.0.0\",\"typescript-host\":\"2.0.0\",\"runtime\":\"0.1.0\","
                      "\"a\":\"1.0.0\",\"mine\":\"1.0.0\"},\"next\":{}}",
                      "no reference to another loader's front door");
    cJSON *places = cJSON_CreateObject();
    cJSON_AddStringToObject(places, "state", state);
    cJSON_AddStringToObject(places, "cache", cache);
    cJSON_AddStringToObject(places, "portable", portable);
    cJSON *refusal = NULL;
    cJSON *list = runtime_new_session_list(places, TEST_HOST, &refusal);
    CHECK(value_at(list, "planned/mine") != NULL && value_at(list, "planned/theirs") == NULL);
    expect_member_json(list, "missing", "{}", "another loader's front door is not missing either");
    cJSON_Delete(refusal);
    cJSON_Delete(list);
    cJSON_Delete(places);
    finish_base();
}

static void a_front_door_two_loaders_require_runs_in_both(void) {
    lay_out_two_front_doors("start-both-doors", "{\"frontDoor\":\"mine\",\"requires\":[\"theirs\"]}");
    expect_plugins(1, "{\"a\":\"1.0.0\",\"mine\":\"1.0.0\",\"theirs\":\"1.0.0\"}", "a loader requiring both");
    finish_base();
}

static void a_front_door_no_loader_requires_runs_nowhere(void) {
    lay_out_two_front_doors("start-no-door", "{\"requires\":[]}");
    expect_plugins(1, "{\"a\":\"1.0.0\"}", "a loader requiring none");
    finish_base();
}

static void a_run_identity_may_carry_its_layer_after_a_dot(void) {
    CHECK(runtime_is_plain_host_id("quill-loader.fixture-one"));
}

static void each_layer_plans_only_the_plugins_of_its_language(void) {
    lay_out_two_layers("start-layers");
    catalog_answer javascript = start_layer_in(environment_json(), 1, TYPESCRIPT, NULL);
    expect_success(javascript, "javascript layer");
    expect_member_json(javascript.tree, "plan/plugins", "{\"scripted\":\"1.0.0\"}", "the javascript layer's plugins");
    catalog_answer native = start_layer_in(environment_json(), 1, FIXTURE, NULL);
    expect_success(native, "native layer");
    expect_member_json(native.tree, "plan/plugins", "{\"compiled\":\"1.0.0\"}", "the native layer's plugins");
    cJSON_Delete(javascript.tree);
    cJSON_Delete(native.tree);
    finish_base();
}

static void a_start_no_language_can_hold_the_front_door_of_is_refused(void) {
    start_world("start-two-doors");
    register_test_host("1.0.0");
    install_layered_plugin("scripted", TYPESCRIPT, NO_CAPABILITIES, NULL);
    install_layered_plugin("compiled", FIXTURE, NO_CAPABILITIES, NULL);
    write_catalog();
    write_settings(application_home, "{\"plugins\":{\"scripted\":{\"enabled\":true},\"compiled\":{\"enabled\":true}}}");
    catalog_answer started = start_layer_in(environment_json(), 1, TYPESCRIPT, NULL);
    expect_refused_with(started, "so no one language holds its front door",
                        "name the plugin that holds the front door in the loader's host.json, or enable plugins of "
                        "one language only, then install the loader again",
                        "two languages and no required plugin");
    cJSON_Delete(started.tree);
    finish_base();
}

static void a_start_whose_first_required_plugin_no_catalog_lists_is_refused(void) {
    start_world("start-unlisted-door");
    register_test_host("1.0.0");
    require_front_door("brewed");
    install_layered_plugin("scripted", TYPESCRIPT, NO_CAPABILITIES, NULL);
    write_catalog();
    write_settings(application_home, "{\"plugins\":{\"scripted\":{\"enabled\":true}}}");
    catalog_answer started = start_layer_in(environment_json(), 1, TYPESCRIPT, NULL);
    expect_refused_with(started, "brewed, the first plugin the loader requires, is listed in no catalog source",
                        "add a catalog source listing brewed, then install the loader again", "the unlisted front door");
    cJSON_Delete(started.tree);
    finish_base();
}

/** An in-process start of TEST_HOST's TypeScript layer, answering its plan or its refusal. */
static cJSON *started_in_process(cJSON **refusal) {
    cJSON *environment = environment_json();
    cJSON *libraries = parsed("{\"runtime\":\"0.1.0\"}");
    runtime_hosts_start_request request = {environment, TEST_HOST, LAYER, "2.0.0", libraries, 1, 1,
                                           TYPESCRIPT, NULL, 0};
    *refusal = NULL;
    cJSON *answer = runtime_hosts_start(&request, refusal);
    cJSON_Delete(libraries);
    cJSON_Delete(environment);
    return answer;
}

/** A world whose loader requires the TypeScript plugin scripted, installed, with `settings` in its home. */
static void lay_out_required_world(const char *label, const char *settings) {
    start_world(label);
    register_test_host("1.0.0");
    require_front_door("scripted");
    install_layered_plugin("scripted", TYPESCRIPT, NO_CAPABILITIES, NULL);
    write_catalog();
    write_settings(application_home, settings);
}

/**
 * An in-process start has no launch before it to check the loader's required plugins, so the start itself refuses
 * one that is disabled, naming the setting and the file that turns it back on.
 */
static void an_in_process_start_of_a_loader_whose_required_plugin_is_disabled_is_refused(void) {
    lay_out_required_world("start-in-process-required-disabled", "{\"plugins\":{\"scripted\":{\"enabled\":false}}}");
    cJSON *refusal = NULL;
    cJSON *answer = started_in_process(&refusal);
    CHECK(answer == NULL && refusal != NULL);
    check_text(text_at(refusal, "message"), "the plugin scripted that " TEST_HOST " requires is disabled",
               "the disabled required plugin");
    const char *fix = text_at(refusal, "fix");
    CHECK(fix != NULL && strstr(fix, "set plugins.scripted.enabled to true in ") == fix);
    cJSON_Delete(answer);
    cJSON_Delete(refusal);
    finish_base();
}

/** Settings nobody can read say nothing of the plugin, so the start names the file and not the plugin. */
static void a_start_whose_settings_cannot_be_read_says_so(void) {
    lay_out_required_world("start-required-unreadable", "{\"plugins\":{\"scripted\":{\"enabled\":true}}}");
    write_in(application_home, "config/settings.json", "{\"plugins\":{\"scripted\":{\"enab");
    cJSON *refusal = NULL;
    cJSON *answer = started_in_process(&refusal);
    const char *message = text_at(refusal, "message");
    CHECK(answer == NULL && message != NULL && strstr(message, "settings.json cannot be read") != NULL);
    CHECK(message == NULL || strstr(message, "disabled") == NULL);
    cJSON_Delete(answer);
    cJSON_Delete(refusal);
    finish_base();
}

/** Somebody who saves the settings again and again, broken at every other time, until told to stop. */
typedef struct settings_writer {
    char path[1500];
    char *whole;
    spisor_mutex lock;
    int is_stopped;
} settings_writer;

static int is_told_to_stop(settings_writer *writer) {
    spisor_mutex_lock(&writer->lock);
    int is_stopped = writer->is_stopped;
    spisor_mutex_unlock(&writer->lock);
    return is_stopped;
}

static void tell_to_stop(settings_writer *writer) {
    spisor_mutex_lock(&writer->lock);
    writer->is_stopped = 1;
    spisor_mutex_unlock(&writer->lock);
}

static void break_and_mend(void *argument) {
    settings_writer *writer = argument;
    for (int turn = 0; !is_told_to_stop(writer); turn++) {
        const char *text = turn % 2 == 0 ? "{ half" : writer->whole;
        (void)spisor_replace_file(writer->path, (const uint8_t *)text, strlen(text));
        runtime_pause_milliseconds(turn % 7);
    }
}

/** Has spisor-host's own settings name the catalog source, as an install does, and the loader's only what it runs. */
static void name_sources_apart(const char *loader_settings) {
    char ecosystem_home[1500];
    cJSON *registration = cJSON_CreateObject();
    snprintf(ecosystem_home, sizeof ecosystem_home, "%s/ecosystem", scratch);
    cJSON_AddStringToObject(registration, "id", RUNTIME_ECOSYSTEM_HOST_ID);
    cJSON_AddStringToObject(registration, "kind", "host");
    cJSON_AddStringToObject(registration, "version", "1.0.0");
    cJSON_AddStringToObject(registration, "home", ecosystem_home);
    write_tree(state, "hosts/" RUNTIME_ECOSYSTEM_HOST_ID ".json", registration);
    write_settings(ecosystem_home, "{}");
    write_in(application_home, "config/settings.json", loader_settings);
}

/**
 * Settings of a home that is no full path would be those of the folder the user stands in, and with them the place
 * plugins are fetched from.
 */
static void a_damaged_registration_never_reads_settings_of_the_current_folder(void) {
    lay_out_required_world("start-relative-home", "{}");
    name_sources_apart("{\"plugins\":{\"scripted\":{\"enabled\":true}}}");
    write_in(state, "hosts/" RUNTIME_ECOSYSTEM_HOST_ID ".json",
             "{\"id\":\"" RUNTIME_ECOSYSTEM_HOST_ID "\",\"kind\":\"host\",\"version\":\"1.0.0\",\"home\":\"ecosystem\"}");
    catalog_answer started = start_layer_in(environment_json(), 1, TYPESCRIPT, NULL);
    CHECK(started.status != SPISOR_OK);
    check_text(text_at(started.tree, "message"), RUNTIME_UNUSABLE_HOME_MESSAGE, "a start whose sources have no full path");
    cJSON_Delete(started.tree);
    finish_base();
}

static void required_plugins_are_not_looked_for_in_settings_of_the_current_folder(void) {
    static const char *const homes[] = {"", "application"};
    lay_out_required_world("required-relative-home", "{}");
    cJSON *registration = cJSON_Parse("{\"frontDoor\":\"scripted\"}");
    for (int index = 0; index < 2; index++) {
        cJSON *refusal = NULL;
        CHECK(!runtime_check_required_plugins(cache, portable, TEST_HOST, homes[index], registration, &refusal));
        check_text(text_at(refusal, "message"), RUNTIME_UNUSABLE_HOME_MESSAGE, "a loader whose home is no full path");
        cJSON_Delete(refusal);
    }
    cJSON_Delete(registration);
    finish_base();
}

/** What the starts beside a settings file being mended came to. */
typedef struct start_counts {
    int started;
    int refused;
    int without;
    int blamed;
} start_counts;

static void count_start(start_counts *counts) {
    catalog_answer answer = start_layer_in(environment_json(), 1, TYPESCRIPT, NULL);
    const char *message = text_at(answer.tree, "message");
    int is_told = message != NULL && strstr(message, "settings.json cannot be read") != NULL;
    counts->started += answer.status == SPISOR_OK;
    counts->refused += is_told;
    counts->without += answer.status == SPISOR_OK && value_at(answer.tree, "plan/plugins/scripted") == NULL;
    counts->blamed += answer.status != SPISOR_OK && !is_told;
    cJSON_Delete(answer.tree);
}

/**
 * A start that read the file of the settings in the folder home broken and whole would pass for one whose plugin is
 * enabled and run without it, or blame the plugin for what the file could not say.
 */
static void a_start_while_settings_are_mended_runs_its_plugin_or_is_refused(const char *label, const char *home) {
    lay_out_required_world(label, "{}");
    char *mended = runtime_joined(scratch, home);
    name_sources_apart("{\"plugins\":{\"scripted\":{\"enabled\":true}}}");
    settings_writer writer = {.whole = text_in(mended, "config/settings.json"), .lock = SPISOR_MUTEX_INIT};
    runtime_thread thread;
    start_counts counts = {0, 0, 0, 0};
    char *path = runtime_joined(mended, "config/settings.json");
    snprintf(writer.path, sizeof writer.path, "%s", path);
    spisor_memory_release(path);
    spisor_memory_release(mended);
    CHECK(runtime_thread_start(&thread, break_and_mend, &writer));
    double since = runtime_clock_milliseconds();
    while ((counts.started < STARTS || counts.refused < STARTS) &&
           runtime_clock_milliseconds() - since < STARTING_MILLISECONDS) {
        count_start(&counts);
    }
    tell_to_stop(&writer);
    runtime_thread_join(&thread);
    CHECK(counts.started > 0 && counts.refused > 0);
    if (counts.without > 0 || counts.blamed > 0) {
        fprintf(stderr, "%d of %d starts run without the plugin the loader requires, %d were refused for another reason\n",
                counts.without, counts.started, counts.blamed);
        check_failures++;
    }
    spisor_memory_release(writer.whole);
    finish_base();
}

/** The start with the settings file in the folder home unreadable has to name that file and what is at stake. */
static void expect_named(const char *home) {
    char rest[128];
    snprintf(rest, sizeof rest, "%s/config/settings.json", home);
    write_in(scratch, rest, "{ half");
    catalog_answer started = start_layer_in(environment_json(), 1, TYPESCRIPT, NULL);
    const char *message = text_at(started.tree, "message");
    const char *file = message == NULL ? NULL : strstr(message, home);
    if (started.status != SPISOR_REFUSED || file == NULL || strstr(file, "settings.json cannot be read") == NULL ||
        strstr(file, "would be missing") == NULL) {
        fprintf(stderr, "settings of the %s unreadable: %s\n", home, message == NULL ? "started" : message);
        check_failures++;
    }
    cJSON_Delete(started.tree);
}

/** The shared settings enable the required plugin, so nothing but the file says that another could be missing. */
static void a_start_that_would_miss_what_an_unreadable_file_sets_names_it(void) {
    lay_out_required_world("start-own-unreadable", "{}");
    name_sources_apart("{}");
    write_in(portable, "settings.json", "{\"plugins\":{\"scripted\":{\"enabled\":true}}}");
    expect_named("application");
    finish_base();
    lay_out_required_world("start-sources-unreadable", "{}");
    name_sources_apart("{\"plugins\":{\"scripted\":{\"enabled\":true}}}");
    expect_named("ecosystem");
    finish_base();
}

/** Enabled and installed, but not at the one version its user pinned: ready without it, the start would serve nothing. */
static void a_start_that_would_run_without_a_required_plugin_is_refused(void) {
    lay_out_required_world("start-required-pinned-away", "{}");
    name_sources_apart("{\"plugins\":{\"scripted\":{\"enabled\":true,\"pin\":\"9.9.9\"}}}");
    catalog_answer started = start_layer_in(environment_json(), 1, TYPESCRIPT, NULL);
    const char *message = text_at(started.tree, "message");
    CHECK(started.status == SPISOR_REFUSED && message != NULL && strstr(message, "scripted") != NULL);
    cJSON_Delete(started.tree);
    finish_base();
}

/** A SERVE session start is gated as the in-process one is, so hosts.start is the one gate whatever launch checked. */
static void a_serve_session_start_of_a_loader_whose_required_plugin_is_disabled_is_refused(void) {
    lay_out_required_world("start-serve-required-disabled", "{\"plugins\":{\"scripted\":{\"enabled\":false}}}");
    catalog_answer started = start_layer_in(environment_json(), 1, TYPESCRIPT, NULL);
    CHECK(started.status == SPISOR_REFUSED);
    check_text(text_at(started.tree, "message"), "the plugin scripted that " TEST_HOST " requires is disabled",
               "the disabled required plugin at a SERVE start");
    cJSON_Delete(started.tree);
    finish_base();
}

/** An action start runs one plugin's action, which the loader's required plugins do not gate. */
static void an_action_start_of_a_loader_whose_required_plugin_is_disabled_is_not_gated(void) {
    lay_out_required_world("start-action-required-disabled", "{\"plugins\":{\"scripted\":{\"enabled\":false}}}");
    catalog_answer started = start_layer_in(environment_json(), 0, TYPESCRIPT, "scripted");
    const char *message = text_at(started.tree, "message");
    CHECK(message == NULL || strstr(message, "requires is disabled") == NULL);
    cJSON_Delete(started.tree);
    finish_base();
}

static void an_in_process_start_of_a_loader_whose_required_plugin_is_enabled_starts(void) {
    lay_out_required_world("start-in-process-required-enabled", "{\"plugins\":{\"scripted\":{\"enabled\":true}}}");
    cJSON *refusal = NULL;
    cJSON *answer = started_in_process(&refusal);
    CHECK(answer != NULL && refusal == NULL);
    cJSON_Delete(answer);
    cJSON_Delete(refusal);
    finish_base();
}

static void an_unknown_layer_language_is_malformed(void) {
    start_world("start-unknown-layer");
    register_test_host("1.0.0");
    catalog_answer started = start_layer_in(environment_json(), 1, "spisor", NULL);
    CHECK(started.status == SPISOR_MALFORMED);
    cJSON_Delete(started.tree);
    finish_base();
}

/** An action of plugin-stub beside a live session's SERVE-only proxy must never start a second proxy. */
static void an_action_start_plans_the_actions_plugin_without_a_serve_only_plugin_beside_it(void) {
    lay_out_proxy_world("start-action-alone");
    catalog_answer started = start_layer_in(environment_json(), 0, TYPESCRIPT, "plugin-stub");
    expect_success(started, "action alone");
    expect_member_json(started.tree, "plan/plugins", "{\"plugin-stub\":\"1.0.0\"}", "the action's plugin alone");
    cJSON_Delete(started.tree);
    finish_base();
}

static void an_action_start_of_a_consumer_plans_its_provider_too(void) {
    lay_out_proxy_world("start-action-provider");
    catalog_answer started = start_layer_in(environment_json(), 0, TYPESCRIPT, "proxy");
    expect_success(started, "action with provider");
    expect_member_json(started.tree, "plan/plugins", "{\"provider\":\"1.0.0\",\"proxy\":\"1.0.0\"}",
                       "the consumer and its provider");
    cJSON_Delete(started.tree);
    finish_base();
}

#define SESSION_RUN "{\"test-host\":\"1.0.0\",\"proxy\":\"0.9.0\",\"plugin-stub\":\"0.9.0\"}"
#define SESSION_REFERENCES "{\"run\":" SESSION_RUN ",\"next\":{\"plugin-stub\":\"1.0.0\",\"test-host\":\"1.1.0\"}}"

/** A window runs the proxy and plugin-stub at 0.9.0, 1.0.0 of both waits, and the provider was installed since. */
static char *lay_out_open_window(const char *label) {
    lay_out_proxy_world(label);
    use("proxy", "0.9.0");
    use("plugin-stub", "0.9.0");
    record_references(TEST_HOST, SESSION_REFERENCES);
    cJSON *run = parsed(SESSION_RUN);
    char *live = written_run_record(state, TEST_HOST, run, RUNTIME_DEFAULT_CHECK_MILLISECONDS);
    cJSON_Delete(run);
    CHECK(live != NULL);
    return live;
}

static void expect_action_plan(const char *plugin, const char *plugins, const char *label) {
    catalog_answer started = start_layer_in(environment_json(), 0, TYPESCRIPT, plugin);
    expect_success(started, label);
    CHECK(is_true_at(started.tree, "reusedRecordedRun"));
    expect_member_json(started.tree, "plan/plugins", plugins, label);
    check_text(text_at(value_at(started.tree, "plan/run"), TEST_HOST), "1.0.0", "the host the window runs");
    expect_references(TEST_HOST, SESSION_REFERENCES, "nothing is applied or recorded");
    cJSON_Delete(started.tree);
}

/** Its login is what makes it usable, so it does not wait for every window to close. */
static void an_action_of_a_plugin_installed_beside_an_open_window_is_planned_from_what_is_installed(void) {
    char *live = lay_out_open_window("start-action-installed-since");
    expect_action_plan("provider", "{\"provider\":\"1.0.0\"}", "installed since");
    spisor_memory_release(live);
    finish_base();
}

static void an_action_of_a_plugin_the_open_window_runs_keeps_its_version(void) {
    char *live = lay_out_open_window("start-action-of-the-session");
    expect_action_plan("plugin-stub", "{\"plugin-stub\":\"0.9.0\"}", "the session's version");
    spisor_memory_release(live);
    finish_base();
}

/** What it needs runs at the window's version where the window runs it, and as installed where not. */
static void an_action_of_an_installed_consumer_plans_its_provider_beside_an_open_window(void) {
    char *live = lay_out_open_window("start-action-needs-the-session");
    install_layered_plugin("consumer", TYPESCRIPT, "{\"provides\":[],\"consumes\":[\"forebay.connector\"]}", LOGIN_ACTION);
    write_catalog();
    write_settings(application_home, "{\"plugins\":{\"plugin-stub\":{\"enabled\":true},\"proxy\":{\"enabled\":true},"
                                     "\"provider\":{\"enabled\":true},\"consumer\":{\"enabled\":true}}}");
    expect_action_plan("consumer", "{\"consumer\":\"1.0.0\",\"provider\":\"1.0.0\"}", "the consumer and its provider");
    spisor_memory_release(live);
    finish_base();
}

static void an_action_of_a_disabled_or_missing_plugin_is_not_planned_beside_an_open_window(void) {
    char *live = lay_out_open_window("start-action-disabled-since");
    write_settings(application_home, "{\"plugins\":{\"plugin-stub\":{\"enabled\":true},\"proxy\":{\"enabled\":true},"
                                     "\"provider\":{\"enabled\":false}}}");
    expect_action_plan("provider", "{}", "disabled");
    expect_action_plan("nobody", "{}", "not installed");
    spisor_memory_release(live);
    finish_base();
}

/** Another layer's start joins the session as it runs, so what was installed since stays out of it. */
static void a_start_that_is_no_action_leaves_out_what_was_installed_since(void) {
    char *live = lay_out_open_window("start-other-installed-since");
    catalog_answer started = start_host(0);
    expect_success(started, "no action");
    expect_member_json(started.tree, "plan/plugins", "{\"plugin-stub\":\"0.9.0\",\"proxy\":\"0.9.0\"}", "the session's plugins");
    cJSON_Delete(started.tree);
    spisor_memory_release(live);
    finish_base();
}

/** `front`'s action consumes x, `middle` provides x and consumes y, `back` provides y; `watcher` consumes y alone. */
static void an_action_start_plans_the_providers_of_its_providers(void) {
    start_world("start-action-transitive");
    register_test_host("1.0.0");
    install_layered_plugin("front", TYPESCRIPT, "{\"provides\":[],\"consumes\":[\"x\"]}", GREET_ACTION);
    install_layered_plugin("middle", TYPESCRIPT, "{\"provides\":[\"x\"],\"consumes\":[\"y\"]}", NULL);
    install_layered_plugin("back", TYPESCRIPT, "{\"provides\":[\"y\"],\"consumes\":[]}", NULL);
    install_layered_plugin("watcher", TYPESCRIPT, "{\"provides\":[],\"consumes\":[\"y\"]}", NULL);
    write_catalog();
    write_settings(application_home, "{\"plugins\":{\"front\":{\"enabled\":true},\"middle\":{\"enabled\":true},"
                                     "\"back\":{\"enabled\":true},\"watcher\":{\"enabled\":true}}}");
    catalog_answer started = start_layer_in(environment_json(), 0, TYPESCRIPT, "front");
    expect_success(started, "transitive action");
    expect_member_json(started.tree, "plan/plugins",
                       "{\"back\":\"1.0.0\",\"front\":\"1.0.0\",\"middle\":\"1.0.0\"}",
                       "the action's plugin, its provider and its provider's provider");
    cJSON_Delete(started.tree);
    finish_base();
}

#define ROUTE_GRANT "[{\"kind\":\"network\",\"mode\":\"route\",\"target\":\"any\"}]"

/**
 * A route steps between the other plugins' requests, so an action's layer runs every enabled plugin of its language
 * holding the route grant beside the action's plugin: never one disabled, one of another language, one whose route
 * grant names another target, or one holding only another network grant.
 */
static void an_action_start_plans_the_route_plugins_of_its_layer_too(void) {
    start_world("start-action-route");
    register_test_host("1.0.0");
    require_front_door("plugin-stub");
    install_layered_plugin("plugin-stub", TYPESCRIPT, NO_CAPABILITIES, GREET_ACTION);
    install_granted_plugin("router", TYPESCRIPT, NO_CAPABILITIES, NULL, ROUTE_GRANT);
    install_granted_plugin("sleeping-router", TYPESCRIPT, NO_CAPABILITIES, NULL, ROUTE_GRANT);
    install_granted_plugin("foreign-router", FIXTURE, NO_CAPABILITIES, NULL, ROUTE_GRANT);
    install_granted_plugin("narrow-router", TYPESCRIPT, NO_CAPABILITIES, NULL,
                           "[{\"kind\":\"network\",\"mode\":\"route\",\"target\":\"setting:route\"}]");
    install_granted_plugin("connector", TYPESCRIPT, NO_CAPABILITIES, NULL,
                           "[{\"kind\":\"network\",\"mode\":\"connect\",\"target\":\"any\"}]");
    write_catalog();
    write_settings(application_home, "{\"plugins\":{\"plugin-stub\":{\"enabled\":true},\"router\":{\"enabled\":true},"
                                     "\"sleeping-router\":{\"enabled\":false},\"foreign-router\":{\"enabled\":true},"
                                     "\"narrow-router\":{\"enabled\":true},\"connector\":{\"enabled\":true}}}");
    catalog_answer started = start_layer_in(environment_json(), 0, TYPESCRIPT, "plugin-stub");
    expect_success(started, "action beside a route plugin");
    expect_member_json(started.tree, "plan/plugins", "{\"plugin-stub\":\"1.0.0\",\"router\":\"1.0.0\"}",
                       "the action's plugin and the layer's enabled route plugin");
    cJSON_Delete(started.tree);
    finish_base();
}

static cJSON *start_layer_directly(const cJSON *environment, const cJSON *libraries, const char *layer_id,
                                   const char *layer_language) {
    runtime_hosts_start_request request = {environment, TEST_HOST, layer_id, "2.0.0", libraries, 0, 0,
                                           layer_language, NULL, 0};
    cJSON *refusal = NULL;
    cJSON *answer = runtime_hosts_start(&request, &refusal);
    CHECK(answer != NULL && refusal == NULL);
    cJSON_Delete(refusal);
    return answer;
}

/** The layer that does not hold the front door runs as `<host>.<runtime>`, the one that does as the host. */
static void the_layer_without_the_front_door_runs_under_its_own_identity(void) {
    lay_out_two_layers("start-identities");
    cJSON *libraries = parsed("{\"runtime\":\"0.1.0\"}");
    cJSON *environment = environment_json();
    cJSON *front = start_layer_directly(environment, libraries, LAYER, TYPESCRIPT);
    cJSON *other = start_layer_directly(environment, libraries, "fixture-one-host", FIXTURE);
    check_text(text_at(front, "runId"), TEST_HOST, "the front door's identity");
    check_text(text_at(other, "runId"), TEST_HOST "." FIXTURE, "the other layer's identity");
    runtime_hosts_start_undo(cJSON_GetObjectItemCaseSensitive(front, "plan"));
    runtime_hosts_start_undo(cJSON_GetObjectItemCaseSensitive(other, "plan"));
    cJSON_Delete(front);
    cJSON_Delete(other);
    cJSON_Delete(environment);
    cJSON_Delete(libraries);
    finish_base();
}

/** Two layers each checking for updates would schedule and fetch the same versions into one cache at once. */
static void only_the_front_door_layer_checks_for_updates(void) {
    lay_out_two_layers("start-update-check");
    catalog_answer front = start_layer_in(environment_json(), 1, TYPESCRIPT, NULL);
    catalog_answer other = start_layer_in(environment_json(), 1, FIXTURE, NULL);
    expect_success(front, "the front door's session start");
    expect_success(other, "the other layer's session start");
    CHECK(cJSON_GetNumberValue(value_at(front.tree, "timers/updateCheckMilliseconds")) ==
          RUNTIME_UPDATE_CHECK_MILLISECONDS);
    CHECK(cJSON_GetNumberValue(value_at(other.tree, "timers/updateCheckMilliseconds")) == 0);
    cJSON_Delete(front.tree);
    cJSON_Delete(other.tree);
    finish_base();
}

static void an_action_of_a_plugin_in_the_other_layer_is_refused_naming_its_layer(void) {
    start_world("start-action-other-layer");
    register_test_host("1.0.0");
    require_front_door("scripted");
    install_layered_plugin("scripted", TYPESCRIPT, NO_CAPABILITIES, NULL);
    install_layered_plugin("compiled", FIXTURE, NO_CAPABILITIES, GREET_ACTION);
    write_catalog();
    write_settings(application_home, "{\"plugins\":{\"scripted\":{\"enabled\":true},\"compiled\":{\"enabled\":true}}}");
    catalog_answer started = start_layer_in(environment_json(), 0, TYPESCRIPT, "compiled");
    CHECK(started.status == SPISOR_REFUSED);
    const char *message = text_at(started.tree, "message");
    CHECK(message != NULL && strstr(message, "compiled runs in the fixture-one layer") != NULL);
    expect_fix(started, "start the action in the fixture-one layer, as spisor-host action does", "the misplaced fix");
    cJSON_Delete(started.tree);
    finish_base();
}

/**
 * The other layer's session start reuses the run the front door's applied: applying again would record a run naming
 * its own layer alone and an empty rollback over the front door's.
 */
static void one_session_applies_once_and_the_other_layer_reuses_its_run(void) {
    lay_out_two_layers("start-one-apply");
    record_references(TEST_HOST, "{\"run\":{\"scripted\":\"0.9.0\"},\"next\":{}}");
    catalog_answer front = start_layer_in(environment_json(), 1, TYPESCRIPT, NULL);
    expect_success(front, "the front door's session start");
    CHECK(is_false_at(front.tree, "reusedRecordedRun"));
    cJSON *libraries = parsed("{\"runtime\":\"0.1.0\"}");
    cJSON *environment = environment_json();
    runtime_hosts_start_request request = {environment, TEST_HOST, "fixture-one-host", "3.0.0", libraries, 1, 0,
                                           FIXTURE, NULL, 0};
    cJSON *refusal = NULL;
    cJSON *other = runtime_hosts_start(&request, &refusal);
    CHECK(other != NULL && refusal == NULL);
    CHECK(cJSON_IsTrue(value_at(other, "reusedRecordedRun")));
    check_text(text_at(value_at(other, "plan/run"), "typescript-host"), "2.0.0", "the front door's layer item");
    check_text(text_at(value_at(other, "plan/run"), "fixture-one-host"), "3.0.0", "its own layer item");
    expect_member_json(other, "plan/plugins", "{\"compiled\":\"1.0.0\"}", "its own layer's plugins");
    runtime_host_references recorded = runtime_read_host_references(state, TEST_HOST, &refusal);
    expect_json(recorded.rollback, "{\"scripted\":\"0.9.0\"}", "the front door's rollback kept");
    check_text(text_at(recorded.run, "typescript-host"), "2.0.0", "the front door's run kept");
    runtime_free_host_references(&recorded);
    runtime_hosts_start_undo(cJSON_GetObjectItemCaseSensitive(other, "plan"));
    cJSON_Delete(refusal);
    cJSON_Delete(other);
    cJSON_Delete(environment);
    cJSON_Delete(libraries);
    cJSON_Delete(front.tree);
    finish_base();
}

/** updates.check repairs what the references name, so the front door's apply names every other layer's item too. */
static void the_front_door_s_session_start_records_the_other_layer_s_item_at_its_hinted_version(void) {
    lay_out_two_layers("start-references-every-layer");
    write_hint("fixture-one-host", "{\"libraries\":{},\"host\":\"3.0.0\"}");
    catalog_answer front = start_layer_in(environment_json(), 1, TYPESCRIPT, NULL);
    expect_success(front, "the front door's session start");
    cJSON *refusal = NULL;
    runtime_host_references recorded = runtime_read_host_references(state, TEST_HOST, &refusal);
    check_text(text_at(recorded.run, "fixture-one-host"), "3.0.0", "the other layer's item in the references");
    check_text(text_at(recorded.run, LAYER), "2.0.0", "the front door's own layer item");
    runtime_free_host_references(&recorded);
    cJSON_Delete(front.tree);
    finish_base();
}

/** Each layer's plugins consume a capability only the other layer provides, so each layer's session start is refused. */
static void lay_out_two_split_layers(const char *label) {
    start_world(label);
    register_test_host("1.0.0");
    require_front_door("scripted-consumer");
    install_layered_plugin("scripted-consumer", TYPESCRIPT, "{\"provides\":[],\"consumes\":[\"x\"]}", NULL);
    install_layered_plugin("compiled-provider", FIXTURE, "{\"provides\":[\"x\"],\"consumes\":[]}", NULL);
    install_layered_plugin("compiled-consumer", FIXTURE, "{\"provides\":[],\"consumes\":[\"y\"]}", NULL);
    install_layered_plugin("scripted-provider", TYPESCRIPT, "{\"provides\":[\"y\"],\"consumes\":[]}", NULL);
    write_catalog();
    write_settings(application_home,
                   "{\"plugins\":{\"scripted-consumer\":{\"enabled\":true},\"compiled-provider\":{\"enabled\":true},"
                   "\"compiled-consumer\":{\"enabled\":true},\"scripted-provider\":{\"enabled\":true}}}");
}

static void expect_published_refusal(const char *identity, const char *part, const char *label) {
    char rest[256];
    snprintf(rest, sizeof rest, "processes/%s.ready.json", identity);
    char *path = runtime_joined(state, rest);
    cJSON *record = read_json_file(path);
    const char *refused = text_at(record, "refused");
    if (refused == NULL || strstr(refused, part) == NULL) {
        fprintf(stderr, "%s: expected %s's record to name %s, got %s\n", label, identity, part,
                refused == NULL ? "(none)" : refused);
        check_failures++;
    }
    cJSON_Delete(record);
    spisor_memory_release(path);
}

/** Each layer's refusal lands on its own record whichever is refused first, never over the other's. */
static void each_layer_publishes_its_refusal_to_its_own_record_in_either_order(void) {
    const char *orders[2][2] = {{TYPESCRIPT, FIXTURE}, {FIXTURE, TYPESCRIPT}};
    for (size_t order = 0; order < 2; order++) {
        lay_out_two_split_layers(order == 0 ? "start-refusals-front-first" : "start-refusals-other-first");
        for (size_t index = 0; index < 2; index++) {
            catalog_answer started = start_layer_in(environment_json(), 1, orders[order][index], NULL);
            CHECK(started.status == SPISOR_REFUSED);
            cJSON_Delete(started.tree);
        }
        expect_published_refusal(TEST_HOST, "scripted-consumer (typescript)", "the front door's own refusal");
        expect_published_refusal(TEST_HOST "." FIXTURE, "compiled-consumer (fixture-one)",
                                 "the other layer's own refusal");
        finish_base();
    }
}

#define PROVIDER_CAPABILITY "forebay.connector"
#define PROVIDER_CONTRACT "[{\"capability\":\"" PROVIDER_CAPABILITY "\",\"description\":\"provider_description\"}]"
#define FIXTURE_IDENTITY TEST_HOST "." FIXTURE

/** A library declaring `contracts`, a JSON array, which the boot hints of both layers name. */
static void load_contract_library_in_both_layers(const char *contracts) {
    char directory[1500];
    char declaration[1024];
    char hint[4096];
    snprintf(directory, sizeof directory, "%s/libraries/contract-library", scratch);
    snprintf(declaration, sizeof declaration, "{\"id\":\"contract-library\",\"version\":\"1.0.0\",\"contracts\":%s}",
             contracts);
    write_in(directory, "library.json", declaration);
    snprintf(hint, sizeof hint,
             "{\"libraries\":{\"contract-library\":{\"version\":\"1.0.0\",\"directory\":\"%s\",\"binary\":\"%s/c.dll\"}},"
             "\"host\":\"2.0.0\"}",
             directory, directory);
    write_hint(LAYER, hint);
    write_hint("fixture-one-host", hint);
}

/** The TypeScript front door consuming forebay.connector, which only a fixture-one plugin provides. */
static void lay_out_crossing_world(const char *label, const char *contracts) {
    start_world(label);
    register_test_host("1.0.0");
    require_front_door("consumer");
    install_layered_plugin("consumer", TYPESCRIPT, "{\"provides\":[],\"consumes\":[\"" PROVIDER_CAPABILITY "\"]}",
                           GREET_ACTION);
    install_layered_plugin("compiled-provider", FIXTURE,
                           "{\"provides\":[\"" PROVIDER_CAPABILITY "\"],\"consumes\":[]}", NULL);
    write_catalog();
    write_settings(application_home,
                   "{\"plugins\":{\"consumer\":{\"enabled\":true},\"compiled-provider\":{\"enabled\":true}}}");
    if (contracts != NULL) {
        load_contract_library_in_both_layers(contracts);
    }
}

/**
 * The session start of TEST_HOST's layer of language, called directly, since the plan's crossings are runtime's own
 * and never cross the hosts definition; its answer or NULL.
 */
static cJSON *start_session_part(const char *layer_id, const char *language, int in_process, int anchored,
                                 cJSON **refusal) {
    cJSON *libraries = parsed("{\"runtime\":\"0.1.0\"}");
    cJSON *environment = environment_json();
    runtime_hosts_start_request request = {environment, TEST_HOST, layer_id, "2.0.0", libraries, 1, in_process,
                                           language, NULL, anchored};
    cJSON *started = runtime_hosts_start(&request, refusal);
    cJSON_Delete(environment);
    cJSON_Delete(libraries);
    return started;
}

static cJSON *start_session_layer(const char *layer_id, const char *language, cJSON **refusal) {
    return start_session_part(layer_id, language, 0, 0, refusal);
}

static cJSON *start_fixture_layer(cJSON **refusal) {
    return start_session_layer("fixture-one-host", FIXTURE, refusal);
}

/** The front door's session start as a catalog answer, called directly as start_session_layer says. */
static catalog_answer start_front_door(void) {
    cJSON *refusal = NULL;
    cJSON *started = start_session_layer(LAYER, TYPESCRIPT, &refusal);
    catalog_answer answer = {started != NULL ? SPISOR_OK : refusal != NULL ? SPISOR_REFUSED : SPISOR_OUT_OF_MEMORY,
                             started != NULL ? started : refusal};
    if (started != NULL) {
        cJSON_Delete(refusal);
    }
    return answer;
}

static int is_lowercase_hex(const char *text, size_t length) {
    if (text == NULL || strlen(text) != length) {
        return 0;
    }
    for (const char *at = text; *at != 0; at++) {
        if (!((*at >= '0' && *at <= '9') || (*at >= 'a' && *at <= 'f'))) {
            return 0;
        }
    }
    return 1;
}

static const char *first_text(const cJSON *tree, const char *array_path, const char *member) {
    return text_at(cJSON_GetArrayItem(value_at(tree, array_path), 0), member);
}

static void the_front_door_imports_a_provider_of_another_layer_whose_contract_both_layers_load(void) {
    lay_out_crossing_world("start-crossing", PROVIDER_CONTRACT);
    catalog_answer front = start_front_door();
    expect_success(front, "the importing front door's session start");
    expect_member_json(front.tree, "plan/plugins", "{\"consumer\":\"1.0.0\"}", "the front door's own plugins");
    CHECK(cJSON_GetArraySize(value_at(front.tree, "plan/crossings/imports")) == 1);
    CHECK(cJSON_GetArraySize(value_at(front.tree, "plan/crossings/exports")) == 0);
    const char *endpoint = first_text(front.tree, "plan/crossings/imports", "endpoint");
    CHECK(endpoint != NULL && endpoint[0] != 0);
    check_text(first_text(front.tree, "plan/crossings/imports", "identity"), FIXTURE_IDENTITY,
               "the exporter's identity");
    const char *secret = text_at(value_at(front.tree, "plan/crossings"), "secret");
    CHECK(is_lowercase_hex(secret, 64));

    cJSON *refusal = NULL;
    cJSON *other = start_fixture_layer(&refusal);
    CHECK(other != NULL && refusal == NULL);
    CHECK(cJSON_GetArraySize(value_at(other, "plan/crossings/exports")) == 1);
    CHECK(cJSON_GetArraySize(value_at(other, "plan/crossings/imports")) == 0);
    expect_json(value_at(cJSON_GetArrayItem(value_at(other, "plan/crossings/exports"), 0), "capabilities"),
                "[\"" PROVIDER_CAPABILITY "\"]", "what the exporter serves");
    check_text(first_text(other, "plan/crossings/exports", "endpoint"), endpoint == NULL ? "" : endpoint,
               "the exporter listens where the importer connects");
    check_text(text_at(value_at(other, "plan/crossings"), "secret"), secret == NULL ? "" : secret,
               "one secret for the session");
    runtime_hosts_start_undo(cJSON_GetObjectItemCaseSensitive(other, "plan"));
    cJSON_Delete(refusal);
    cJSON_Delete(other);
    runtime_hosts_start_undo(value_at(front.tree, "plan"));
    cJSON_Delete(front.tree);
    finish_base();
}
/**
 * A consumer taking every implementation of a capability sees each layer's: a provider in its own language hides none
 * of another's.
 */
static void a_consumer_imports_another_layer_s_provider_beside_one_of_its_own_language(void) {
    lay_out_crossing_world("start-crossing-both", PROVIDER_CONTRACT);
    install_layered_plugin("scripted-provider", TYPESCRIPT,
                           "{\"provides\":[\"" PROVIDER_CAPABILITY "\"],\"consumes\":[]}", NULL);
    write_catalog();
    write_settings(application_home,
                   "{\"plugins\":{\"consumer\":{\"enabled\":true},\"compiled-provider\":{\"enabled\":true},"
                   "\"scripted-provider\":{\"enabled\":true}}}");
    catalog_answer front = start_front_door();
    expect_success(front, "the front door's session start");
    expect_member_json(front.tree, "plan/plugins", "{\"consumer\":\"1.0.0\",\"scripted-provider\":\"1.0.0\"}",
                       "its own provider beside the consumer");
    CHECK(cJSON_GetArraySize(value_at(front.tree, "plan/crossings/imports")) == 1);
    check_text(first_text(front.tree, "plan/crossings/imports", "identity"), FIXTURE_IDENTITY,
               "the other layer's provider imported too");
    cJSON *refusal = NULL;
    cJSON *other = start_fixture_layer(&refusal);
    CHECK(other != NULL && cJSON_GetArraySize(value_at(other, "plan/crossings/exports")) == 1);
    runtime_hosts_start_undo(cJSON_GetObjectItemCaseSensitive(other, "plan"));
    cJSON_Delete(refusal);
    cJSON_Delete(other);
    runtime_hosts_start_undo(value_at(front.tree, "plan"));
    cJSON_Delete(front.tree);
    finish_base();
}

static void expect_refusal_containing(const cJSON *refusal, const char *part, const char *label) {
    const char *message = text_at(refusal, "message");
    if (message == NULL || strstr(message, part) == NULL) {
        fprintf(stderr, "%s: expected a refusal naming \"%s\", got \"%s\"\n", label, part,
                message == NULL ? "(none)" : message);
        check_failures++;
    }
}

/** The front door's crossings as {endpoint, secret}, its start's plan undone so the session ends; freed. */
static cJSON *one_session_s_crossing(void) {
    catalog_answer front = start_front_door();
    expect_success(front, "a session start");
    cJSON *crossing = cJSON_CreateObject();
    cJSON_AddStringToObject(crossing, "endpoint", first_text(front.tree, "plan/crossings/imports", "endpoint") == NULL
                                                      ? ""
                                                      : first_text(front.tree, "plan/crossings/imports", "endpoint"));
    cJSON_AddStringToObject(crossing, "secret", text_at(value_at(front.tree, "plan/crossings"), "secret") == NULL
                                                    ? ""
                                                    : text_at(value_at(front.tree, "plan/crossings"), "secret"));
    runtime_hosts_start_undo(value_at(front.tree, "plan"));
    cJSON_Delete(front.tree);
    return crossing;
}

static void each_session_crosses_through_an_endpoint_and_a_secret_of_its_own(void) {
    lay_out_crossing_world("start-crossing-sessions", PROVIDER_CONTRACT);
    cJSON *first = one_session_s_crossing();
#if !defined(_WIN32)
    char lock[1600];
    snprintf(lock, sizeof lock, "%s.lock", text_at(first, "endpoint"));
    write_file(text_at(first, "endpoint"), "a socket the ended session's exporter left");
    write_file(lock, "its lock");
#endif
    cJSON *second = one_session_s_crossing();
#if !defined(_WIN32)
    CHECK(spisor_probe_file(text_at(first, "endpoint")) == SPISOR_FILE_MISSING);
    CHECK(spisor_probe_file(lock) == SPISOR_FILE_MISSING);
#endif
    CHECK(strcmp(text_at(first, "endpoint"), text_at(second, "endpoint")) != 0);
    CHECK(strcmp(text_at(first, "secret"), text_at(second, "secret")) != 0);
    cJSON *refusal = NULL;
    cJSON *late = start_fixture_layer(&refusal);
    CHECK(late != NULL);
    check_text(first_text(late, "plan/crossings/exports", "endpoint"), text_at(second, "endpoint"),
               "an exporter starting late listens where its session's front door connects");
    runtime_hosts_start_undo(cJSON_GetObjectItemCaseSensitive(late, "plan"));
    CHECK(refusal == NULL);
    cJSON_Delete(refusal);
    cJSON_Delete(late);
    cJSON_Delete(first);
    cJSON_Delete(second);
    finish_base();
}

#if !defined(_WIN32)
static int mode_of(const char *path) {
    struct stat found;
    return lstat(path, &found) == 0 ? (int)(found.st_mode & 0777) : -1;
}
#else
/** Expects one entry in the path's access list, granting it to its owner, whatever its parent folders grant others. */
static void expect_user_alone(const char *path) {
    PACL list = NULL;
    PSECURITY_DESCRIPTOR descriptor = NULL;
    ACCESS_ALLOWED_ACE *entry = NULL;
    TOKEN_USER *user = NULL;
    char held[256];
    DWORD length = 0;
    HANDLE token = NULL;
    CHECK(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) &&
          GetTokenInformation(token, TokenUser, held, sizeof held, &length));
    user = (TOKEN_USER *)held;
    CHECK(GetNamedSecurityInfoA(path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &list, NULL, &descriptor) ==
          ERROR_SUCCESS);
    CHECK(list != NULL && list->AceCount == 1 && GetAce(list, 0, (LPVOID *)&entry) &&
          entry->Header.AceType == ACCESS_ALLOWED_ACE_TYPE && EqualSid(&entry->SidStart, user->User.Sid));
    LocalFree(descriptor);
    CloseHandle(token);
}
#endif

static void the_session_s_wire_record_and_folder_are_the_user_s_alone(void) {
    lay_out_crossing_world("start-crossing-private", PROVIDER_CONTRACT);
    catalog_answer front = start_front_door();
    expect_success(front, "the front door's session start");
    char *folder = runtime_joined(state, "wire");
    char *record = runtime_joined(state, "wire/" TEST_HOST ".json");
    cJSON *recorded = read_json_file(record);
    check_text(text_at(recorded, "secret"), text_at(value_at(front.tree, "plan/crossings"), "secret"),
               "the secret recorded with the run");
#if !defined(_WIN32)
    CHECK(mode_of(folder) == 0700);
    CHECK(mode_of(record) == 0600);
#else
    expect_user_alone(folder);
    expect_user_alone(record);
    const char *endpoint = first_text(front.tree, "plan/crossings/imports", "endpoint");
    CHECK(endpoint != NULL && strncmp(endpoint, "\\\\.\\pipe\\spisor-", 16) == 0);
#endif
    cJSON_Delete(recorded);
    spisor_memory_release(record);
    spisor_memory_release(folder);
    runtime_hosts_start_undo(value_at(front.tree, "plan"));
    cJSON_Delete(front.tree);
    finish_base();
}

#define ENDPOINT_NAME "0123456789abcdef0123456789abcdef"
#define MACOS_LONGEST 103

#if defined(_WIN32)

static void a_socket_too_long_for_the_state_folder_goes_in_a_short_folder_of_the_user_s(void) {
    fputs("a_socket_too_long_for_the_state_folder_goes_in_a_short_folder_of_the_user_s: a pipe name has no such limit\n",
          stderr);
}

static void a_front_door_with_a_long_state_folder_starts(void) {
}

static void a_killed_session_s_socket_is_removed_by_the_next(void) {
}

#else

static cJSON *environment_naming(const char *runtime_folder, const char *temporary) {
    cJSON *environment = cJSON_CreateObject();
    if (runtime_folder != NULL) {
        cJSON_AddStringToObject(environment, "XDG_RUNTIME_DIR", runtime_folder);
    }
    cJSON_AddStringToObject(environment, "TMPDIR", temporary);
    return environment;
}

static char *endpoint_past(const char *runtime_folder, const char *temporary, cJSON **refusal) {
    char folder[256];
    snprintf(folder, sizeof folder, "/home/%0150d/state/wire", 0);
    cJSON *environment = environment_naming(runtime_folder, temporary);
    char *endpoint = runtime_new_endpoint_within(folder, environment, ENDPOINT_NAME, MACOS_LONGEST, refusal);
    cJSON_Delete(environment);
    return endpoint;
}

static void expect_endpoint_past(const char *runtime_folder, const char *temporary, const char *folder,
                                 const char *label) {
    char expected[256];
    cJSON *refusal = NULL;
    char *endpoint = endpoint_past(runtime_folder, temporary, &refusal);
    snprintf(expected, sizeof expected, "%s/0123456789abcdef.sock", folder);
    check_text(endpoint == NULL ? text_at(refusal, "message") : endpoint, expected, label);
    CHECK(mode_of(folder) == 0700);
    spisor_memory_release(endpoint);
    cJSON_Delete(refusal);
}

static void expect_no_endpoint_past(const char *temporary, const char *label) {
    cJSON *refusal = NULL;
    char *endpoint = endpoint_past(NULL, temporary, &refusal);
    CHECK(endpoint == NULL);
    expect_refusal_containing(refusal, "is not one only you can open", label);
    CHECK(text_at(refusal, "fix") != NULL && strstr(text_at(refusal, "fix"), "XDG_RUNTIME_DIR") != NULL);
    spisor_memory_release(endpoint);
    cJSON_Delete(refusal);
}

/** Nobody is to shorten a folder of theirs for a limit of the system's, macOS's here, the shortest. */
static void a_socket_too_long_for_the_state_folder_goes_in_a_short_folder_of_the_user_s(void) {
    char base[48];
    char runtime_folder[96];
    char own[96];
    char target[96];
    snprintf(base, sizeof base, "/tmp/spisor-test-%d", (int)current_process_id());
    CHECK(mkdir(base, 0700) == 0);
    snprintf(runtime_folder, sizeof runtime_folder, "%s/run", base);
    snprintf(own, sizeof own, "%s/run/spisor", base);
    CHECK(mkdir(runtime_folder, 0700) == 0);
    expect_endpoint_past(runtime_folder, base, own, "the user's runtime folder");
    CHECK(chmod(runtime_folder, 0755) == 0);
    snprintf(own, sizeof own, "%s/spisor-%lu", base, (unsigned long)geteuid());
    expect_endpoint_past(runtime_folder, base, own, "a runtime folder open to others is passed over");
    expect_endpoint_past(NULL, base, own, "the temporary folder again");
    CHECK(chmod(own, 0750) == 0);
    expect_no_endpoint_past(base, "a short folder others may enter");
    CHECK(rmdir(own) == 0);
    snprintf(target, sizeof target, "%s/target", base);
    CHECK(mkdir(target, 0700) == 0 && symlink(target, own) == 0);
    expect_no_endpoint_past(base, "a short folder that is a link");
    CHECK(runtime_remove_tree(base) == SPISOR_OK);
}

static void a_front_door_with_a_long_state_folder_starts(void) {
    lay_out_crossing_world("start-crossing-long", PROVIDER_CONTRACT);
    char longer[sizeof state + 128];
    snprintf(longer, sizeof longer, "%s/%0120d", state, 0);
    CHECK(strlen(longer) < sizeof state);
    memcpy(state, longer, strlen(longer) < sizeof state ? strlen(longer) + 1 : 0);
    register_test_host("1.0.0");
    require_front_door("consumer");
    catalog_answer front = start_front_door();
    expect_success(front, "a session start whose state folder is past the limit");
    const char *endpoint = first_text(front.tree, "plan/crossings/imports", "endpoint");
    CHECK(endpoint != NULL && strlen(endpoint) <= MACOS_LONGEST && strncmp(endpoint, state, strlen(state)) != 0);
    if (endpoint == NULL) {
        cJSON_Delete(front.tree);
        finish_base();
        return;
    }
    write_file(endpoint, "a socket the session's killed exporter left");
    char left[256];
    snprintf(left, sizeof left, "%s", endpoint);
    runtime_hosts_start_undo(value_at(front.tree, "plan"));
    cJSON_Delete(front.tree);
    cJSON_Delete(one_session_s_crossing());
    CHECK(spisor_probe_file(left) == SPISOR_FILE_MISSING);
    finish_base();
}

/** A killed front door leaves its run record behind too, so the record's being there says nothing of the session. */
static void a_killed_session_s_socket_is_removed_by_the_next(void) {
    lay_out_crossing_world("start-crossing-killed", PROVIDER_CONTRACT);
    catalog_answer front = start_front_door();
    char endpoint[2048];
    snprintf(endpoint, sizeof endpoint, "%s", first_text(front.tree, "plan/crossings/imports", "endpoint"));
    write_file(endpoint, "a socket of a killed exporter");
    write_file(text_at(value_at(front.tree, "plan"), "runRecord"),
               "{\"pid\":999999,\"aliveAt\":1000,\"checkMilliseconds\":5000,\"run\":{\"test-host\":\"1.0.0\"}}");
    cJSON_Delete(front.tree);
    cJSON_Delete(one_session_s_crossing());
    CHECK(spisor_probe_file(endpoint) == SPISOR_FILE_MISSING);
    finish_base();
}

#endif

/** Has this process run identity's layer as started planned it, a planned one so no socket has to stand. */
static void run_layer(const char *identity, const cJSON *started) {
    char *problem = NULL;
    char *path = runtime_holders_path(state, identity, ".json", &problem);
    double self = (double)current_process_id();
    runtime_holders_record record = {self, runtime_now_milliseconds(), 5000, &self, 1, NAN, NULL, runtime_clock_milliseconds()};
    runtime_processes_publication publication = {
        state, identity, self, NULL, NULL, NULL, 1, value_at(started, "plan/crossings/session"), NULL, 0, 0};
    cJSON *refusal = NULL;
    CHECK(runtime_write_holders(path, &record) == SPISOR_OK);
    CHECK(runtime_processes_ready(&publication, &refusal));
    cJSON_Delete(refusal);
    spisor_memory_release(path);
}

/** The endpoint a front door starting now connects to, its plan undone; freed. */
static char *imported_endpoint(void) {
    cJSON *crossing = one_session_s_crossing();
    char *endpoint = spisor_copy_text(text_at(crossing, "endpoint"));
    cJSON_Delete(crossing);
    return endpoint;
}

/** Finding 1: the exporter another window holds listens where it did, so a new front door has to connect there. */
static void a_front_door_starting_beside_a_living_exporter_joins_it(void) {
    lay_out_crossing_world("start-crossing-join", PROVIDER_CONTRACT);
    cJSON *refusal = NULL;
    catalog_answer first = start_front_door();
    cJSON *exporter = start_fixture_layer(&refusal);
    CHECK(exporter != NULL);
    run_layer(FIXTURE_IDENTITY, exporter);
    char *joined = imported_endpoint();
    check_text(joined, first_text(exporter, "plan/crossings/exports", "endpoint"), "where the living exporter listens");
    install_layered_plugin("second-provider", FIXTURE,
                           "{\"provides\":[\"" PROVIDER_CAPABILITY "\"],\"consumes\":[]}", NULL);
    write_catalog();
    write_settings(application_home,
                   "{\"plugins\":{\"consumer\":{\"enabled\":true},\"compiled-provider\":{\"enabled\":true},"
                   "\"second-provider\":{\"enabled\":true}}}");
    char *renamed = imported_endpoint();
    CHECK(strcmp(renamed, joined) != 0);
    spisor_memory_release(renamed);
    spisor_memory_release(joined);
    runtime_hosts_start_undo(cJSON_GetObjectItemCaseSensitive(exporter, "plan"));
    cJSON_Delete(exporter);
    runtime_hosts_start_undo(value_at(first.tree, "plan"));
    cJSON_Delete(first.tree);
    finish_base();
}

/** Installed while a window is open, so the front door that runs was started when no layer of its language was needed. */
static void a_layer_the_session_was_started_without_waits(void) {
    lay_out_crossing_world("start-crossing-late", PROVIDER_CONTRACT);
    cJSON *refusal = NULL;
    cJSON *late = start_fixture_layer(&refusal);
    CHECK(late == NULL && cJSON_IsTrue(value_at(refusal, "waits")));
    expect_refusal_containing(refusal, "compiled-provider", "the plugin that waits");
    char *path = runtime_joined(state, "processes/" FIXTURE_IDENTITY ".ready.json");
    cJSON *record = read_json_file(path);
    CHECK(cJSON_IsTrue(value_at(record, "waits")));
    spisor_memory_release(path);
    cJSON_Delete(record);
    cJSON_Delete(refusal);
    finish_base();
}

static void a_front_door_starts_without_a_layer_that_stays_away(void) {
    lay_out_crossing_world("start-crossing-away", PROVIDER_CONTRACT);
    runtime_session_place place = {state, TEST_HOST, TYPESCRIPT, NULL};
    cJSON *refusal = NULL;
    cJSON *wire = runtime_new_session_wire(&refusal);
    CHECK(runtime_set_layer_away(wire, FIXTURE, RUNTIME_ABSENT_GIVEN_UP, "it crashed too often"));
    CHECK(runtime_write_session_wire(&place, wire, &refusal));
    catalog_answer front = start_front_door();
    expect_success(front, "a front door without its provider's layer");
    CHECK(value_at(front.tree, "plan/crossings") == NULL);
    CHECK(runtime_forget_session_wire(&place, &refusal));
    CHECK(!exists_in(state, "wire/" TEST_HOST ".json"));
    runtime_hosts_start_undo(value_at(front.tree, "plan"));
    cJSON_Delete(front.tree);
    cJSON_Delete(wire);
    cJSON_Delete(refusal);
    finish_base();
}

/** Finding 3: before layers crossed, each consumer here used the provider beside it and the loader started. */
static void crossings_no_consumer_needs_never_make_layers_wait_for_each_other(void) {
    lay_out_two_split_layers("start-crossing-optional-cycle");
    install_layered_plugin("own-x", TYPESCRIPT, "{\"provides\":[\"x\"],\"consumes\":[]}", NULL);
    install_layered_plugin("own-y", FIXTURE, "{\"provides\":[\"y\"],\"consumes\":[]}", NULL);
    write_catalog();
    write_settings(application_home,
                   "{\"plugins\":{\"scripted-consumer\":{\"enabled\":true},\"compiled-provider\":{\"enabled\":true},"
                   "\"compiled-consumer\":{\"enabled\":true},\"scripted-provider\":{\"enabled\":true},"
                   "\"own-x\":{\"enabled\":true},\"own-y\":{\"enabled\":true}}}");
    load_contract_library_in_both_layers("[{\"capability\":\"x\",\"description\":\"d\"},"
                                         "{\"capability\":\"y\",\"description\":\"d\"}]");
    catalog_answer front = start_front_door();
    expect_success(front, "a front door whose consumers have providers beside them");
    CHECK(value_at(front.tree, "plan/crossings") == NULL);
    CHECK(!exists_in(state, "wire/" TEST_HOST ".json"));
    runtime_hosts_start_undo(value_at(front.tree, "plan"));
    cJSON_Delete(front.tree);
    finish_base();
}

static cJSON *plugin_in(const char *language, const char *provided, const char *consumed, int count) {
    cJSON *plugin = cJSON_CreateObject();
    cJSON_AddStringToObject(plugin, "language", language);
    cJSON *provides = cJSON_AddArrayToObject(plugin, "provides");
    cJSON *consumes = cJSON_AddArrayToObject(plugin, "consumes");
    char name[32];
    for (int index = 0; index < count; index++) {
        if (provided != NULL) {
            snprintf(name, sizeof name, "%s%d", provided, index);
            cJSON_AddItemToArray(provides, cJSON_CreateString(name));
        }
        if (consumed != NULL) {
            snprintf(name, sizeof name, "%s%d", consumed, index);
            cJSON_AddItemToArray(consumes, cJSON_CreateString(name));
        }
    }
    return plugin;
}

#define MANY_CAPABILITIES 12

static void load_many_contracts(void) {
    char contracts[2048] = "[";
    for (int index = 0; index < 2 * MANY_CAPABILITIES; index++) {
        snprintf(contracts + strlen(contracts), sizeof contracts - strlen(contracts),
                 "%s{\"capability\":\"%s%d\",\"description\":\"d\"}", index == 0 ? "" : ",",
                 index % 2 == 0 ? "b" : "c", index / 2);
    }
    strcat(contracts, "]");
    load_contract_library_in_both_layers(contracts);
    char directory[1500];
    char hint[4096];
    snprintf(directory, sizeof directory, "%s/libraries/contract-library", scratch);
    snprintf(hint, sizeof hint,
             "{\"libraries\":{\"contract-library\":{\"version\":\"1.0.0\",\"directory\":\"%s\",\"binary\":\"%s/c.dll\"}},"
             "\"host\":\"2.0.0\"}",
             directory, directory);
    write_hint("third-host", hint);
}

/** Finding 7: every path between the two was walked, so five capabilities took ten seconds and six never ended. */
static void layers_importing_many_capabilities_of_each_other_are_refused_at_once(void) {
    lay_out_crossing_world("start-crossing-many", PROVIDER_CONTRACT);
    load_many_contracts();
    cJSON *described = cJSON_CreateObject();
    cJSON_AddItemToObject(described, "front", plugin_in(TYPESCRIPT, NULL, "b", 1));
    cJSON_AddItemToObject(described, "second", plugin_in(FIXTURE, "b", "c", MANY_CAPABILITIES));
    cJSON_AddItemToObject(described, "third", plugin_in("third", "c", "b", MANY_CAPABILITIES));
    runtime_crossing_session front = {described, TYPESCRIPT, cache, NULL};
    runtime_crossing_session second = {described, FIXTURE, cache, NULL};
    cJSON *refusal = NULL;
    double since = runtime_now_milliseconds();
    cJSON *planned = runtime_plan_crossings(&front, &refusal);
    CHECK(planned != NULL && refusal == NULL);
    CHECK(runtime_plan_crossings(&second, &refusal) == NULL);
    expect_refusal_containing(refusal, "imports from it in turn", "two layers that need each other");
    CHECK(runtime_now_milliseconds() - since < 5000);
    cJSON_Delete(refusal);
    cJSON_Delete(planned);
    cJSON_Delete(described);
    finish_base();
}

/** No layer loads a library whose hint names no binary, so a contract it alone publishes crosses nowhere. */
static void a_contract_of_a_library_no_layer_loads_is_not_published(void) {
    lay_out_crossing_world("start-crossing-unloaded", PROVIDER_CONTRACT);
    char hint[2048];
    snprintf(hint, sizeof hint,
             "{\"libraries\":{\"contract-library\":{\"version\":\"1.0.0\",\"directory\":\"%s/libraries/contract-library\"}},"
             "\"host\":\"2.0.0\"}",
             scratch);
    write_hint("fixture-one-host", hint);
    catalog_answer started = start_front_door();
    CHECK(started.status == SPISOR_REFUSED);
    expect_refusal_containing(started.tree, "publishes the contract of " PROVIDER_CAPABILITY, "an unloaded library");
    cJSON_Delete(started.tree);
    finish_base();
}

/** The definition's answer holds no crossings, so its caller would run the layer without the provider unknowingly. */
static void a_start_through_the_definition_that_has_to_cross_is_refused(void) {
    lay_out_crossing_world("start-crossing-definition", PROVIDER_CONTRACT);
    catalog_answer started = start_layer_in(environment_json(), 1, TYPESCRIPT, NULL);
    CHECK(started.status == SPISOR_REFUSED);
    expect_refusal_containing(started.tree, "which its answer does not carry", "a start through the definition");
    cJSON_Delete(started.tree);
    finish_base();
}

static void a_consumer_whose_provider_s_contract_no_library_of_both_layers_publishes_is_refused(void) {
    lay_out_crossing_world("start-split", NULL);
    catalog_answer started = start_front_door();
    CHECK(started.status == SPISOR_REFUSED);
    const char *message = text_at(started.tree, "message");
    CHECK(message != NULL && strstr(message, "consumer (typescript)") != NULL);
    CHECK(message != NULL && strstr(message, "compiled-provider (fixture-one)") != NULL);
    CHECK(message != NULL && strstr(message, "publishes the contract of " PROVIDER_CAPABILITY) != NULL);
    expect_fix(started,
               "load a library declaring " PROVIDER_CAPABILITY " among its contracts in both layers, enable a provider "
               "written in the consumer's language, or disable consumer",
               "the missing contract's fix");
    char *path = runtime_joined(state, "processes/" TEST_HOST ".ready.json");
    cJSON *record = read_json_file(path);
    check_text(text_at(record, "refused"), message, "the refusal published");
    cJSON_Delete(record);
    spisor_memory_release(path);
    cJSON_Delete(started.tree);
    finish_base();
}

static void layers_importing_from_each_other_are_refused(void) {
    lay_out_two_split_layers("start-crossing-cycle");
    load_contract_library_in_both_layers("[{\"capability\":\"x\",\"description\":\"x_description\"},"
                                         "{\"capability\":\"y\",\"description\":\"y_description\"}]");
    catalog_answer started = start_front_door();
    expect_refused_with(started,
                        "the typescript layer imports x from the fixture-one layer, which imports from it in turn",
                        "enable providers so the calls cross one way between the layers, or disable scripted-consumer",
                        "a cycle of imports");
    cJSON_Delete(started.tree);
    finish_base();
}

static void an_action_of_a_consumer_whose_provider_runs_in_another_layer_is_refused(void) {
    lay_out_crossing_world("start-crossing-action", PROVIDER_CONTRACT);
    catalog_answer started = start_layer_in(environment_json(), 0, TYPESCRIPT, "consumer");
    expect_refused_with(started, "a start that runs one layer alone carries no call between layers",
                        "enable a provider of " PROVIDER_CAPABILITY
                        " written in the consumer's language, or disable consumer",
                        "an action that would cross");
    cJSON_Delete(started.tree);
    finish_base();
}

/** Plum runs the front door's layer inside its own process, before anything formed a session for it to join. */
static void an_in_process_start_of_a_consumer_whose_provider_runs_in_another_layer_is_refused(void) {
    lay_out_crossing_world("start-crossing-in-process", PROVIDER_CONTRACT);
    cJSON *refusal = NULL;
    cJSON *started = started_in_process(&refusal);
    CHECK(started == NULL);
    expect_refusal_containing(refusal,
                              "no session of the loader's layers runs for the front door inside its application to "
                              "import from",
                              "an in-process start that would cross");
    check_text(text_at(refusal, "fix"),
               "enable a provider of " PROVIDER_CAPABILITY " written in the consumer's language, or disable consumer, "
               "or start the application again, whose entry forms the session",
               "the in-process fix");
    cJSON_Delete(refusal);
    cJSON_Delete(started);
    finish_base();
}

/** The anchor of TEST_HOST's front door, its session formed; answered with the exporter's start beside it. */
static cJSON *form_session_around_an_anchor(cJSON **exporter) {
    cJSON *refusal = NULL;
    cJSON *anchor = start_session_part(LAYER, TYPESCRIPT, 0, 1, &refusal);
    CHECK(anchor != NULL);
    *exporter = start_fixture_layer(&refusal);
    CHECK(*exporter != NULL && refusal == NULL);
    cJSON_Delete(refusal);
    return anchor;
}

static void an_in_process_start_imports_from_the_session_formed_around_its_anchor(void) {
    lay_out_crossing_world("start-crossing-anchor", PROVIDER_CONTRACT);
    cJSON *refusal = NULL;
    cJSON *exporter = NULL;
    cJSON *anchor = form_session_around_an_anchor(&exporter);
    const char *endpoint = first_text(exporter, "plan/crossings/exports", "endpoint");
    check_text(first_text(anchor, "plan/crossings/imports", "endpoint"), endpoint, "where the anchor waits");
    cJSON *started = started_in_process(&refusal);
    CHECK(started != NULL && refusal == NULL);
    check_text(first_text(started, "plan/crossings/imports", "endpoint"), endpoint, "where the front door connects");
    CHECK(cJSON_GetArraySize(value_at(started, "plan/crossings/exports")) == 0);
    cJSON_Delete(refusal);
    cJSON_Delete(started);
    runtime_hosts_start_undo(cJSON_GetObjectItemCaseSensitive(exporter, "plan"));
    runtime_hosts_start_undo(cJSON_GetObjectItemCaseSensitive(anchor, "plan"));
    cJSON_Delete(exporter);
    cJSON_Delete(anchor);
    finish_base();
}

/** A provider that ended is started again beside the session, so its consumer goes on. */
static void an_in_process_start_goes_on_without_a_layer_that_is_away(void) {
    lay_out_crossing_world("start-crossing-in-process-away", PROVIDER_CONTRACT);
    runtime_session_place place = {state, TEST_HOST, TYPESCRIPT, NULL};
    cJSON *refusal = NULL;
    cJSON *exporter = NULL;
    cJSON *anchor = form_session_around_an_anchor(&exporter);
    int out_of_memory = 0;
    cJSON *wire = runtime_session_wire(&place, &out_of_memory);
    CHECK(runtime_set_layer_away(wire, FIXTURE, RUNTIME_ABSENT_GIVEN_UP, "it crashed too often"));
    CHECK(runtime_write_session_wire(&place, wire, &refusal));
    cJSON *started = started_in_process(&refusal);
    CHECK(started != NULL && refusal == NULL);
    CHECK(value_at(started, "plan/crossings") == NULL);
    cJSON_Delete(refusal);
    cJSON_Delete(started);
    cJSON_Delete(wire);
    runtime_hosts_start_undo(cJSON_GetObjectItemCaseSensitive(exporter, "plan"));
    runtime_hosts_start_undo(cJSON_GetObjectItemCaseSensitive(anchor, "plan"));
    cJSON_Delete(exporter);
    cJSON_Delete(anchor);
    finish_base();
}

/** What a loader says of itself whose front door, the layer of the plugin `front_door`, runs inside its application. */
#define SERVES_INSIDE(front_door) "{\"frontDoor\":\"" front_door "\",\"servesInside\":true}"

/** `provided`'s capability is provided inside the application alone, or, with a second provider, beside it too. */
static void lay_out_provider_inside(const char *label, int provided_beside) {
    start_world(label);
    register_test_host("1.0.0");
    register_facts(SERVES_INSIDE("inner-provider"));
    install_layered_plugin("inner-provider", TYPESCRIPT,
                           "{\"provides\":[\"" PROVIDER_CAPABILITY "\"],\"consumes\":[]}", NULL);
    install_layered_plugin("outer-consumer", FIXTURE,
                           "{\"provides\":[],\"consumes\":[\"" PROVIDER_CAPABILITY "\"]}", NULL);
    if (provided_beside) {
        install_layered_plugin("outer-provider", FIXTURE,
                               "{\"provides\":[\"" PROVIDER_CAPABILITY "\"],\"consumes\":[]}", NULL);
    }
    write_catalog();
    write_settings(application_home,
                   provided_beside ? "{\"plugins\":{\"inner-provider\":{\"enabled\":true},\"outer-consumer\":{"
                                     "\"enabled\":true},\"outer-provider\":{\"enabled\":true}}}"
                                   : "{\"plugins\":{\"inner-provider\":{\"enabled\":true},\"outer-consumer\":{"
                                     "\"enabled\":true}}}");
    load_contract_library_in_both_layers(PROVIDER_CONTRACT);
}

/** The other layers of the session go on, so its anchor starts, and the layer alone says why it is left out. */
static void a_layer_that_needs_a_plugin_inside_the_application_is_left_out_naming_both(void) {
    cJSON *refusal = NULL;
    lay_out_provider_inside("start-crossing-inside", 0);
    cJSON *anchor = start_session_part(LAYER, TYPESCRIPT, 0, 1, &refusal);
    CHECK(anchor != NULL && refusal == NULL && value_at(anchor, "plan/crossings") == NULL);
    cJSON *consumer = start_fixture_layer(&refusal);
    CHECK(consumer == NULL);
    expect_refusal_containing(refusal,
                              "outer-consumer (fixture-one) consumes " PROVIDER_CAPABILITY
                              ", which only inner-provider (typescript) provides, and that runs inside the application",
                              "a consumer of a plugin inside the application");
    check_text(text_at(refusal, "fix"),
               "enable a provider of " PROVIDER_CAPABILITY
               " written in another language than typescript, or disable outer-consumer",
               "its fix");
    char *path = runtime_joined(state, "processes/" FIXTURE_IDENTITY ".ready.json");
    cJSON *record = read_json_file(path);
    CHECK(cJSON_IsTrue(value_at(record, "waits")) && cJSON_IsTrue(value_at(record, "stays")));
    spisor_memory_release(path);
    cJSON_Delete(record);
    cJSON_Delete(refusal);
    cJSON_Delete(consumer);
    runtime_hosts_start_undo(cJSON_GetObjectItemCaseSensitive(anchor, "plan"));
    cJSON_Delete(anchor);
    finish_base();
}

/** A provider that needs a plugin inside is left out, so the anchor waits for no layer of its. */
static void a_provider_that_needs_a_plugin_inside_the_application_is_waited_for_by_none(void) {
    cJSON *refusal = NULL;
    lay_out_crossing_world("start-crossing-inside-provider", PROVIDER_CONTRACT);
    register_facts(SERVES_INSIDE("consumer"));
    install_layered_plugin("inner", TYPESCRIPT, "{\"provides\":[\"inner.capability\"],\"consumes\":[]}", NULL);
    install_layered_plugin("compiled-provider", FIXTURE,
                           "{\"provides\":[\"" PROVIDER_CAPABILITY "\"],\"consumes\":[\"inner.capability\"]}", NULL);
    write_catalog();
    write_settings(application_home,
                   "{\"plugins\":{\"consumer\":{\"enabled\":true},\"compiled-provider\":{\"enabled\":true},"
                   "\"inner\":{\"enabled\":true}}}");
    cJSON *anchor = start_session_part(LAYER, TYPESCRIPT, 0, 1, &refusal);
    CHECK(anchor != NULL && refusal == NULL && value_at(anchor, "plan/crossings") == NULL);
    runtime_hosts_start_undo(cJSON_GetObjectItemCaseSensitive(anchor, "plan"));
    cJSON_Delete(anchor);
    cJSON_Delete(refusal);
    finish_base();
}

static void a_front_door_inside_its_application_serves_no_other_layer(void) {
    cJSON *refusal = NULL;
    lay_out_provider_inside("start-crossing-inside-and-beside", 1);
    cJSON *anchor = start_session_part(LAYER, TYPESCRIPT, 0, 1, &refusal);
    CHECK(anchor != NULL && value_at(anchor, "plan/crossings") == NULL);
    cJSON *consumer = start_fixture_layer(&refusal);
    CHECK(consumer != NULL && value_at(consumer, "plan/crossings") == NULL);
    cJSON *started = started_in_process(&refusal);
    CHECK(started != NULL && value_at(started, "plan/crossings") == NULL);
    CHECK(refusal == NULL);
    cJSON_Delete(started);
    runtime_hosts_start_undo(cJSON_GetObjectItemCaseSensitive(consumer, "plan"));
    runtime_hosts_start_undo(cJSON_GetObjectItemCaseSensitive(anchor, "plan"));
    cJSON_Delete(consumer);
    cJSON_Delete(anchor);
    cJSON_Delete(refusal);
    finish_base();
}

int main(void) {
    an_in_process_start_imports_from_the_session_formed_around_its_anchor();
    an_in_process_start_goes_on_without_a_layer_that_is_away();
    a_layer_that_needs_a_plugin_inside_the_application_is_left_out_naming_both();
    a_provider_that_needs_a_plugin_inside_the_application_is_waited_for_by_none();
    a_front_door_inside_its_application_serves_no_other_layer();
    one_session_applies_once_and_the_other_layer_reuses_its_run();
    the_front_door_s_session_start_records_the_other_layer_s_item_at_its_hinted_version();
    each_layer_publishes_its_refusal_to_its_own_record_in_either_order();
    only_the_front_door_layer_checks_for_updates();
    an_action_of_a_plugin_in_the_other_layer_is_refused_naming_its_layer();
    a_run_identity_may_carry_its_layer_after_a_dot();
    each_layer_plans_only_the_plugins_of_its_language();
    a_front_door_the_loader_does_not_require_is_in_no_session_of_it();
    a_front_door_two_loaders_require_runs_in_both();
    a_front_door_no_loader_requires_runs_nowhere();
    the_front_door_imports_a_provider_of_another_layer_whose_contract_both_layers_load();
    each_session_crosses_through_an_endpoint_and_a_secret_of_its_own();
    a_consumer_imports_another_layer_s_provider_beside_one_of_its_own_language();
    the_session_s_wire_record_and_folder_are_the_user_s_alone();
    a_socket_too_long_for_the_state_folder_goes_in_a_short_folder_of_the_user_s();
    a_front_door_with_a_long_state_folder_starts();
    a_killed_session_s_socket_is_removed_by_the_next();
    a_front_door_starting_beside_a_living_exporter_joins_it();
    a_layer_the_session_was_started_without_waits();
    a_front_door_starts_without_a_layer_that_stays_away();
    crossings_no_consumer_needs_never_make_layers_wait_for_each_other();
    layers_importing_many_capabilities_of_each_other_are_refused_at_once();
    a_contract_of_a_library_no_layer_loads_is_not_published();
    a_start_through_the_definition_that_has_to_cross_is_refused();
    a_consumer_whose_provider_s_contract_no_library_of_both_layers_publishes_is_refused();
    layers_importing_from_each_other_are_refused();
    an_action_of_a_consumer_whose_provider_runs_in_another_layer_is_refused();
    an_in_process_start_of_a_consumer_whose_provider_runs_in_another_layer_is_refused();
    an_unknown_layer_language_is_malformed();
    a_start_no_language_can_hold_the_front_door_of_is_refused();
    a_start_whose_first_required_plugin_no_catalog_lists_is_refused();
    an_in_process_start_of_a_loader_whose_required_plugin_is_disabled_is_refused();
    a_start_whose_settings_cannot_be_read_says_so();
    a_start_while_settings_are_mended_runs_its_plugin_or_is_refused("start-while-mended", "application");
    a_start_while_settings_are_mended_runs_its_plugin_or_is_refused("start-while-sources-mended", "ecosystem");
    a_start_that_would_miss_what_an_unreadable_file_sets_names_it();
    a_damaged_registration_never_reads_settings_of_the_current_folder();
    required_plugins_are_not_looked_for_in_settings_of_the_current_folder();
    a_start_that_would_run_without_a_required_plugin_is_refused();
    an_in_process_start_of_a_loader_whose_required_plugin_is_enabled_starts();
    a_serve_session_start_of_a_loader_whose_required_plugin_is_disabled_is_refused();
    an_action_start_of_a_loader_whose_required_plugin_is_disabled_is_not_gated();
    an_action_start_plans_the_actions_plugin_without_a_serve_only_plugin_beside_it();
    an_action_start_of_a_consumer_plans_its_provider_too();
    an_action_of_a_plugin_installed_beside_an_open_window_is_planned_from_what_is_installed();
    an_action_of_a_plugin_the_open_window_runs_keeps_its_version();
    an_action_of_an_installed_consumer_plans_its_provider_beside_an_open_window();
    an_action_of_a_disabled_or_missing_plugin_is_not_planned_beside_an_open_window();
    a_start_that_is_no_action_leaves_out_what_was_installed_since();
    an_action_start_plans_the_providers_of_its_providers();
    an_action_start_plans_the_route_plugins_of_its_layer_too();
    the_layer_without_the_front_door_runs_under_its_own_identity();
    a_non_session_start_answers_no_timers();
    a_start_writes_no_hint_for_the_registered_host();
    the_identity_version_is_the_one_the_plan_runs();
    a_second_in_process_start_reuses_the_live_run_beside_a_newer_set();
    a_refused_session_start_publishes_its_refusal();
    a_refused_non_session_start_publishes_nothing();
    a_session_start_applies_updates();
    a_start_answers_the_path_entries_place_its_environment_names();
    a_non_session_start_reuses_a_live_recorded_run();
    a_non_session_start_plans_afresh_when_the_recorded_run_is_dead();
    a_start_beside_the_host_s_own_program_alone_runs_what_is_in_use();
    a_start_beside_the_host_s_program_and_a_session_keeps_to_the_session();
    actions_record_nothing_for_the_next_session(1);
    actions_record_nothing_for_the_next_session(3);
    an_action_of_a_newer_plugin_leaves_the_set_in_use();
    an_action_after_a_rollback_runs_what_was_gone_back_to();
    an_action_beside_a_running_one_runs_what_is_installed();
    an_action_beside_a_session_and_an_action_keeps_to_the_session();
    an_action_started_beside_a_session_is_none_once_that_ended();
    an_action_starts_while_the_references_cannot_be_written();
    a_sweep_keeps_what_an_action_runs();
    only_what_may_be_a_session_keeps_a_start_to_its_versions();
    a_session_start_beside_the_host_s_program_alone_applies();
    a_live_recorded_run_with_a_version_that_is_no_text_is_refused_as_unreadable();
    the_running_map_names_the_host_the_layer_and_every_library();
    an_unregistered_host_is_refused_with_the_reinstall_fix();
    a_registration_without_a_version_is_refused();
    a_layer_of_a_native_host_starts_only_once_that_is_registered_at_the_version_in_use();
    the_settings_come_from_the_registrations_home();
    no_color_counts_only_when_set_and_not_empty();
    the_timers_are_the_runtimes_own();
    no_color_ignores_case_on_windows();
    a_no_color_that_is_no_text_is_refused_as_no_usable_environment();
    a_recorded_plugin_differing_only_in_case_from_a_running_id_is_kept();
    a_live_run_naming_the_host_in_another_case_does_not_keep_its_recorded_run();
    return check_summary("hosts_start_test");
}
