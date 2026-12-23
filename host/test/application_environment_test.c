#include <stdio.h>
#include <string.h>

#include "check.h"
#include "paths.h"
#include "session_ready.h"
#include "spisor/file.h"

/**
 * @file
 * A launch hands its application the front door's placeholder only when the application has no login of its own, as
 * the loader standard's `ownLogin` describes one, so a user signed in on their own keeps sending their own credentials
 * through the proxy.
 */

#define STANDARD                                                                                                    \
    "{\"application\": {\"proxy\": {\"baseUrlVariable\": \"ACME_BASE_URL\", "                                     \
    "\"placeholder\": {\"variable\": \"ACME_AUTH_TOKEN\", \"authorizationPrefix\": \"Bearer \"}, "                 \
    "\"ownLogin\": {\"variables\": [\"ACME_API_KEY\", \"ACME_OAUTH_TOKEN\"], "                                    \
    "\"stateFile\": {\"directoryVariable\": \"ACME_CONFIG_DIR\", \"name\": \".acme.json\", \"member\": \"account\"}}}}}"
#define PUBLISHED "{\"ACME_BASE_URL\": \"http://127.0.0.1:40001\", \"ACME_AUTH_TOKEN\": \"acme-placeholder\"}"

static char scratch[1024];

static const char *home_variable(void) {
    return RUNTIME_HOST_IS_WINDOWS ? "USERPROFILE" : "HOME";
}

static void make_folder(const char *name) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", scratch, name);
    CHECK(spisor_make_directories(path) == SPISOR_OK);
}

static void write_state(const char *folder, const char *content) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%s/.acme.json", scratch, folder);
    FILE *file = fopen(path, "wb");
    CHECK(file != NULL);
    if (file != NULL) {
        fputs(content, file);
        fclose(file);
    }
}

/** The environment the application starts with when the launcher's own one carries `variables`, its home `home`. */
static cJSON *started_with(const char *variables, const char *home) {
    char path[1200];
    cJSON *base = cJSON_Parse(variables);
    cJSON *published = cJSON_Parse(PUBLISHED);
    cJSON *standard = cJSON_Parse(STANDARD);
    snprintf(path, sizeof path, "%s/%s", scratch, home);
    cJSON_AddStringToObject(base, home_variable(), path);
    cJSON *started = host_application_environment(base, published, NULL, standard);
    CHECK(started != NULL);
    cJSON_Delete(standard);
    cJSON_Delete(published);
    cJSON_Delete(base);
    return started;
}

static const char *value_of(const cJSON *environment, const char *name) {
    return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, name));
}

static void expect_token(const char *variables, const char *home, const char *expected, const char *label) {
    cJSON *started = started_with(variables, home);
    cJSON *published = cJSON_Parse(PUBLISHED);
    cJSON *standard = cJSON_Parse(STANDARD);
    int hands = expected != NULL && strcmp(expected, "acme-placeholder") == 0;
    CHECK(host_is_handed_placeholder(started, published, standard) == hands);
    cJSON_Delete(standard);
    cJSON_Delete(published);
    check_text(value_of(started, "ACME_BASE_URL"), "http://127.0.0.1:40001", label);
    if (expected != NULL) {
        check_text(value_of(started, "ACME_AUTH_TOKEN"), expected, label);
    } else if (value_of(started, "ACME_AUTH_TOKEN") != NULL) {
        fprintf(stderr, "%s: expected no placeholder, got \"%s\"\n", label, value_of(started, "ACME_AUTH_TOKEN"));
        check_failures++;
    }
    cJSON_Delete(started);
}

static void a_login_variable_keeps_the_placeholder_out(void) {
    expect_token("{\"ACME_API_KEY\": \"sk-own\"}", "empty", NULL, "an api key");
    expect_token("{\"ACME_OAUTH_TOKEN\": \"own\"}", "empty", NULL, "an oauth token");
    expect_token("{\"ACME_API_KEY\": \"  \"}", "empty", "acme-placeholder", "a blank api key");
}

static void a_token_of_its_own_in_the_placeholder_variable_is_kept(void) {
    expect_token("{\"ACME_AUTH_TOKEN\": \"mine\"}", "empty", "mine", "another auth token");
    expect_token("{\"ACME_AUTH_TOKEN\": \" acme-placeholder \"}", "empty", "acme-placeholder",
                 "the placeholder itself");
}

static void an_account_the_state_file_records_keeps_the_placeholder_out(void) {
    make_folder("signed-in");
    write_state("signed-in", "{\"account\": {\"id\": \"1\"}}");
    make_folder("null-account");
    write_state("null-account", "{\"account\": null}");
    make_folder("no-account");
    write_state("no-account", "{\"theme\": \"dark\"}");
    expect_token("{}", "signed-in", NULL, "an account in the home");
    expect_token("{}", "null-account", "acme-placeholder", "a null account");
    expect_token("{}", "no-account", "acme-placeholder", "a state file without an account");
    expect_token("{}", "empty", "acme-placeholder", "no state file");
}

/** JSON cannot carry a lone backslash, so a Windows path is written with forward slashes, which Windows reads alike. */
static void forward_slashes(char *text) {
    for (; *text != '\0'; text++) {
        if (*text == '\\') {
            *text = '/';
        }
    }
}

static void the_configured_directory_replaces_the_home(void) {
    char variables[1400];
    snprintf(variables, sizeof variables, "{\"ACME_CONFIG_DIR\": \"%s/signed-in\"}", scratch);
    forward_slashes(variables);
    expect_token(variables, "empty", NULL, "an account in the configured directory");
    snprintf(variables, sizeof variables, "{\"ACME_CONFIG_DIR\": \"%s/no-account\"}", scratch);
    forward_slashes(variables);
    expect_token(variables, "signed-in", "acme-placeholder", "a configured directory hiding the home's account");
}

static void a_standard_without_a_proxy_hands_what_was_published(void) {
    cJSON *base = cJSON_Parse("{\"ACME_API_KEY\": \"sk-own\"}");
    cJSON *published = cJSON_Parse(PUBLISHED);
    cJSON *standard = cJSON_Parse("{\"application\": {}}");
    cJSON *started = host_application_environment(base, published, NULL, standard);
    check_text(value_of(started, "ACME_AUTH_TOKEN"), "acme-placeholder", "no proxy declared");
    cJSON_Delete(started);
    cJSON_Delete(standard);
    cJSON_Delete(published);
    cJSON_Delete(base);
}

/** The models a launch read from the front door's map are set over the user's own variables of the same name. */
static void the_models_the_launch_read_are_set_over_the_environment(void) {
    cJSON *base = cJSON_Parse("{\"ACME_MODEL\": \"mine\"}");
    cJSON *published = cJSON_Parse(PUBLISHED);
    cJSON *models = cJSON_Parse("{\"ACME_MODEL\": \"m-opus\", \"ACME_DEFAULT_OPUS_MODEL\": \"m-opus\"}");
    cJSON *standard = cJSON_Parse(STANDARD);
    cJSON *started = host_application_environment(base, published, models, standard);
    check_text(value_of(started, "ACME_MODEL"), "m-opus", "a model set over the user's own");
    check_text(value_of(started, "ACME_DEFAULT_OPUS_MODEL"), "m-opus", "a tier's model");
    check_text(value_of(started, "ACME_BASE_URL"), "http://127.0.0.1:40001", "the published address beside them");
    cJSON_Delete(started);
    cJSON_Delete(standard);
    cJSON_Delete(models);
    cJSON_Delete(published);
    cJSON_Delete(base);
}

int main(void) {
    snprintf(scratch, sizeof scratch, "%s/application-environment", RUNTIME_SCRATCH_PATH);
    make_folder("empty");
    a_login_variable_keeps_the_placeholder_out();
    a_token_of_its_own_in_the_placeholder_variable_is_kept();
    an_account_the_state_file_records_keeps_the_placeholder_out();
    the_configured_directory_replaces_the_home();
    a_standard_without_a_proxy_hands_what_was_published();
    the_models_the_launch_read_are_set_over_the_environment();
    return check_summary("application_environment_test");
}
