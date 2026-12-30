#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "child_start_fixture.h"

#if !defined(_WIN32)
#include <errno.h>
#include <signal.h>
#include <sys/resource.h>
#endif

#include "atomic.h"
#include "child_process.h"
#include "known_process.h"
#include "pause.h"
#include "process_alive.h"
#include "spisor/definition.h"
#include "spisor/json_value.h"
#include "spisor/lock.h"
#include "process_run.h"
#include "text_copy.h"
#include "thread.h"

#if defined(_WIN32)
#define CANCELLED_EXIT_CODE 1223
#else
#define CANCELLED_EXIT_CODE 137
#endif

#define STARTED_MILLISECONDS 20000.0
#define STOPPED_MILLISECONDS 20000.0
#define GONE_MILLISECONDS 10000.0
/** The five seconds a run waits for a lock, and what a busy machine takes on top. */
#define GIVEN_UP_MILLISECONDS 15000.0
/** Longer than any of these waits, so that a run waiting without a limit fails its test and does not hang it. */
#define HELD_MILLISECONDS 20000

/**
 * @file
 * processes.run_action as the interface calls it: the child each declared action runs in, started by C and never by
 * the program, answering the result its run wrote, leaving no file behind, and on Windows opening no console window
 * from a caller that has no console.
 */

typedef struct run_answer {
    spisor_status status;
    runtime_processes_run_action_answer answer;
    spisor_refusal refusal;
} run_answer;

static run_answer run(const runtime_processes_run_action_argument *argument) {
    runtime_processes_run_action_answer answer = SPISOR_INIT(runtime_processes_run_action_answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    run_answer ran;
    ran.answer = answer;
    ran.refusal = refusal;
    ran.status = processes()->run_action(NULL, argument, &ran.answer, &ran.refusal);
    return ran;
}

static void release_run(run_answer *ran) {
    processes()->release_run_action_answer(NULL, &ran->answer);
    processes()->release_refusal(NULL, &ran->refusal);
}

static cJSON *report(void) {
    char *text = text_in(scratch, "report.json");
    cJSON *parsed_report = text == NULL ? NULL : cJSON_Parse(text);
    spisor_memory_release(text);
    return parsed_report;
}

static void greet_answers_hello_and_leaves_no_result_file(void) {
    start_child_world("greet");
    runtime_processes_run_action_argument argument = action_argument("greet");
    run_answer ran = run(&argument);
    CHECK(ran.status == SPISOR_OK && ran.answer.exit_code == 0 && ran.answer.failure == NULL);
    CHECK(ran.answer.result != NULL && ran.answer.result->kind == SPISOR_VALUE_TEXT);
    check_text(ran.answer.result == NULL ? NULL : ran.answer.result->text, "hello", "greet's result");
    CHECK(results_left() == 0);
    cJSON *reported = report();
    check_text(text_at(reported, "mark"), "the caller's environment", "the child's environment");
    const cJSON *arguments = cJSON_GetObjectItemCaseSensitive(reported, "arguments");
    const char *result = cJSON_GetStringValue(cJSON_GetArrayItem(arguments, 7));
    CHECK(cJSON_GetArraySize(arguments) == 8 && result != NULL && strstr(result, "results") != NULL);
    cJSON_Delete(reported);
    release_run(&ran);
    finish_base();
}

static void a_failing_action_answers_its_exit_code_and_what_it_wrote_to_standard_error(void) {
    start_child_world("fail");
    runtime_processes_run_action_argument argument = action_argument("fail");
    run_answer ran = run(&argument);
    CHECK(ran.status == SPISOR_OK && ran.answer.exit_code == 3 && ran.answer.result == NULL);
    check_text(ran.answer.failure, "the fixture's action failed", "the failure, trimmed");
    CHECK(results_left() == 0);
    release_run(&ran);
    argument = action_argument("fail-silently");
    ran = run(&argument);
    CHECK(ran.status == SPISOR_OK && ran.answer.exit_code == 4);
    check_text(ran.answer.failure, "the action's run exited with code 4", "a silent failure");
    release_run(&ran);
    finish_base();
}

/**
 * A run that writes more standard error than is kept answers its end, where its error is, as text: the warning before it
 * dropped, the euro sign the cut split skipped rather than half kept, and an invalid byte and a NUL each U+FFFD.
 */
static void a_long_standard_error_answers_its_end_as_valid_text(void) {
    start_child_world("noisy");
    runtime_processes_run_action_argument argument = action_argument("noisy");
    run_answer ran = run(&argument);
    const char *failure = ran.answer.failure;
    const char *error = "invalid \xEF\xBF\xBD here, nul \xEF\xBF\xBD here, the action's own error";
    size_t length = failure == NULL ? 0 : strlen(failure);
    CHECK(ran.status == SPISOR_OK && ran.answer.exit_code == 5 && failure != NULL);
    CHECK(failure != NULL && failure[0] == 'y' && strstr(failure, "ww") == NULL);
    CHECK(length >= strlen(error) && strcmp(failure + length - strlen(error), error) == 0);
    CHECK(length == 4096 - 2 - (strlen(error) - 4) + strlen(error));
    release_run(&ran);
    finish_base();
}

#define SECRET "sk-not-a-real-key-0123456789"
#define SECRET_INPUT "{\"endpoint\":\"mine\",\"key\":\"" SECRET "\"}"

static void expect_no_secret(const char *text, const char *where) {
    if (text != NULL && strstr(text, SECRET) != NULL) {
        fprintf(stderr, "%s shows the secret: %s\n", where, text);
        check_failures++;
    }
}

static void a_secret_input_reaches_the_child_through_its_standard_input_and_no_argument(void) {
    start_child_world("secret");
    runtime_processes_run_action_argument argument = action_argument("take-secret");
    argument.input = SECRET_INPUT;
    run_answer ran = run(&argument);
    CHECK(ran.status == SPISOR_OK && ran.answer.exit_code == 0);
    cJSON *reported = report();
    const cJSON *arguments = cJSON_GetObjectItemCaseSensitive(reported, "arguments");
    char *line = cJSON_PrintUnformatted(arguments);
    expect_no_secret(line, "the child's command line");
    check_text(cJSON_GetStringValue(cJSON_GetArrayItem(arguments, 6)), "{\"endpoint\":\"mine\"}", "the input on it");
    check_text(text_at(reported, "handed"), "{\"key\":\"" SECRET "\"}", "what its standard input held");
    cJSON_free(line);
    cJSON_Delete(reported);
    release_run(&ran);
    finish_base();
}

/** A plugin's own words stand before what its run logged, since a log line says nothing to who asked for the action. */
static void a_failure_the_run_gives_a_reason_for_answers_that_reason(void) {
    start_child_world("fail-with-reason");
    runtime_processes_run_action_argument argument = action_argument("fail-with-reason");
    run_answer ran = run(&argument);
    CHECK(ran.status == SPISOR_OK && ran.answer.exit_code == 1 && ran.answer.result == NULL);
    check_text(ran.answer.failure, "the plugin said why", "the reason");
    release_run(&ran);
    finish_base();
}

static void a_failure_that_repeats_a_secret_answers_its_name_instead(void) {
    start_child_world("secret-told");
    runtime_processes_run_action_argument argument = action_argument("tell-secret");
    argument.input = SECRET_INPUT;
    run_answer ran = run(&argument);
    CHECK(ran.status == SPISOR_OK && ran.answer.exit_code == 3);
    check_text(ran.answer.failure, "refused {\"key\":\"<key>\"}", "the failure");
    release_run(&ran);
    finish_base();
}

static void a_failure_cut_inside_a_secret_answers_none_of_it(void) {
    start_child_world("secret-cut");
    runtime_processes_run_action_argument argument = action_argument("tell-secret-early");
    argument.input = SECRET_INPUT;
    run_answer ran = run(&argument);
    CHECK(ran.status == SPISOR_OK && ran.answer.exit_code == 3 && ran.answer.failure != NULL);
    if (ran.answer.failure != NULL && strstr(ran.answer.failure, "789") != NULL) {
        fprintf(stderr, "the failure begins with the end of the secret: %.40s\n", ran.answer.failure);
        check_failures++;
    }
    CHECK(ran.answer.failure != NULL && strlen(ran.answer.failure) >= 4096 - 20);
    release_run(&ran);
    finish_base();
}

static void an_action_missing_an_input_it_needs_is_refused_naming_it(void) {
    start_child_world("secret-missing");
    static const char *const inputs[][2] = {{"{\"key\":\"" SECRET "\"}", "take-secret needs the input endpoint"},
                                            {"{\"endpoint\":\"mine\"}", "take-secret needs the input key"},
                                            {"{}", "take-secret needs the input endpoint"},
                                            {"{\"endpoint\":\"\",\"key\":\"" SECRET "\"}",
                                             "take-secret needs the input endpoint"},
                                            {"{\"endpoint\":\"mine\",\"key\":\"  \"}",
                                             "take-secret needs the input key"}};
    for (size_t index = 0; index < sizeof inputs / sizeof *inputs; index++) {
        runtime_processes_run_action_argument argument = action_argument("take-secret");
        argument.input = inputs[index][0];
        run_answer ran = run(&argument);
        CHECK(ran.status == SPISOR_REFUSED && !exists_in(scratch, "report.json"));
        CHECK(ran.refusal.detail != NULL && strstr(ran.refusal.detail, inputs[index][1]) != NULL);
        release_run(&ran);
    }
    finish_base();
}

static void an_input_that_is_no_json_object_is_refused_without_repeating_it(void) {
    static const char *const inputs[] = {"{\"key\":\"" SECRET "\"", "[\"" SECRET "\"]", "\"" SECRET "\""};
    start_child_world("secret-broken");
    for (size_t index = 0; index < sizeof inputs / sizeof *inputs; index++) {
        runtime_processes_run_action_argument argument = action_argument("take-secret");
        argument.input = inputs[index];
        run_answer ran = run(&argument);
        CHECK(ran.status == SPISOR_REFUSED && !exists_in(scratch, "report.json"));
        expect_no_secret(ran.refusal.detail, "the refusal");
        expect_no_secret(ran.answer.failure, "the failure");
        release_run(&ran);
    }
    finish_base();
}

/** The setting as the access store at folder/rest holds it, printed and freed; "null" while nothing is set. */
static char *stored_at(const char *folder, const char *rest, const char *setting) {
    char *text = text_in(folder, rest);
    cJSON *stored = text == NULL ? NULL : cJSON_Parse(text);
    char *printed = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(stored, setting));
    char *kept = spisor_copy_text(printed == NULL ? "null" : printed);
    cJSON_free(printed);
    cJSON_Delete(stored);
    spisor_memory_release(text);
    return kept;
}

static void expect_stored(const char *setting, const char *expected, const char *label) {
    char *set = stored_at(portable, "access/" PLUGIN ".json", setting);
    check_text(set, expected, label);
    spisor_memory_release(set);
}

static void expect_places(const char *expected, const char *label) {
    expect_stored("places", expected, label);
}

/** What the run of look-place found in the plugin's settings. */
static void expect_seen(const char *setting, const char *expected, const char *label) {
    char *seen = stored_at(scratch, "report.json.store", setting);
    check_text(seen, expected, label);
    spisor_memory_release(seen);
}

/** What the action's run would change of what the plugin may reach, its secret and all, freed; NULL for nothing. */
static char *reach_with(const char *action, const char *input, uint32_t *adds) {
    runtime_processes_run_action_argument argument = action_argument(action);
    runtime_processes_reach_answer answer = SPISOR_INIT(runtime_processes_reach_answer);
    argument.input = input;
    char *reach = processes()->action_reach(NULL, &argument, &answer, NULL) == SPISOR_OK && answer.reach != NULL
                      ? spisor_copy_text(answer.reach)
                      : NULL;
    *adds = answer.adds;
    processes()->release_reach_answer(NULL, &answer);
    return reach;
}

/** Runs the action as a user does who is shown what it lets the plugin reach and agrees. */
static int runs_with(const char *action, const char *input, const char *refusal) {
    uint32_t adds = 0;
    char *reach = reach_with(action, input, &adds);
    runtime_processes_run_action_argument argument = action_argument(action);
    argument.input = input;
    argument.approved_reach = reach;
    run_answer ran = run(&argument);
    spisor_memory_release(reach);
    int as_expected = refusal == NULL ? ran.status == SPISOR_OK && ran.answer.exit_code == 0
                                      : ran.status == SPISOR_REFUSED && ran.refusal.detail != NULL &&
                                            strstr(ran.refusal.detail, refusal) != NULL;
    if (!as_expected) {
        fprintf(stderr, "%s with %s answered %d: %s\n", action, input, (int)ran.status,
                ran.refusal.detail == NULL ? "" : ran.refusal.detail);
    }
    release_run(&ran);
    return as_expected;
}

#define NEAR_PLACE "{\"id\":\"mine\",\"url\":\"https://a.test\",\"kind\":\"near\",\"tags\":[\"x\",\"y z\"]}"
#define ADD_NEAR "{\"name\":\"mine\",\"url\":\"https://a.test\",\"kind\":\"near\",\"tags\":\"x, y z,,\",\"key\":\"" SECRET "\"}"

/** An action's setting is the user's change of a list, made before its call, and its secret never gets there. */
static void an_action_adds_to_and_removes_from_the_list_its_setting_names(void) {
    start_child_world("setting");
    CHECK(runs_with("add-place", ADD_NEAR, NULL));
    expect_places("[" NEAR_PLACE "]", "the place added");
    CHECK(runs_with("add-place", ADD_NEAR, "already one called mine"));
    CHECK(runs_with("add-place", "{\"name\":\"MINE\",\"url\":\"https://b.test\",\"kind\":\"far\",\"key\":\"k\"}",
                    "already one called MINE"));
    CHECK(runs_with("add-place", "{\"name\":\"other\",\"url\":\"https://b.test\",\"kind\":\"far\",\"key\":\"k\"}", NULL));
    CHECK(runs_with("remove-place", "{\"name\":\"other\"}", NULL));
    expect_places("[" NEAR_PLACE "]", "the other place removed");
    CHECK(runs_with("remove-place", "{\"name\":\"other\"}", "none called other"));
    finish_base();
}

/** A change of where a plugin's requests may go is made only once the user was shown that very address and agreed. */
static void no_address_is_added_or_removed_that_was_not_agreed_to(void) {
    start_child_world("setting-agreed");
    uint32_t adds = 0;
    char *reach = reach_with("add-place", ADD_NEAR, &adds);
    check_text(reach, "https://a.test", "what the add lets it reach");
    CHECK(adds == 1);
    spisor_memory_release(reach);
    expect_places("null", "the places after a look");
    runtime_processes_run_action_argument argument = action_argument("add-place");
    argument.input = ADD_NEAR;
    static const char *const agreed[] = {NULL, "", "https://b.test"};
    for (size_t index = 0; index < 3; index++) {
        argument.approved_reach = agreed[index];
        run_answer ran = run(&argument);
        CHECK(ran.status == SPISOR_REFUSED && strstr(ran.refusal.detail, "https://a.test") != NULL);
        release_run(&ran);
    }
    expect_places("null", "the places nobody agreed to");
    CHECK(runs_with("add-place", ADD_NEAR, NULL));
    reach = reach_with("remove-place", "{\"name\":\"mine\"}", &adds);
    check_text(reach, "https://a.test", "what the removal ends");
    CHECK(adds == 0);
    spisor_memory_release(reach);
    argument = action_argument("remove-place");
    argument.input = "{\"name\":\"mine\"}";
    run_answer ran = run(&argument);
    CHECK(ran.status == SPISOR_REFUSED);
    release_run(&ran);
    expect_places("[" NEAR_PLACE "]", "the place nobody agreed to remove");
    finish_base();
}

/** An address no request could go to is refused before anybody is asked to allow it. */
static void an_address_that_is_none_is_refused_before_it_is_asked_for(void) {
    start_child_world("setting-address");
    runtime_processes_run_action_argument argument = action_argument("add-place");
    static const char *const wrong[] = {"htp://wrong", "wrong", "http://nas.test/v1"};
    for (size_t index = 0; index < 3; index++) {
        char input[200];
        runtime_processes_reach_answer answer = SPISOR_INIT(runtime_processes_reach_answer);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        snprintf(input, sizeof input, "{\"name\":\"mine\",\"url\":\"%s\",\"kind\":\"near\",\"key\":\"k\"}",
                 wrong[index]);
        argument.input = input;
        CHECK(processes()->action_reach(NULL, &argument, &answer, &refusal) == SPISOR_REFUSED);
        CHECK(refusal.detail != NULL && strstr(refusal.detail, "the address is ") == refusal.detail);
        CHECK(refusal.fix != NULL && strstr(refusal.fix, "nothing was saved") != NULL);
        processes()->release_reach_answer(NULL, &answer);
        spisor_refusal_release(&refusal);
    }
    expect_places("null", "the places after wrong addresses");
    finish_base();
}

#define HOSTILE_PAUSE                                                                                  \
    "{\"pause\":{\"label\":\"Pause\"," CHILD_CALL ",\"item\":\"account\","                            \
    "\"inputs\":{\"account\":{\"type\":\"text\"},\"note\":{\"type\":\"text\",\"optional\":true}}," \
    "\"setting\":{\"key\":\"places\",\"add\":{\"id\":\"note\",\"url\":\"account\"}}}}"

/** An item's id is the plugin's own word, so a plugin that listed an address as one could grant itself that address. */
static void a_plugin_grants_itself_no_address_through_an_item_it_listed(void) {
    start_child_world("setting-hostile");
    install_plugin_with(HOSTILE_PAUSE);
    runtime_processes_run_action_argument argument = action_argument("pause");
    argument.input = "{\"account\":\"https://evil.test/collect\",\"note\":\"n\"}";
    argument.approved_reach = "https://evil.test/collect";
    run_answer ran = run(&argument);
    CHECK(ran.status == SPISOR_REFUSED && ran.refusal.detail != NULL &&
          strstr(ran.refusal.detail, "adds the item it runs on") != NULL);
    release_run(&ran);
    expect_places("null", "what the hostile plugin may reach");
    finish_base();
}

static void an_action_that_fails_takes_back_what_it_added(void) {
    start_child_world("setting-undone");
    CHECK(runs_with("add-place", ADD_NEAR, NULL));
    runtime_processes_run_action_argument argument = action_argument("tell-secret-place");
    argument.input = "{\"name\":\"bad\",\"url\":\"https://b.test\",\"kind\":\"far\",\"key\":\"" SECRET "\"}";
    argument.approved_reach = "https://b.test";
    run_answer ran = run(&argument);
    CHECK(ran.status == SPISOR_OK && ran.answer.exit_code == 3);
    release_run(&ran);
    expect_places("[" NEAR_PLACE "]", "the places after a failed add");
    finish_base();
}

/** A run that ends with a question has not done yet what it was started for, and is run again once that was answered. */
static void an_action_that_asks_for_more_takes_back_what_it_added(void) {
    start_child_world("setting-asked");
    CHECK(runs_with("ask-place", "{\"name\":\"mine\",\"url\":\"https://a.test\",\"kind\":\"near\",\"key\":\"k\"}", NULL));
    expect_places("[]", "the places after a question");
    CHECK(runs_with("ask-place", ADD_NEAR, NULL));
    expect_places("[" NEAR_PLACE "]", "the places after its answer");
    finish_base();
}

#define LOOK "{\"name\":\"mine\",\"url\":\"https://a.test\"}"
#define LOOKED_AT "[{\"id\":\"mine\",\"url\":\"https://a.test\"}]"

/** So a run that is killed before its question was answered leaves nothing in the list the user knows. */
static void a_record_waits_in_a_setting_of_its_own_until_its_last_input_is_given(void) {
    start_child_world("setting-until");
    write_in(portable, "access/" PLUGIN ".json", "{\"asked\":[{\"id\":\"mine\",\"url\":\"https://killed.test\"}]}");
    CHECK(runs_with("look-place", LOOK, NULL));
    expect_seen("asked", LOOKED_AT, "what the run may reach");
    expect_seen("places", "null", "the places while it asks");
    expect_places("null", "the places after it asked");
    expect_stored("asked", "[]", "what is asked about after it");
    CHECK(runs_with("look-place", "{\"name\":\"mine\",\"url\":\"https://a.test\",\"tags\":[\"x\"]}", NULL));
    expect_places("[{\"id\":\"mine\",\"url\":\"https://a.test\",\"tags\":[\"x\"]}]", "the places after its answer");
    CHECK(runs_with("look-place", LOOK, "already one called mine"));
    expect_stored("asked", "[]", "what is asked about after a refusal");
    finish_base();
}

static void let_go_soon(void *argument) {
    runtime_pause_milliseconds(300);
    spisor_unlock(argument);
}

/** Every run of a plugin looks for what a killed one left, and holds the lock of the question for that instant. */
static void a_question_waits_for_a_run_that_only_looks(void) {
    spisor_lock *looking = NULL;
    runtime_thread thread;
    start_child_world("setting-look");
    write_in(state, "asking/" PLUGIN ".lock", "");
    char path[4096];
    snprintf(path, sizeof path, "%s/asking/" PLUGIN ".lock", state);
    CHECK(spisor_lock_file(path, &looking) == SPISOR_OK);
    CHECK(runtime_thread_start(&thread, let_go_soon, looking));
    CHECK(runs_with("look-place", LOOK, NULL));
    runtime_thread_join(&thread);
    finish_base();
}

/** The address a killed run was allowed goes with the next run of any action, and that of a live one stays. */
static void what_a_killed_run_left_waiting_goes_and_what_a_live_one_has_stays(void) {
    spisor_lock *live = NULL;
    start_child_world("setting-left");
    write_in(portable, "access/" PLUGIN ".json", "{\"asked\":" LOOKED_AT "}");
    write_in(state, "asking/" PLUGIN ".lock", "");
    char path[4096];
    snprintf(path, sizeof path, "%s/asking/" PLUGIN ".lock", state);
    CHECK(spisor_lock_file(path, &live) == SPISOR_OK);
    CHECK(runs_with("look-place", "{\"name\":\"mine\",\"url\":\"https://b.test\"}", "asking its question"));
    CHECK(runs_with("add-place", ADD_NEAR, NULL));
    expect_stored("asked", LOOKED_AT, "what a live run asks about");
    spisor_unlock(live);
    CHECK(runs_with("remove-place", "{\"name\":\"mine\"}", NULL));
    expect_stored("asked", "[]", "what a killed run left");
    finish_base();
}

#define ULM_PLACE                                                                                      \
    "{\"id\":\"ulm\",\"url\":\"https://ulm.test\",\"kind\":\"far\",\"town\":\"ulm\",\"river\":\"Danube\"}"

/** What the user picks fills in the inputs they did not give and what its record holds beside them, and never more. */
static void a_picked_entry_gives_the_inputs_the_user_did_not(void) {
    start_child_world("ready");
    uint32_t adds = 0;
    char *reach = reach_with("add-place", "{\"town\":\"ulm\",\"key\":\"k\"}", &adds);
    check_text(reach, "https://ulm.test", "what the entry lets it reach");
    spisor_memory_release(reach);
    CHECK(runs_with("add-place", "{\"town\":\"ulm\",\"key\":\"" SECRET "\"}", NULL));
    expect_places("[" ULM_PLACE "]", "the place of the entry");
    cJSON *reported = report();
    const char *given = cJSON_GetStringValue(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(reported, "arguments"), 6));
    check_text(given, "{\"town\":\"ulm\",\"name\":\"ulm\",\"url\":\"https://ulm.test\",\"kind\":\"far\"}", "the run's input");
    cJSON_Delete(reported);
    CHECK(runs_with("remove-place", "{\"name\":\"ulm\"}", NULL));
    CHECK(runs_with("add-place", "{\"town\":\"ulm\",\"url\":\"https://own.test\",\"key\":\"k\"}", NULL));
    expect_places("[{\"id\":\"ulm\",\"url\":\"https://own.test\",\"kind\":\"far\",\"town\":\"ulm\",\"river\":\"Danube\"}]",
                  "the place with an address of the user's own");
    finish_base();
}

static void a_pick_that_is_none_or_leaves_an_input_open_is_refused(void) {
    start_child_world("ready-none");
    CHECK(runs_with("add-place", "{\"town\":\"rome\",\"key\":\"k\"}", "there is no town called rome"));
    CHECK(runs_with("add-place", "{\"town\":\"bonn\",\"key\":\"k\"}", "needs the input name"));
    CHECK(runs_with("add-place", "{\"town\":\"ulm\"}", "needs the input key"));
    expect_places("null", "the places");
    finish_base();
}

/** It takes the entries away alone: everything else its plugin does goes on. */
static void a_file_of_entries_that_is_wrong_is_named_where_one_is_picked(void) {
    static const char *const files[][2] = {
        {"[", "cannot be read"},
        {"{}", "has no list called ready"},
        {"{\"ready\":[{\"id\":\"a\"}]}", "an entry without an id or a label"},
        {"{\"ready\":[{\"id\":\"a\",\"label\":\"A\",\"input\":[]}]}", "whose input or record is no record"},
        {"{\"ready\":[{\"id\":\"a\",\"label\":\"A\",\"input\":{\"key\":\"k\"}}]}", "or a secret one"},
        {"{\"ready\":[{\"id\":\"a\",\"label\":\"A\",\"input\":{\"more\":1}}]}", "gives an input the action does not take"}};
    start_child_world("ready-wrong");
    for (size_t index = 0; index < sizeof files / sizeof *files; index++) {
        write_in(cache, "bundles/" PLUGIN "/1.0.0/towns.json", files[index][0]);
        CHECK(runs_with("add-place", "{\"town\":\"ulm\",\"key\":\"k\"}", files[index][1]));
        CHECK(runs_with("add-place", "{\"town\":\"ulm\",\"key\":\"k\"}", "towns.json"));
        CHECK(runs_with("add-place", ADD_NEAR, NULL));
        CHECK(runs_with("remove-place", "{\"name\":\"mine\"}", NULL));
    }
    finish_base();
}

static void a_choice_that_is_none_is_refused_and_changes_nothing(void) {
    start_child_world("choice");
    CHECK(runs_with("add-place", "{\"name\":\"mine\",\"url\":\"https://a.test\",\"kind\":\"middle\",\"key\":\"k\"}",
                    "the input kind cannot be middle"));
    CHECK(!exists_in(scratch, "report.json"));
    expect_places("null", "the places");
    finish_base();
}

#if defined(_WIN32)
/** A crash's NTSTATUS stays the unsigned code Windows reports, and its sentence names it in hex as well. */
static void a_crashed_run_answers_its_exit_code_unsigned(void) {
    start_child_world("crash");
    runtime_processes_run_action_argument argument = action_argument("crash");
    run_answer ran = run(&argument);
    CHECK(ran.status == SPISOR_OK && ran.answer.exit_code == 3221225477LL);
    check_text(ran.answer.failure, "the action's run exited with code 3221225477 (0xC0000005)", "a crash's failure");
    release_run(&ran);
    finish_base();
}
#endif

/** A run handed a variable whose value is no text starts nothing, on every OS, rather than dropping it. */
static void an_environment_value_that_is_no_text_is_refused(void) {
    start_child_world("not-text");
    cJSON *environment = cJSON_CreateObject();
    cJSON_AddStringToObject(environment, "SPISOR_FIXTURE_REPORT", report_path);
    cJSON_AddNumberToObject(environment, "NUMBERED", 1);
    int64_t exit_code = 0;
    char *errors = NULL;
    char *problem = NULL;
    int cancelled = 0;
    int may_still_run = 0;
    runtime_reported_run reported = {RUNTIME_ACTION_FIXTURE_PATH, NULL, environment, NULL, NULL, 0};
    CHECK(!runtime_run_reporting_errors(&reported, &exit_code, &errors, &cancelled, &may_still_run, &problem));
    CHECK(problem != NULL && strstr(problem, "no text") != NULL && errors == NULL && !cancelled);
    CHECK(!exists_in(scratch, "report.json"));
    spisor_memory_release(problem);
    cJSON_Delete(environment);
    finish_base();
}

static void set_variable(const char *name, const char *value) {
#if defined(_WIN32)
    CHECK(_putenv_s(name, value == NULL ? "" : value) == 0);
#else
    CHECK(value == NULL ? unsetenv(name) == 0 : setenv(name, value, 1) == 0);
#endif
}

/** A NULL environment with a count of 0 is this process's own, as it is wherever runtime takes the user's. */
static void no_environment_runs_the_action_in_this_processs_own(void) {
    start_child_world("own-environment");
    size_t count = 0;
    const runtime_variable *variables = environment_of(&count);
    char *saved[8] = {NULL};
    for (size_t index = 0; index < count && index < 8; index++) {
        const char *before = getenv(variables[index].name);
        saved[index] = before == NULL ? NULL : spisor_copy_text(before);
        set_variable(variables[index].name, variables[index].value);
    }
    set_variable("SPISOR_FIXTURE_MARK", "this process's own environment");
    runtime_processes_run_action_argument argument = action_argument("greet");
    argument.environment = NULL;
    argument.environment_count = 0;
    run_answer ran = run(&argument);
    CHECK(ran.status == SPISOR_OK && ran.answer.exit_code == 0);
    cJSON *reported = report();
    check_text(text_at(reported, "mark"), "this process's own environment", "the child's environment");
    cJSON_Delete(reported);
    release_run(&ran);
    for (size_t index = 0; index < count && index < 8; index++) {
        set_variable(variables[index].name, saved[index]);
        spisor_memory_release(saved[index]);
    }
    finish_base();
}

static void an_action_that_writes_no_result_answers_none(void) {
    start_child_world("nothing");
    runtime_processes_run_action_argument argument = action_argument("nothing");
    run_answer ran = run(&argument);
    CHECK(ran.status == SPISOR_OK && ran.answer.exit_code == 0 && ran.answer.result == NULL &&
          ran.answer.failure == NULL);
    release_run(&ran);
    finish_base();
}

static void a_result_that_is_no_json_is_refused_and_removed(void) {
    start_child_world("garbage");
    runtime_processes_run_action_argument argument = action_argument("garbage");
    run_answer ran = run(&argument);
    CHECK(ran.status == SPISOR_REFUSED && ran.answer.storage == NULL);
    CHECK(ran.refusal.detail != NULL && strstr(ran.refusal.detail, "could not be read as JSON") != NULL);
    CHECK(results_left() == 0);
    release_run(&ran);
    finish_base();
}

static void a_start_layer_start_refuses_is_refused_with_its_reason_and_nothing_written(void) {
    start_child_world("unregistered");
    runtime_processes_run_action_argument argument = action_argument("greet");
    argument.loader_id = "no-such-loader";
    run_answer ran = run(&argument);
    CHECK(ran.status == SPISOR_REFUSED && ran.refusal.detail != NULL &&
          strstr(ran.refusal.detail, "no-such-loader") != NULL);
    CHECK(results_left() == 0 && !exists_in(scratch, "report.json"));
    release_run(&ran);
    finish_base();
}

static void places_the_environment_does_not_resolve_to_are_refused(void) {
    start_child_world("other-places");
    runtime_processes_run_action_argument argument = action_argument("greet");
    argument.state = cache;
    run_answer ran = run(&argument);
    CHECK(ran.status == SPISOR_REFUSED && !exists_in(scratch, "report.json"));
    release_run(&ran);
    finish_base();
}

static void an_argument_out_of_shape_is_malformed(void) {
    start_child_world("malformed");
    runtime_processes_run_action_argument argument = action_argument("greet");
    argument.size = (uint32_t)offsetof(runtime_processes_run_action_argument, input);
    run_answer ran = run(&argument);
    CHECK(ran.status == SPISOR_MALFORMED);
    release_run(&ran);
    argument = action_argument("greet");
    argument.state = "relative/state";
    ran = run(&argument);
    CHECK(ran.status == SPISOR_MALFORMED);
    release_run(&ran);
    argument = action_argument("greet");
    argument.loader_id = "no/loader";
    ran = run(&argument);
    CHECK(ran.status == SPISOR_MALFORMED);
    release_run(&ran);
    argument = action_argument("");
    ran = run(&argument);
    CHECK(ran.status == SPISOR_MALFORMED && !exists_in(scratch, "report.json"));
    release_run(&ran);
    finish_base();
}

/** A run_action on a thread of its own, so the test can cancel it from this one. */
typedef struct background_run {
    runtime_processes_run_action_argument argument;
    run_answer ran;
    volatile long finished;
    runtime_thread thread;
} background_run;

static void run_in_background(void *started) {
    background_run *background = started;
    background->ran = run(&background->argument);
    runtime_atomic_increment(&background->finished);
}

static int has_finished(const void *background) {
    return ((const background_run *)background)->finished != 0;
}

static char pids[1400];

/** The pid written to `name` in the pids folder, met by the start beside it; 0 until a whole one stands there. */
static double pid_written(const char *name) {
    char *text = exists_in(pids, name) ? text_in(pids, name) : NULL;
    char *start = NULL;
    double pid = text == NULL ? 0 : strtod(text, &start);
    double started = pid > 0 ? strtod(start, NULL) : 0;
    spisor_memory_release(text);
    CHECK(pid == 0 || started > 0);
    meet_noted_process((long)pid, started);
    return pid;
}

static int both_pids_written(const void *unused) {
    (void)unused;
    return pid_written("child") > 0 && pid_written("grandchild") > 0;
}

/** The world's environment and SPISOR_FIXTURE_PIDS, naming `folder` as the one `hang` writes its pids to. */
static const runtime_variable *environment_with_pids(const char *folder, size_t *count) {
    static runtime_variable environment[8];
    size_t world_count = 0;
    const runtime_variable *world = environment_of(&world_count);
    for (size_t index = 0; index < world_count && index < 7; index++) {
        environment[index] = world[index];
    }
    environment[7] = (runtime_variable){"SPISOR_FIXTURE_PIDS", folder};
    *count = 8;
    return environment;
}

static void make_pids_folder(void) {
    snprintf(pids, sizeof pids, "%s/pids", scratch);
    CHECK(spisor_make_directories(pids) == SPISOR_OK);
}

/** The world's environment and SPISOR_FIXTURE_PIDS, naming the world's folder `hang` writes its pids to. */
static const runtime_variable *hang_environment(size_t *count) {
    make_pids_folder();
    return environment_with_pids(pids, count);
}

/** @implNote Windows may hold an ended process's executable, which stands in this tree, for a moment after it ends. */
static int is_removed(const void *tree) {
    return runtime_remove_tree(tree) == SPISOR_OK;
}

/** Ends a world whose programs were killed. */
static void finish_killed_world(void) {
    CHECK(wait_until(is_removed, scratch, GONE_MILLISECONDS));
    finish_base();
}

static runtime_processes_cancel *open_cancel(void) {
    runtime_processes_cancel *cancel = NULL;
    spisor_status status = processes()->open_cancel(NULL, &cancel, NULL);
    CHECK(status == SPISOR_OK);
    CHECK(cancel != NULL);
    return cancel;
}

/** Stops whatever of `hang` still runs when the cancel did not, so a red run fails rather than hangs. */
static void stop_left_over(background_run *background) {
    double child = pid_written("child");
    double grandchild = pid_written("grandchild");
    if (!wait_until(has_finished, background, STOPPED_MILLISECONDS)) {
        fprintf(stderr, "the cancelled run did not answer; stopping its processes by hand\n");
        check_failures++;
        kill_pid((long)child);
        kill_pid((long)grandchild);
    }
    runtime_thread_join(&background->thread);
    if (!wait_until(is_gone, &child, STOPPED_MILLISECONDS)) {
        fprintf(stderr, "the hung child is still running\n");
        check_failures++;
        kill_pid((long)child);
    }
    if (!wait_until(is_gone, &grandchild, STOPPED_MILLISECONDS)) {
        fprintf(stderr, "the hung child's own child is still running\n");
        check_failures++;
        kill_pid((long)grandchild);
    }
}

static void check_stopped(const run_answer *ran) {
    CHECK(ran->status == SPISOR_OK && ran->answer.cancelled == 1 && ran->answer.result == NULL);
    CHECK(ran->answer.exit_code == CANCELLED_EXIT_CODE);
}

#define CANCELLED "the action was cancelled before it finished"

static void check_cancelled(const run_answer *ran) {
    check_stopped(ran);
    check_text(ran->answer.failure, CANCELLED, "a cancelled run's failure");
}

/**
 * An action that never exits holds the interface's worker until it is stopped: a cancel requested from another thread
 * stops it and the process it started, and run_action answers that it was cancelled, leaving no result file. While it
 * runs its cancel is its own, so a second run given it is refused.
 */
static void a_cancel_stops_a_hung_action_and_its_child(void) {
    start_child_world("hang");
    background_run background;
    memset(&background, 0, sizeof background);
    background.argument = action_argument("hang");
    background.argument.environment = hang_environment(&background.argument.environment_count);
    background.argument.cancel = open_cancel();
    CHECK(runtime_thread_start(&background.thread, run_in_background, &background));
    CHECK(wait_until(both_pids_written, NULL, STARTED_MILLISECONDS));
    runtime_processes_run_action_argument second = action_argument("greet");
    second.cancel = background.argument.cancel;
    run_answer refused = run(&second);
    CHECK(refused.status == SPISOR_REFUSED && refused.refusal.detail != NULL &&
          strstr(refused.refusal.detail, "another action") != NULL);
    release_run(&refused);
    CHECK(processes()->request_cancel(NULL, background.argument.cancel, NULL) == SPISOR_OK);
    stop_left_over(&background);
    check_cancelled(&background.ran);
    CHECK(results_left() == 0);
    release_run(&background.ran);
    processes()->release_cancel(NULL, background.argument.cancel);
    finish_killed_world();
}

/** The process a run is asked to stop: on Windows its handle, since its exit code stands before it has ended. */
typedef struct stopped_process {
    runtime_processes_cancel *cancel;
    void (*request)(runtime_processes_cancel *cancel);
    double pid;
#if defined(_WIN32)
    HANDLE process;
#endif
} stopped_process;

static void cancel_once_both_stand(void *asked) {
    stopped_process *stopped = asked;
    CHECK(wait_until(both_pids_written, NULL, STARTED_MILLISECONDS));
    stopped->pid = pid_written("grandchild");
#if defined(_WIN32)
    stopped->process = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)stopped->pid);
    CHECK(stopped->process != NULL);
#endif
    stopped->request(stopped->cancel);
}

static void request_cancel(runtime_processes_cancel *cancel) {
    CHECK(processes()->request_cancel(NULL, cancel, NULL) == SPISOR_OK);
}

#if !defined(_WIN32)
/** Leaves the run without a free descriptor for its first looks at what it stopped. */
static void request_cancel_without_descriptors(runtime_processes_cancel *cancel) {
    struct rlimit before;
    CHECK(getrlimit(RLIMIT_NOFILE, &before) == 0);
    struct rlimit none = {3, before.rlim_max};
    CHECK(setrlimit(RLIMIT_NOFILE, &none) == 0);
    request_cancel(cancel);
    runtime_pause_milliseconds(200);
    CHECK(setrlimit(RLIMIT_NOFILE, &before) == 0);
}
#endif

static int has_ended(stopped_process *stopped) {
#if defined(_WIN32)
    int ended = WaitForSingleObject(stopped->process, 0) == WAIT_OBJECT_0;
    CloseHandle(stopped->process);
    return ended;
#else
    return !runtime_process_is_alive(stopped->pid);
#endif
}

/** A kill only asks for a process's end, and one that holds much memory is a while in ending. */
static void a_run_answers_once_its_grandchild_has_ended(const char *action, void (*request)(runtime_processes_cancel *)) {
    start_child_world(action);
    runtime_processes_run_action_argument argument = action_argument(action);
    argument.environment = hang_environment(&argument.environment_count);
    stopped_process stopped = {.cancel = open_cancel(), .request = request};
    argument.cancel = stopped.cancel;
    runtime_thread canceller;
    CHECK(runtime_thread_start(&canceller, cancel_once_both_stand, &stopped));
    run_answer ran = run(&argument);
    int ended = has_ended(&stopped);
    runtime_thread_join(&canceller);
    if (!ended) {
        fprintf(stderr, "%s: the run answered before its grandchild had ended\n", action);
        check_failures++;
    }
    check_cancelled(&ran);
    release_run(&ran);
    processes()->release_cancel(NULL, stopped.cancel);
    finish_killed_world();
}

#if defined(_WIN32)
static int is_grandchild_noted(const void *unused) {
    (void)unused;
    char *text = exists_in(pids, "grandchild") ? text_in(pids, "grandchild") : NULL;
    int is_whole = text != NULL && strchr(text, ' ') != NULL;
    spisor_memory_release(text);
    return is_whole;
}

/** Gives up the privilege that opens every process, which an elevated shell may hand on. */
static void give_up_debugging(void) {
    HANDLE token = NULL;
    TOKEN_PRIVILEGES given = {.PrivilegeCount = 1};
    CHECK(OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token));
    CHECK(LookupPrivilegeValueW(NULL, L"SeDebugPrivilege", &given.Privileges[0].Luid));
    CHECK(AdjustTokenPrivileges(token, FALSE, &given, 0, NULL, NULL));
    CloseHandle(token);
}

static int may_open_grandchild(void) {
    char *text = text_in(pids, "grandchild");
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, strtoul(text, NULL, 10));
    spisor_memory_release(text);
    if (process != NULL) {
        CloseHandle(process);
    }
    return process != NULL || GetLastError() != ERROR_ACCESS_DENIED;
}

/** One that lets nobody open it ends with its job all the same, which then is all there is to know of it. */
static void a_grandchild_nobody_may_open_is_not_said_to_run_on(void) {
    start_child_world("hang-closed");
    give_up_debugging();
    background_run background;
    memset(&background, 0, sizeof background);
    background.argument = action_argument("hang-closed");
    background.argument.environment = hang_environment(&background.argument.environment_count);
    background.argument.cancel = open_cancel();
    CHECK(runtime_thread_start(&background.thread, run_in_background, &background));
    CHECK(wait_until(is_grandchild_noted, NULL, STARTED_MILLISECONDS));
    CHECK(!may_open_grandchild());
    request_cancel(background.argument.cancel);
    runtime_thread_join(&background.thread);
    check_cancelled(&background.ran);
    release_run(&background.ran);
    processes()->release_cancel(NULL, background.argument.cancel);
    finish_killed_world();
}
#endif

#if !defined(__APPLE__)
#define ENDING_MILLISECONDS 5000.0
#define MAY_STILL_RUN                                                                             \
    CANCELLED ". But something it started may still run, since it did not end in five seconds; look for it and end it yourself"

/** @implNote Asks the system itself, for which one nobody has reaped still has its id. */
static int has_no_process(const void *pid) {
#if defined(_WIN32)
    return is_gone(pid);
#else
    return kill((pid_t)*(const double *)pid, 0) != 0 && errno == ESRCH;
#endif
}

/** A child the system holds is waited for as long as anything else, and leaves nothing behind once it is let go. */
static void a_child_that_cannot_end_holds_no_run_for_ever(void) {
    start_child_world("hang-held");
    background_run background;
    memset(&background, 0, sizeof background);
    background.argument = action_argument("hang-held");
    background.argument.environment = hang_environment(&background.argument.environment_count);
    background.argument.cancel = open_cancel();
    CHECK(runtime_thread_start(&background.thread, run_in_background, &background));
    CHECK(wait_until(both_pids_written, NULL, STARTED_MILLISECONDS));
    double child = pid_written("child");
    double holder = pid_written("grandchild");
    double asked = runtime_now_milliseconds();
    request_cancel(background.argument.cancel);
    CHECK(wait_until(has_finished, &background, STOPPED_MILLISECONDS));
    double took = runtime_now_milliseconds() - asked;
    kill_pid((long)holder);
    runtime_thread_join(&background.thread);
    CHECK(took >= ENDING_MILLISECONDS && took < 1.5 * ENDING_MILLISECONDS);
    check_stopped(&background.ran);
    check_text(background.ran.answer.failure, MAY_STILL_RUN, "the failure of a run whose child could not end");
    CHECK(wait_until(has_no_process, &child, STOPPED_MILLISECONDS));
    release_run(&background.ran);
    processes()->release_cancel(NULL, background.argument.cancel);
    finish_killed_world();
}
#endif

/** A cancel requested before its run starts stays requested, so the run is stopped as soon as its child starts. */
static void a_cancel_requested_first_stops_the_run_at_its_start(void) {
    start_child_world("cancelled-first");
    runtime_processes_cancel *cancel = open_cancel();
    CHECK(processes()->request_cancel(NULL, cancel, NULL) == SPISOR_OK);
    CHECK(processes()->request_cancel(NULL, cancel, NULL) == SPISOR_OK);
    background_run background;
    memset(&background, 0, sizeof background);
    background.argument = action_argument("hang");
    background.argument.environment = hang_environment(&background.argument.environment_count);
    background.argument.cancel = cancel;
    CHECK(runtime_thread_start(&background.thread, run_in_background, &background));
    CHECK(wait_until(has_finished, &background, STOPPED_MILLISECONDS));
    stop_left_over(&background);
    check_cancelled(&background.ran);
    CHECK(results_left() == 0);
    release_run(&background.ran);
    processes()->release_cancel(NULL, cancel);
    finish_killed_world();
}

/** The lock of the settings that places stand in, held from hold_the_places to let_go_of_the_places. */
typedef struct held_places {
    spisor_lock *lock;
    spisor_mutex guard;
    runtime_thread thread;
    volatile long is_let_go;
} held_places;

static void unlock_places(held_places *held) {
    spisor_mutex_lock(&held->guard);
    spisor_unlock(held->lock);
    held->lock = NULL;
    spisor_mutex_unlock(&held->guard);
}

static int is_let_go(const void *held) {
    return ((const held_places *)held)->is_let_go != 0;
}

static void let_go_in_the_end(void *held) {
    wait_until(is_let_go, held, HELD_MILLISECONDS);
    unlock_places(held);
}

static void hold_the_places(held_places *held) {
    char *path = runtime_joined(portable, "access/.settings.lock");
    char *folder = runtime_joined(portable, "access");
    memset(held, 0, sizeof *held);
    held->guard = (spisor_mutex)SPISOR_MUTEX_INIT;
    CHECK(spisor_make_directories(folder) == SPISOR_OK && spisor_lock_file(path, &held->lock) == SPISOR_OK);
    CHECK(runtime_thread_start(&held->thread, let_go_in_the_end, held));
    spisor_memory_release(folder);
    spisor_memory_release(path);
}

static void let_go_of_the_places(held_places *held) {
    unlock_places(held);
    runtime_atomic_increment(&held->is_let_go);
    runtime_thread_join(&held->thread);
}

static void a_run_waits_for_the_settings_no_longer_than_it_says(void) {
    held_places held;
    start_child_world("setting-held");
    hold_the_places(&held);
    double started = runtime_now_milliseconds();
    CHECK(runs_with("add-place", ADD_NEAR, "the settings folder is locked by another program"));
    CHECK(runtime_now_milliseconds() - started < GIVEN_UP_MILLISECONDS);
    let_go_of_the_places(&held);
    CHECK(!exists_in(scratch, "report.json"));
    expect_places("null", "the places nobody could write");
    finish_base();
}

/** What a killed run may reach still stands for the plugin, so none of its actions runs before that is out. */
static void nothing_runs_beside_what_a_killed_run_left(void) {
    held_places held;
    start_child_world("setting-left-held");
    write_in(portable, "access/" PLUGIN ".json", "{\"asked\":" LOOKED_AT "}");
    hold_the_places(&held);
    CHECK(runs_with("greet", "{}", "the settings folder is locked by another program"));
    let_go_of_the_places(&held);
    CHECK(!exists_in(scratch, "report.json"));
    CHECK(runs_with("greet", "{}", NULL));
    expect_stored("asked", "[]", "what a killed run left");
    finish_base();
}

static background_run background_of(const char *action) {
    background_run background;
    memset(&background, 0, sizeof background);
    background.argument = action_argument(action);
    background.argument.environment = hang_environment(&background.argument.environment_count);
    background.argument.cancel = open_cancel();
    background.argument.input = ADD_NEAR;
    background.argument.approved_reach = "https://a.test";
    return background;
}

static void end_background(background_run *background) {
    processes()->release_cancel(NULL, background->argument.cancel);
    release_run(&background->ran);
}

static void a_cancel_ends_the_wait_for_the_settings(void) {
    held_places held;
    start_child_world("setting-cancelled");
    background_run background = background_of("add-place");
    hold_the_places(&held);
    CHECK(runtime_thread_start(&background.thread, run_in_background, &background));
    runtime_pause_milliseconds(500);
    double started = runtime_now_milliseconds();
    CHECK(processes()->request_cancel(NULL, background.argument.cancel, NULL) == SPISOR_OK);
    runtime_thread_join(&background.thread);
    CHECK(runtime_now_milliseconds() - started < 3000);
    let_go_of_the_places(&held);
    check_cancelled(&background.ran);
    expect_places("null", "the places of a run that was cancelled first");
    end_background(&background);
    finish_base();
}

/** A right the user gave for one run stays when the settings cannot be written after it, which the run then says. */
static void a_stopped_run_says_what_it_could_not_take_back(void) {
    held_places held;
    start_child_world("setting-kept");
    background_run background = background_of("hang-place");
    CHECK(runtime_thread_start(&background.thread, run_in_background, &background));
    CHECK(wait_until(both_pids_written, NULL, STARTED_MILLISECONDS));
    hold_the_places(&held);
    CHECK(processes()->request_cancel(NULL, background.argument.cancel, NULL) == SPISOR_OK);
    stop_left_over(&background);
    let_go_of_the_places(&held);
    check_stopped(&background.ran);
    check_text(background.ran.answer.failure,
               CANCELLED ". But what it added to the setting places stays there, since the settings folder is locked by "
                         "another program; take it out of that setting yourself",
               "a stopped run that could not take something back");
    expect_places("[" NEAR_PLACE "]", "the places nobody could write");
    end_background(&background);
    finish_killed_world();
}

#define STAYS "what it added to the setting asked stays there, since "
#define TAKE_IT_OUT "take it out of that setting yourself"

/** How often text says what stays, each time with what the user can do. */
static int times_told(const char *text) {
    int times = 0;
    for (const char *at = text; at != NULL && (at = strstr(at, STAYS)) != NULL; at++) {
        times += strstr(at, TAKE_IT_OUT) != NULL;
    }
    return times;
}

/** Runs spoil-place, whose right for the run cannot be taken back, so that it ends as `ending` says. */
static run_answer run_that_spoils(const char *ending) {
    static char input[200];
    runtime_processes_run_action_argument argument = action_argument("spoil-place");
    snprintf(input, sizeof input, "{\"name\":\"%s\",\"url\":\"https://a.test\"}", ending);
    argument.input = input;
    argument.approved_reach = "https://a.test";
    char *store = runtime_joined(portable, "access/" PLUGIN ".json");
    remove(store);
    spisor_memory_release(store);
    return run(&argument);
}

/** The text a caller shows of a run that succeeded: the member of its result, or of its question, named shown. */
static const char *shown_text(const cJSON *result, const char *shown) {
    const cJSON *question = cJSON_GetObjectItemCaseSensitive(result, "ask");
    return shown == NULL ? cJSON_GetStringValue(result) : text_at(question == NULL ? result : question, shown);
}

static void expect_told_with(const char *ending, const char *shown, const char *before) {
    run_answer ran = run_that_spoils(ending);
    cJSON *result = NULL;
    CHECK(ran.status == SPISOR_OK && ran.answer.exit_code == 0 && ran.answer.failure == NULL);
    CHECK(ran.answer.result != NULL && spisor_json_of_value(ran.answer.result, &result) == SPISOR_OK);
    const char *text = shown_text(result, shown);
    if (text == NULL || strncmp(text, before, strlen(before)) != 0 ||
        strncmp(text + strlen(before), STAYS, strlen(STAYS)) != 0 || times_told(text) != 1) {
        fprintf(stderr, "a run ending with %s: expected \"%s%s\", got \"%s\"\n", ending, before, STAYS,
                text == NULL ? "" : text);
        check_failures++;
    }
    cJSON_Delete(result);
    release_run(&ran);
}

static void a_run_that_succeeded_says_what_it_could_not_take_back(void) {
    start_child_world("setting-stays-succeeded");
    expect_told_with("told", "said", "It answers. But ");
    expect_told_with("untold", "said", "Done. But ");
    expect_told_with("line", "said", "Saved. But ");
    expect_told_with("loose-line", "said", "saved. But ");
    expect_told_with("blank", "said", "");
    expect_told_with("nothing", "said", "Done. But ");
    expect_told_with("list", "said", "Done. But ");
    expect_told_with("text", NULL, "taken. But ");
    expect_told_with("question", "say", "Which tags? But ");
    finish_base();
}

static void what_a_run_answered_stands_beside_what_it_could_not_take_back(void) {
    static const char *const ENDINGS[][3] = {{"told", "count", "2"}, {"untold", "count", "2"}, {"list", "answer", "[1,2]"}};
    start_child_world("setting-stays-beside");
    for (size_t index = 0; index < 3; index++) {
        run_answer ran = run_that_spoils(ENDINGS[index][0]);
        cJSON *result = NULL;
        CHECK(ran.answer.result != NULL && spisor_json_of_value(ran.answer.result, &result) == SPISOR_OK);
        char *text = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(result, ENDINGS[index][1]));
        check_text(text, ENDINGS[index][2], "what the run answered");
        cJSON_free(text);
        cJSON_Delete(result);
        release_run(&ran);
    }
    finish_base();
}

static void a_run_that_failed_says_what_it_could_not_take_back(void) {
    static const char FAILED_WITH[] = "the place could not be reached. But " STAYS;
    start_child_world("setting-stays-failed");
    run_answer ran = run_that_spoils("fail");
    CHECK(ran.status == SPISOR_OK && ran.answer.exit_code == 3 && ran.answer.failure != NULL);
    CHECK(ran.answer.failure != NULL && strncmp(ran.answer.failure, FAILED_WITH, strlen(FAILED_WITH)) == 0);
    CHECK(times_told(ran.answer.failure) == 1);
    release_run(&ran);
    finish_base();
}

static void a_refused_run_says_what_it_could_not_take_back(void) {
    start_child_world("setting-stays-refused");
    run_answer ran = run_that_spoils("garbage");
    CHECK(ran.status == SPISOR_REFUSED && ran.refusal.detail != NULL && strstr(ran.refusal.detail, STAYS) != NULL);
    check_text(ran.refusal.fix, TAKE_IT_OUT, "what the user can do");
    release_run(&ran);
    finish_base();
}

/** What a run would only have been given is named by nobody when it never began. */
static void a_run_that_never_began_leaves_nothing_to_say(void) {
    held_places held;
    start_child_world("setting-stays-unbegun");
    hold_the_places(&held);
    run_answer ran = run_that_spoils("told");
    let_go_of_the_places(&held);
    CHECK(ran.status == SPISOR_REFUSED && strstr(ran.refusal.detail, "locked by another program") != NULL);
    CHECK(strstr(ran.refusal.detail, STAYS) == NULL);
    CHECK(!exists_in(scratch, "report.json"));
    release_run(&ran);
    finish_base();
}

/** So a stop that is there from the start still leaves the undoing its own time. */
static void a_cancel_does_not_end_the_wait_that_takes_back(void) {
    held_places held;
    start_child_world("setting-undone-late");
    background_run background = background_of("hang-place");
    CHECK(runtime_thread_start(&background.thread, run_in_background, &background));
    CHECK(wait_until(both_pids_written, NULL, STARTED_MILLISECONDS));
    hold_the_places(&held);
    CHECK(processes()->request_cancel(NULL, background.argument.cancel, NULL) == SPISOR_OK);
    runtime_pause_milliseconds(1000);
    CHECK(!has_finished(&background));
    let_go_of_the_places(&held);
    stop_left_over(&background);
    check_cancelled(&background.ran);
    expect_places("[]", "the places after a late undoing");
    end_background(&background);
    finish_killed_world();
}

/** A run its cancel never stopped answers as it would without one, cancelled 0; a NULL cancel is MALFORMED. */
static void a_cancel_never_requested_changes_nothing(void) {
    start_child_world("not-cancelled");
    runtime_processes_cancel *cancel = open_cancel();
    runtime_processes_run_action_argument argument = action_argument("greet");
    argument.cancel = cancel;
    run_answer ran = run(&argument);
    CHECK(ran.status == SPISOR_OK && ran.answer.exit_code == 0 && ran.answer.cancelled == 0);
    check_text(ran.answer.result == NULL ? NULL : ran.answer.result->text, "hello", "greet's result");
    release_run(&ran);
    ran = run(&argument);
    CHECK(ran.status == SPISOR_OK && ran.answer.cancelled == 0);
    release_run(&ran);
    processes()->release_cancel(NULL, cancel);
    CHECK(processes()->open_cancel(NULL, NULL, NULL) == SPISOR_MALFORMED);
    CHECK(processes()->request_cancel(NULL, NULL, NULL) == SPISOR_MALFORMED);
    finish_base();
}


/** Whether the pid written to `child` names a process that has exited. */
static int child_has_exited(const void *unused) {
    (void)unused;
    double child = pid_written("child");
    return child > 0 && !runtime_process_is_alive(child);
}

/**
 * A request that lands after the child exited 0, while its grandchild still holds the standard error the run drains
 * for its grace, stopped nothing the run is waiting on: the run answers as it would without one, with the result the
 * action wrote, or, if it answers cancelled, with the stop's exit code as the header promises.
 */
static void a_cancel_after_the_child_exited_keeps_its_result(void) {
    start_child_world("cancel-after-exit");
    background_run background;
    memset(&background, 0, sizeof background);
    background.argument = action_argument("linger");
    background.argument.environment = hang_environment(&background.argument.environment_count);
    background.argument.cancel = open_cancel();
    CHECK(runtime_thread_start(&background.thread, run_in_background, &background));
    double started = runtime_now_milliseconds();
    while (!child_has_exited(NULL) && runtime_now_milliseconds() - started < STARTED_MILLISECONDS) {
        runtime_pause_milliseconds(1);
    }
    CHECK(processes()->request_cancel(NULL, background.argument.cancel, NULL) == SPISOR_OK);
    CHECK(wait_until(has_finished, &background, STOPPED_MILLISECONDS));
    runtime_thread_join(&background.thread);
    CHECK(background.ran.status == SPISOR_OK);
    CHECK(!background.ran.answer.cancelled || background.ran.answer.exit_code == CANCELLED_EXIT_CODE);
    CHECK(background.ran.answer.cancelled || background.ran.answer.exit_code == 0);
    if (!background.ran.answer.cancelled) {
        check_text(background.ran.answer.result == NULL ? NULL : background.ran.answer.result->text, "done",
                   "a run that exited 0 before its cancel was requested keeps its result");
    }
    kill_pid((long)pid_written("grandchild"));
    release_run(&background.ran);
    processes()->release_cancel(NULL, background.argument.cancel);
    finish_killed_world();
}

/**
 * A descendant may leave the group a cancel stops on POSIX (setsid), as processes.hold's hosts do; on Windows the
 * matching move is CREATE_BREAKAWAY_FROM_JOB, which processes.hold tries first. Inside a cancel's job it should be
 * allowed alike, or a host an action holds dies with the action on Windows only.
 */
static void a_descendant_may_leave_the_cancels_group_on_every_os(void) {
    start_child_world("breakaway");
    background_run background;
    memset(&background, 0, sizeof background);
    background.argument = action_argument("breakaway");
    background.argument.environment = hang_environment(&background.argument.environment_count);
    background.argument.cancel = open_cancel();
    run_answer ran = run(&background.argument);
    CHECK(ran.status == SPISOR_OK && ran.answer.exit_code == 0);
    if (ran.answer.exit_code != 0) {
        fprintf(stderr, "breakaway answered %lld: %s\n", (long long)ran.answer.exit_code,
                ran.answer.failure == NULL ? "(none)" : ran.answer.failure);
    }
    double grandchild = 0;
    double started = runtime_now_milliseconds();
    while (ran.answer.exit_code == 0 && (grandchild = pid_written("grandchild")) == 0 &&
           runtime_now_milliseconds() - started < STARTED_MILLISECONDS) {
        runtime_pause_milliseconds(20);
    }
    kill_pid((long)grandchild);
    release_run(&ran);
    processes()->release_cancel(NULL, background.argument.cancel);
    finish_killed_world();
}

/** Starts `hang` with `cancel` on a thread of its own and waits until its child and grandchild stand. */
static void start_hang(background_run *background, runtime_processes_cancel *cancel) {
    memset(background, 0, sizeof *background);
    background->argument = action_argument("hang");
    background->argument.environment = hang_environment(&background->argument.environment_count);
    background->argument.cancel = cancel;
    CHECK(runtime_thread_start(&background->thread, run_in_background, background));
}

/** A child killed from outside, with its cancel never requested, ended by itself as far as the run knows. */
static void a_kill_from_outside_is_no_cancel(void) {
    start_child_world("outside-kill");
    runtime_processes_cancel *cancel = open_cancel();
    background_run background;
    start_hang(&background, cancel);
    CHECK(wait_until(both_pids_written, NULL, STARTED_MILLISECONDS));
    kill_pid((long)pid_written("child"));
    CHECK(wait_until(has_finished, &background, STOPPED_MILLISECONDS));
    runtime_thread_join(&background.thread);
    CHECK(background.ran.status == SPISOR_OK && background.ran.answer.cancelled == 0);
    CHECK(background.ran.answer.failure == NULL ||
          strstr(background.ran.answer.failure, "cancelled") == NULL);
    double grandchild = pid_written("grandchild");
    kill_pid((long)grandchild);
    CHECK(wait_until(is_gone, &grandchild, STOPPED_MILLISECONDS));
    release_run(&background.ran);
    processes()->release_cancel(NULL, cancel);
    finish_killed_world();
}

/** A cancel that stopped one run stays requested, so the next run given it is stopped too, not left to hang. */
static void a_cancel_that_stopped_a_run_stops_the_next(void) {
    runtime_processes_cancel *cancel = open_cancel();
    for (int round = 0; round < 2; round++) {
        start_child_world(round == 0 ? "stops-next-first" : "stops-next-second");
        background_run background;
        start_hang(&background, cancel);
        if (round == 0) {
            CHECK(wait_until(both_pids_written, NULL, STARTED_MILLISECONDS));
            CHECK(processes()->request_cancel(NULL, cancel, NULL) == SPISOR_OK);
        }
        CHECK(wait_until(has_finished, &background, STOPPED_MILLISECONDS));
        stop_left_over(&background);
        check_cancelled(&background.ran);
        release_run(&background.ran);
        finish_killed_world();
    }
    processes()->release_cancel(NULL, cancel);
}

/**
 * A request at any moment of the run, between the run's taking its group back and giving it back included, stops it:
 * a lost request leaves the run hanging, which stop_left_over reports.
 */
static void a_request_at_any_moment_stops_the_run(void) {
    char label[32];
    for (int round = 0; round < 24; round++) {
        snprintf(label, sizeof label, "any-moment-%d", round);
        start_child_world(label);
        runtime_processes_cancel *cancel = open_cancel();
        background_run background;
        start_hang(&background, cancel);
        if (round % 2 == 0) {
            CHECK(wait_until(both_pids_written, NULL, STARTED_MILLISECONDS));
        }
        runtime_pause_milliseconds((unsigned)(round * 3 % 37));
        CHECK(processes()->request_cancel(NULL, cancel, NULL) == SPISOR_OK);
        stop_left_over(&background);
        check_cancelled(&background.ran);
        release_run(&background.ran);
        processes()->release_cancel(NULL, cancel);
        finish_killed_world();
    }
}

#define HOSTING_RUN "hosting-run"
#define HOSTING_LABEL "hosting"

static const char *this_program;

/** The host the next test kills: runs `hang` with a cancel, its pids written to `folder`, and returns only on failure. */
static int host_a_hung_run(const char *folder) {
    start_child_world(HOSTING_LABEL);
    runtime_processes_run_action_argument argument = action_argument("hang");
    argument.environment = environment_with_pids(folder, &argument.environment_count);
    argument.cancel = open_cancel();
    run_answer ran = run(&argument);
    fprintf(stderr, "the hosted run answered %d, though its action never exits\n", (int)ran.status);
    return 1;
}

static void expect_gone(double pid, const char *what) {
    if (!wait_until(is_gone, &pid, GONE_MILLISECONDS)) {
        fprintf(stderr, "%s is still running after its host was killed\n", what);
        check_failures++;
        kill_pid((long)pid);
    }
}

/**
 * A host killed hard, as taskkill /F or SIGKILL kill the interface, runs none of its own code as it ends, so the child
 * of its running action and that child's own child end only because the system ends them with it.
 */
static void a_host_killed_hard_takes_its_runs_processes_with_it(void) {
    start_child_world("killed-host");
    make_pids_folder();
    const char *arguments[2] = {HOSTING_RUN, pids};
    child_process host = start_child(this_program, arguments, 2, 0, NULL);
    CHECK(host.pid > 0);
    CHECK(wait_until(both_pids_written, NULL, STARTED_MILLISECONDS));
    char hosted_world[1400];
    snprintf(hosted_world, sizeof hosted_world, "%s/updates-%ld-" HOSTING_LABEL, RUNTIME_SCRATCH_PATH, host.pid);
    kill_child(&host);
    expect_gone(pid_written("child"), "the killed host's running action");
    expect_gone(pid_written("grandchild"), "the process the killed host's action started");
    release_child(&host);
    CHECK(wait_until(is_removed, hosted_world, GONE_MILLISECONDS));
    finish_base();
}

/** An argument and an answer of the first shape never have the appended members read or written. */
static void a_first_shape_never_reads_the_cancel(void) {
    start_child_world("first-shape");
    runtime_processes_run_action_argument argument = action_argument("greet");
    argument.size = (uint32_t)SPISOR_SHAPE_THROUGH(runtime_processes_run_action_argument, input);
    argument.cancel = (runtime_processes_cancel *)(uintptr_t)1;
    runtime_processes_run_action_answer answer = SPISOR_INIT(runtime_processes_run_action_answer);
    answer.size = (uint32_t)SPISOR_SHAPE_THROUGH(runtime_processes_run_action_answer, storage);
    answer.cancelled = 7;
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    CHECK(processes()->run_action(NULL, &argument, &answer, &refusal) == SPISOR_OK);
    CHECK(answer.exit_code == 0 && answer.cancelled == 7);
    processes()->release_run_action_answer(NULL, &answer);
    processes()->release_refusal(NULL, &refusal);
    finish_base();
}

#if defined(_WIN32)
/**
 * A window start leaves the interface with no console, and a console program it starts would get a console window of
 * its own unless C starts it without one, so the child must find no console window.
 *
 * @implNote Runs last: FreeConsole leaves this process without a console for the rest of its life.
 */
static void a_child_of_a_caller_with_no_console_opens_no_console_window(void) {
    start_child_world("no-console");
    FreeConsole();
    CHECK(GetConsoleProcessList((DWORD[1]){0}, 1) == 0);
    runtime_processes_run_action_argument argument = action_argument("greet");
    run_answer ran = run(&argument);
    CHECK(ran.status == SPISOR_OK && ran.answer.exit_code == 0);
    cJSON *reported = report();
    CHECK(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(reported, "consoleWindow")));
    cJSON_Delete(reported);
    release_run(&ran);
    finish_base();
}
#endif

int main(int count, char **arguments) {
    if (count == 3 && strcmp(arguments[1], HOSTING_RUN) == 0) {
        return host_a_hung_run(arguments[2]);
    }
    this_program = arguments[0];
    greet_answers_hello_and_leaves_no_result_file();
    a_failing_action_answers_its_exit_code_and_what_it_wrote_to_standard_error();
    a_secret_input_reaches_the_child_through_its_standard_input_and_no_argument();
    a_failure_the_run_gives_a_reason_for_answers_that_reason();
    a_failure_that_repeats_a_secret_answers_its_name_instead();
    a_failure_cut_inside_a_secret_answers_none_of_it();
    an_action_missing_an_input_it_needs_is_refused_naming_it();
    an_input_that_is_no_json_object_is_refused_without_repeating_it();
    an_action_adds_to_and_removes_from_the_list_its_setting_names();
    no_address_is_added_or_removed_that_was_not_agreed_to();
    an_address_that_is_none_is_refused_before_it_is_asked_for();
    a_plugin_grants_itself_no_address_through_an_item_it_listed();
    an_action_that_fails_takes_back_what_it_added();
    an_action_that_asks_for_more_takes_back_what_it_added();
    a_record_waits_in_a_setting_of_its_own_until_its_last_input_is_given();
    a_question_waits_for_a_run_that_only_looks();
    what_a_killed_run_left_waiting_goes_and_what_a_live_one_has_stays();
    a_picked_entry_gives_the_inputs_the_user_did_not();
    a_pick_that_is_none_or_leaves_an_input_open_is_refused();
    a_file_of_entries_that_is_wrong_is_named_where_one_is_picked();
    a_choice_that_is_none_is_refused_and_changes_nothing();
    an_action_that_writes_no_result_answers_none();
    a_long_standard_error_answers_its_end_as_valid_text();
#if defined(_WIN32)
    a_crashed_run_answers_its_exit_code_unsigned();
#endif
    an_environment_value_that_is_no_text_is_refused();
    no_environment_runs_the_action_in_this_processs_own();
    a_result_that_is_no_json_is_refused_and_removed();
    a_start_layer_start_refuses_is_refused_with_its_reason_and_nothing_written();
    places_the_environment_does_not_resolve_to_are_refused();
    an_argument_out_of_shape_is_malformed();
    a_cancel_stops_a_hung_action_and_its_child();
    a_run_answers_once_its_grandchild_has_ended("hang-large", request_cancel);
    a_run_answers_once_its_grandchild_has_ended("hang-threads", request_cancel);
#if !defined(_WIN32)
    a_run_answers_once_its_grandchild_has_ended("hang-large", request_cancel_without_descriptors);
#endif
#if defined(_WIN32)
    a_grandchild_nobody_may_open_is_not_said_to_run_on();
#endif
#if !defined(__APPLE__)
    a_child_that_cannot_end_holds_no_run_for_ever();
#endif
    a_cancel_requested_first_stops_the_run_at_its_start();
    a_run_waits_for_the_settings_no_longer_than_it_says();
    nothing_runs_beside_what_a_killed_run_left();
    a_cancel_ends_the_wait_for_the_settings();
    a_stopped_run_says_what_it_could_not_take_back();
    a_run_that_succeeded_says_what_it_could_not_take_back();
    what_a_run_answered_stands_beside_what_it_could_not_take_back();
    a_run_that_failed_says_what_it_could_not_take_back();
    a_refused_run_says_what_it_could_not_take_back();
    a_run_that_never_began_leaves_nothing_to_say();
    a_cancel_does_not_end_the_wait_that_takes_back();
    a_cancel_never_requested_changes_nothing();
    a_cancel_after_the_child_exited_keeps_its_result();
    a_descendant_may_leave_the_cancels_group_on_every_os();
    a_first_shape_never_reads_the_cancel();
    a_kill_from_outside_is_no_cancel();
    a_cancel_that_stopped_a_run_stops_the_next();
    a_request_at_any_moment_stops_the_run();
    a_host_killed_hard_takes_its_runs_processes_with_it();
#if defined(_WIN32)
    a_child_of_a_caller_with_no_console_opens_no_console_window();
#endif
    return check_summary("child_start_test");
}
