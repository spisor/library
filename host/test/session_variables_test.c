#include <stdio.h>
#include <string.h>

#include "check.h"
#include "http_fixture.h"
#include "session_variables.h"
#include "spisor/allocation.h"

/**
 * @file
 * What a launch adds to its application's environment for a session: nothing without a provider and a mapped model, and
 * never over a variable the user set. Where no front door serves, the window is asked in vain and only warned of.
 */

#define STANDARD                                                                                                     \
    "{\"application\": {\"label\": \"Acme\", \"proxy\": {\"baseUrlVariable\": \"ACME_URL\", \"providerCapability\": \"acme.provider\", " \
    "\"modelVariables\": {\"beside\": {\"ACME_START\": \"big\"}, "                                                 \
    "\"window\": {\"variable\": \"ACME_WINDOW\", \"listing\": \"/models\", \"member\": \"size\", "                 \
    "\"assumed\": 60000, \"stateAs\": \"at its provider\", \"usableFrom\": 45000, \"output\": {\"variable\": \"ACME_REPLY\", \"member\": \"reply\", \"below\": 100000, "           \
    "\"share\": 0.25, \"most\": 20000}}}, "               \
    "\"sessionVariables\": {\"default\": %s, \"variables\": {\"ACME_QUIET\": \"1\", \"ACME_STILL\": \"yes\"}}}}}"
#define NO_FRONT_DOOR "\"ACME_URL\": \"http://127.0.0.1:9\""
#define MAPPED "{\"ACME_OPUS\": \"m\"}"

typedef struct launch_case {
    const char *environment;
    const char *models;
    int has_provider;
    const char *settings;
    const char *by_default;
} launch_case;

static void expect_started(launch_case given, const char *expected_json, int expected_warnings, const char *label) {
    char standard_json[1024];
    snprintf(standard_json, sizeof standard_json, STANDARD, given.by_default);
    cJSON *environment = cJSON_Parse(given.environment);
    cJSON *models = cJSON_Parse(given.models);
    cJSON *mapped = cJSON_Parse("[\"m\"]");
    cJSON *settings = cJSON_Parse(given.settings);
    cJSON *standard = cJSON_Parse(standard_json);
    cJSON *warnings = cJSON_CreateArray();
    cJSON *expected = cJSON_Parse(expected_json);
    session_facts facts = {models, mapped, given.has_provider, settings};
    CHECK(standard != NULL && expected != NULL);
    CHECK(host_add_session_variables(environment, standard, &facts, warnings));
    if (!cJSON_Compare(environment, expected, 1) || cJSON_GetArraySize(warnings) != expected_warnings) {
        char *started = cJSON_PrintUnformatted(environment);
        char *warned = cJSON_PrintUnformatted(warnings);
        fprintf(stderr, "%s: started with %s, warned %s\n", label, started, warned);
        cJSON_free(warned);
        cJSON_free(started);
        check_failures++;
    }
    cJSON_Delete(expected);
    cJSON_Delete(warnings);
    cJSON_Delete(standard);
    cJSON_Delete(settings);
    cJSON_Delete(mapped);
    cJSON_Delete(models);
    cJSON_Delete(environment);
}

static void a_session_with_no_provider_and_nothing_mapped_keeps_what_the_user_has(void) {
    expect_started((launch_case){"{\"MINE\": \"1\"}", "{}", 0, "{}", "true"}, "{\"MINE\": \"1\"}", 0, "bare session");
}

static void a_mapped_model_alone_adds_only_what_stands_beside_the_models(void) {
    expect_started((launch_case){"{" NO_FRONT_DOOR "}", MAPPED, 0, "{}", "true"},
                   "{" NO_FRONT_DOOR ", \"ACME_START\": \"big\"}", 0, "mapped with no provider");
}

static void a_provider_adds_the_session_variables_as_their_default_says(void) {
    expect_started((launch_case){"{}", "{}", 1, "{}", "true"}, "{\"ACME_QUIET\": \"1\", \"ACME_STILL\": \"yes\"}", 0,
                   "on by default");
    expect_started((launch_case){"{}", "{}", 1, "{}", "false"}, "{}", 0, "off by default");
}

static void each_session_variable_has_a_setting_of_its_own(void) {
    expect_started((launch_case){"{}", "{}", 1, "{\"variables\": {\"ACME_QUIET\": false}}", "true"},
                   "{\"ACME_STILL\": \"yes\"}", 0, "one switched off");
    expect_started((launch_case){"{}", "{}", 1, "{\"variables\": {\"ACME_QUIET\": true}}", "false"},
                   "{\"ACME_QUIET\": \"1\"}", 0, "one switched on");
    expect_started((launch_case){"{}", "{}", 1, "{\"variables\": {\"ACME_QUIET\": \"false\"}}", "true"},
                   "{\"ACME_QUIET\": \"1\", \"ACME_STILL\": \"yes\"}", 1, "a setting that is no switch");
}

static void a_variable_the_user_set_stands_even_when_it_is_empty(void) {
    const char *own = "{" NO_FRONT_DOOR ", \"ACME_START\": \"mine\", \"ACME_WINDOW\": \"200000\", \"ACME_QUIET\": \"\", "
                      "\"ACME_STILL\": \"0\"}";
    expect_started((launch_case){own, MAPPED, 1, "{}", "true"}, own, 0, "the user's own values");
}

static void a_front_door_that_lists_nothing_leaves_the_assumed_window(void) {
    expect_started((launch_case){"{" NO_FRONT_DOOR "}", MAPPED, 1, "{}", "false"},
                   "{" NO_FRONT_DOOR ", \"ACME_START\": \"big\", \"ACME_WINDOW\": \"60000\", \"ACME_REPLY\": \"15000\"}", 1,
                   "no listing");
}

/** What is added when a front door lists the mapped model `m` as `model_json` says, over what the user set in `own`. */
static void expect_limits(const char *model_json, const char *own, const char *expected, const char *warned) {
    char body[256];
    char environment_json[256];
    char standard_json[1024];
    snprintf(body, sizeof body, "{\"data\": [%s]}", model_json);
    http_route route = {"/models", 200, "", body, strlen(body), HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    http_fixture *front_door = http_fixture_start(&route, 1);
    snprintf(environment_json, sizeof environment_json, "{\"ACME_START\": \"\", \"ACME_URL\": \"http://127.0.0.1:%u\"%s}",
             (unsigned)http_fixture_port(front_door), own);
    snprintf(standard_json, sizeof standard_json, STANDARD, "false");
    cJSON *environment = cJSON_Parse(environment_json);
    cJSON *standard = cJSON_Parse(standard_json);
    cJSON *models = cJSON_Parse(MAPPED);
    cJSON *mapped = cJSON_Parse("[\"m\"]");
    cJSON *warnings = cJSON_CreateArray();
    session_facts facts = {models, mapped, 1, NULL};
    char added[128];
    CHECK(host_add_session_variables(environment, standard, &facts, warnings));
    const char *window = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, "ACME_WINDOW"));
    const char *reply = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, "ACME_REPLY"));
    const char *warning = cJSON_GetStringValue(cJSON_GetArrayItem(warnings, 0));
    snprintf(added, sizeof added, "%s %s", window == NULL ? "none" : window, reply == NULL ? "none" : reply);
    check_text(added, expected, model_json);
    CHECK(cJSON_GetArraySize(warnings) == (warned == NULL ? 0 : 1));
    CHECK(warned == NULL || (warning != NULL && check_text(warning, warned, model_json)));
    spisor_memory_release(http_fixture_stop(front_door));
    cJSON_Delete(warnings);
    cJSON_Delete(mapped);
    cJSON_Delete(models);
    cJSON_Delete(standard);
    cJSON_Delete(environment);
}

static void a_small_window_leaves_room_by_a_shorter_reply(void) {
    expect_limits("{\"id\": \"m\", \"size\": 64000}", "", "64000 16000", NULL);
    expect_limits("{\"id\": \"m\", \"size\": 64000, \"reply\": 8192}", "", "64000 8192", NULL);
    expect_limits("{\"id\": \"m\", \"size\": 64000, \"reply\": 60000}", "", "64000 16000", NULL);
    expect_limits("{\"id\": \"m\", \"size\": 99999}", "", "99999 20000", NULL);
    expect_limits("{\"id\": \"m\", \"size\": 100000, \"reply\": 8192}", "", "100000 none", NULL);
}

static void a_window_nobody_states_is_assumed_and_the_reply_follows_it(void) {
    const char *warning = "m is mapped, but no provider says how large its context is, so a context of 60000 tokens is "
                          "assumed: state the real one at its provider, or set ACME_WINDOW";
    expect_limits("{\"id\": \"m\"}", "", "60000 15000", warning);
    expect_limits("{\"id\": \"m\", \"size\": 0, \"reply\": 0}", "", "60000 15000", warning);
    expect_limits("{\"id\": \"m\"}", ", \"ACME_WINDOW\": \"32000\"", "32000 8000", NULL);
}

static void the_users_own_limits_stand_and_their_window_still_shortens_the_reply(void) {
    const char *large = "{\"id\": \"m\", \"size\": 200000}";
    expect_limits("{\"id\": \"m\", \"size\": 64000}", ", \"ACME_REPLY\": \"5\"", "64000 5", NULL);
    expect_limits(large, ", \"ACME_WINDOW\": \"32000\"", "32000 8000", NULL);
    expect_limits(large, ", \"ACME_WINDOW\": \"32k\"", "32k none", NULL);
}

static void a_model_too_small_to_use_is_named(void) {
    expect_limits("{\"id\": \"m\", \"size\": 32000}", "", "32000 8000",
                  "m has a context of 32000 tokens, too small for Acme, which will drop most of the conversation at "
                  "nearly every turn");
    expect_limits("{\"id\": \"m\", \"size\": 45000}", "", "45000 11250", NULL);
}

int main(void) {
    a_window_nobody_states_is_assumed_and_the_reply_follows_it();
    a_small_window_leaves_room_by_a_shorter_reply();
    the_users_own_limits_stand_and_their_window_still_shortens_the_reply();
    a_model_too_small_to_use_is_named();
    a_session_with_no_provider_and_nothing_mapped_keeps_what_the_user_has();
    a_mapped_model_alone_adds_only_what_stands_beside_the_models();
    a_provider_adds_the_session_variables_as_their_default_says();
    each_session_variable_has_a_setting_of_its_own();
    a_variable_the_user_set_stands_even_when_it_is_empty();
    a_front_door_that_lists_nothing_leaves_the_assumed_window();
    return check_summary("session_variables_test");
}
