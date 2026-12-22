#include <stdio.h>
#include <string.h>

#include "check.h"
#include "session_variables.h"

/**
 * @file
 * What a launch adds to its application's environment for a session: nothing without a provider and a mapped model, and
 * never over a variable the user set. No front door serves here, so the window is asked in vain and only warned of.
 */

#define STANDARD                                                                                                     \
    "{\"application\": {\"proxy\": {\"baseUrlVariable\": \"ACME_URL\", \"providerCapability\": \"acme.provider\", " \
    "\"modelVariables\": {\"beside\": {\"ACME_START\": \"big\"}, "                                                 \
    "\"window\": {\"variable\": \"ACME_WINDOW\", \"listing\": \"/models\", \"member\": \"size\"}}, "               \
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
    const char *own = "{" NO_FRONT_DOOR ", \"ACME_START\": \"mine\", \"ACME_WINDOW\": \"5\", \"ACME_QUIET\": \"\", "
                      "\"ACME_STILL\": \"0\"}";
    expect_started((launch_case){own, MAPPED, 1, "{}", "true"}, own, 0, "the user's own values");
}

static void a_front_door_that_lists_nothing_sets_no_window(void) {
    expect_started((launch_case){"{" NO_FRONT_DOOR "}", MAPPED, 1, "{}", "false"},
                   "{" NO_FRONT_DOOR ", \"ACME_START\": \"big\"}", 1, "no listing");
}

int main(void) {
    a_session_with_no_provider_and_nothing_mapped_keeps_what_the_user_has();
    a_mapped_model_alone_adds_only_what_stands_beside_the_models();
    a_provider_adds_the_session_variables_as_their_default_says();
    each_session_variable_has_a_setting_of_its_own();
    a_variable_the_user_set_stands_even_when_it_is_empty();
    a_front_door_that_lists_nothing_sets_no_window();
    return check_summary("session_variables_test");
}
