#include <stdio.h>
#include <string.h>

#include "check.h"
#include "paths.h"
#include "platform_key.h"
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
    "\"stateFile\": {\"directoryVariable\": \"ACME_CONFIG_DIR\", \"name\": \".acme.json\", \"member\": \"account\", "    \
    "\"keyMember\": \"key\"}, "                                                                                      \
    "\"tokenFile\": {\"directoryVariables\": [\"ACME_SECRET_DIR\", \"ACME_CONFIG_DIR\"], \"directory\": \".acme\", "    \
    "\"name\": \"tokens.json\", \"member\": \"own\", \"tokens\": [\"access\", \"refresh\"], \"notOn\": [\"%s\"]}}}}}"
#define PUBLISHED "{\"ACME_BASE_URL\": \"http://127.0.0.1:40001\", \"ACME_AUTH_TOKEN\": \"acme-placeholder\"}"

static char scratch[1024];
static char standard_text[1400];

static const char *home_variable(void) {
    return RUNTIME_HOST_IS_WINDOWS ? "USERPROFILE" : "HOME";
}

static void make_folder(const char *name) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", scratch, name);
    CHECK(spisor_make_directories(path) == SPISOR_OK);
}

static void write_file(const char *folder, const char *name, const char *content) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%s/%s", scratch, folder, name);
    FILE *file = fopen(path, "wb");
    CHECK(file != NULL);
    if (file != NULL) {
        fputs(content, file);
        fclose(file);
    }
}

static void write_state(const char *folder, const char *content) {
    write_file(folder, ".acme.json", content);
}

/** The operating system of this build as a platform key names it, or one it is not. */
static void write_standard(int is_on_this_system) {
    const char *key = runtime_platform_key();
    char system[32];
    snprintf(system, sizeof system, "%.*s", (int)strcspn(key, "-"), key);
    snprintf(standard_text, sizeof standard_text, STANDARD, is_on_this_system ? system : "another");
}

/** The environment the application starts with when the launcher's own one carries `variables`, its home `home`. */
static cJSON *started_with(const char *variables, const char *home) {
    char path[1200];
    cJSON *base = cJSON_Parse(variables);
    cJSON *published = cJSON_Parse(PUBLISHED);
    cJSON *standard = cJSON_Parse(standard_text);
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
    cJSON *standard = cJSON_Parse(standard_text);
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

#define EMPTIED "{\"own\": {\"access\": \"\", \"refresh\": \"\", \"ends\": 0}, \"other\": {\"access\": \"x\"}}"
#define ACCOUNT "{\"account\": {\"id\": \"1\"}}"

/** The application empties its tokens once a renewal is refused, and keeps the account. */
static void an_account_whose_tokens_were_emptied_is_no_login(void) {
    make_folder("emptied/.acme");
    write_state("emptied", ACCOUNT);
    write_file("emptied", ".acme/tokens.json", EMPTIED);
    expect_token("{}", "emptied", "acme-placeholder", "emptied tokens");
    expect_token("{\"ACME_API_KEY\": \"sk-own\"}", "emptied", NULL, "an api key beside emptied tokens");
    write_state("emptied", "{\"account\": {\"id\": \"1\"}, \"key\": \"sk-own\"}");
    expect_token("{}", "emptied", NULL, "a key the state file records beside emptied tokens");
}

static void an_account_is_a_login_unless_its_tokens_are_known_to_be_gone(void) {
    static const char *const FILES[] = {
        "{\"own\": {\"access\": \"a\", \"refresh\": \"r\"}}", "{\"own\": {\"access\": \"\", \"refresh\": \"r\"}}",
        "{\"own\": {\"access\": \"a\", \"refresh\": \"\"}}",  "{\"own\": {\"access\": \"\"}}",
        "{\"own\": {}}", "{\"own\": null}", "{}", "[]", "", "{\"own\": {\"access\": \"\", \"refresh\": \"\"}",
    };
    make_folder("doubtful/.acme");
    write_state("doubtful", ACCOUNT);
    expect_token("{}", "doubtful", NULL, "no token file");
    for (size_t index = 0; index < sizeof FILES / sizeof *FILES; index++) {
        write_file("doubtful", ".acme/tokens.json", FILES[index]);
        expect_token("{}", "doubtful", NULL, FILES[index]);
    }
}

/** Where the application asks a keychain first, a file it left behind says nothing. */
static void a_token_file_is_not_read_on_a_system_the_standard_excepts(void) {
    write_state("emptied", ACCOUNT);
    write_standard(1);
    expect_token("{}", "emptied", NULL, "emptied tokens on an excepted system");
    write_standard(0);
}

static void a_configured_directory_replaces_the_token_file_of_the_home(void) {
    char variables[2800];
    make_folder("configured");
    write_state("configured", ACCOUNT);
    write_file("configured", "tokens.json", EMPTIED);
    snprintf(variables, sizeof variables, "{\"ACME_CONFIG_DIR\": \"%s/configured\"}", scratch);
    forward_slashes(variables);
    expect_token(variables, "empty", "acme-placeholder", "emptied tokens in the configured directory");
    snprintf(variables, sizeof variables, "{\"ACME_CONFIG_DIR\": \"%s/configured\", \"ACME_SECRET_DIR\": \"%s/empty\"}", scratch,
             scratch);
    forward_slashes(variables);
    expect_token(variables, "empty", NULL, "emptied tokens where the application looks no more");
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
    cJSON *models = cJSON_Parse("{\"ACME_MODEL\": \"m-prime\", \"ACME_DEFAULT_PRIME_MODEL\": \"m-prime\"}");
    cJSON *standard = cJSON_Parse(standard_text);
    cJSON *started = host_application_environment(base, published, models, standard);
    check_text(value_of(started, "ACME_MODEL"), "m-prime", "a model set over the user's own");
    check_text(value_of(started, "ACME_DEFAULT_PRIME_MODEL"), "m-prime", "a tier's model");
    check_text(value_of(started, "ACME_BASE_URL"), "http://127.0.0.1:40001", "the published address beside them");
    cJSON_Delete(started);
    cJSON_Delete(standard);
    cJSON_Delete(models);
    cJSON_Delete(published);
    cJSON_Delete(base);
}

static cJSON *variables_of(const char *front_door_json, const char *standard_json, cJSON **refusal) {
    cJSON *front_door = front_door_json == NULL ? NULL : cJSON_Parse(front_door_json);
    cJSON *registration = cJSON_Parse("{\"frontDoor\": \"quill\"}");
    cJSON *standard = cJSON_Parse(standard_json);
    cJSON *variables = host_front_door_variables(front_door, registration, standard, refusal);
    cJSON_Delete(standard);
    cJSON_Delete(registration);
    cJSON_Delete(front_door);
    return variables;
}

#define PROXY(prefix)                                                                                               \
    "{\"application\": {\"proxy\": {\"baseUrlVariable\": \"WHERE\", "                                                \
    "\"placeholder\": {\"variable\": \"TOKEN\", \"authorizationPrefix\": \"" prefix "\"}}}}"
#define SERVED "{\"address\": \"http://quill\", \"authorization\": \"Acme one\"}"

static void expect_variables(const char *front_door, const char *standard, const char *where, const char *token) {
    cJSON *refusal = NULL;
    cJSON *variables = variables_of(front_door, standard, &refusal);
    CHECK(refusal == NULL && cJSON_GetArraySize(variables) == (where == NULL ? 0 : 2));
    if (where != NULL) {
        check_text(value_of(variables, "WHERE"), where, standard);
        check_text(value_of(variables, "TOKEN"), token, standard);
    }
    cJSON_Delete(variables);
}

/** What the application writes before its token is its own affair, so the front door only says the whole. */
static void a_front_door_is_handed_under_the_names_the_application_reads(void) {
    expect_variables(SERVED, PROXY("Acme "), "http://quill", "one");
    expect_variables(SERVED, PROXY(""), "http://quill", "Acme one");
    expect_variables(SERVED, "{\"application\": {}}", NULL, NULL);
    expect_variables(NULL, PROXY("Acme "), NULL, NULL);
}

static void a_front_door_that_accepts_no_token_the_application_can_write_is_refused(void) {
    static const char *const FRONT_DOORS[] = {"{\"address\": \"http://quill\"}",
                                              "{\"address\": \"http://quill\", \"authorization\": \"Other one\"}",
                                              "{\"address\": \"http://quill\", \"authorization\": \"Acme \"}",
                                              "{\"address\": \"http://quill\", \"authorization\": \"Acme  one\"}"};
    for (size_t index = 0; index < sizeof FRONT_DOORS / sizeof FRONT_DOORS[0]; index++) {
        cJSON *refusal = NULL;
        CHECK(variables_of(FRONT_DOORS[index], PROXY("Acme "), &refusal) == NULL);
        const char *message = value_of(refusal, "message");
        CHECK(message != NULL && strstr(message, "quill accepts no authorization that begins with \"Acme \"") != NULL);
        check_text(value_of(refusal, "fix"), "set the authorization that quill accepts to \"Acme \" followed by a token",
                   FRONT_DOORS[index]);
        cJSON_Delete(refusal);
    }
}

static void a_refused_authorization_names_the_setting_that_holds_it(void) {
    cJSON *refusal = NULL;
    CHECK(variables_of("{\"address\": \"http://quill\", \"authorization\": \"one\", \"authorizationSetting\": \"door.token\"}",
                       PROXY("Acme "), &refusal) == NULL);
    check_text(value_of(refusal, "fix"), "set door.token of quill to \"Acme \" followed by a token", "the setting to change");
    cJSON_Delete(refusal);
}

int main(void) {
    snprintf(scratch, sizeof scratch, "%s/application-environment", RUNTIME_SCRATCH_PATH);
    make_folder("empty");
    write_standard(0);
    a_front_door_is_handed_under_the_names_the_application_reads();
    a_front_door_that_accepts_no_token_the_application_can_write_is_refused();
    a_refused_authorization_names_the_setting_that_holds_it();
    a_login_variable_keeps_the_placeholder_out();
    a_token_of_its_own_in_the_placeholder_variable_is_kept();
    an_account_the_state_file_records_keeps_the_placeholder_out();
    the_configured_directory_replaces_the_home();
    an_account_whose_tokens_were_emptied_is_no_login();
    an_account_is_a_login_unless_its_tokens_are_known_to_be_gone();
    a_token_file_is_not_read_on_a_system_the_standard_excepts();
    a_configured_directory_replaces_the_token_file_of_the_home();
    a_standard_without_a_proxy_hands_what_was_published();
    the_models_the_launch_read_are_set_over_the_environment();
    return check_summary("application_environment_test");
}
