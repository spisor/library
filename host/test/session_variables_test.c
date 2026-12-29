#include <stdio.h>
#include <string.h>

#include "check.h"
#include "launch_environment.h"
#include "launch_note.h"
#include "session_compaction.h"
#include "session_variables.h"

/**
 * @file
 * What a launch adds to its application's environment for a session: nothing without a provider and a mapped model, and
 * never over a variable the user set.
 */

#define STANDARD                                                                                                     \
    "{\"application\": {\"label\": \"Acme\", \"proxy\": {\"baseUrlVariable\": \"ACME_URL\", \"providerCapability\": \"acme.provider\", " \
    "\"modelVariables\": {\"listing\": \"/models\", \"beside\": {\"ACME_START\": \"big\"}, "                                                 \
    "\"window\": {\"variable\": \"ACME_WINDOW\", \"member\": \"size\", "                 \
    "\"assumed\": 60000, \"stateAs\": \"at its provider\", \"usableFrom\": 45000, \"output\": {\"variable\": \"ACME_REPLY\", \"member\": \"reply\", \"below\": 100000, "           \
    "\"share\": 0.25, \"most\": 20000}}}, "               \
    "\"sessionVariables\": {\"default\": %s, \"variables\": {\"ACME_QUIET\": \"1\", \"ACME_STILL\": \"yes\"}, \"onlyWithPlaceholder\": [\"ACME_STILL\"]}}}}"
#define FRONT_DOOR "http://127.0.0.1:9"
#define MAPPED "[\"m\"]"

typedef struct launch_case {
    const char *environment;
    const char *mapped;
    int has_provider;
    const char *settings;
    const char *by_default;
    int has_own_login;
} launch_case;

static void expect_started(launch_case given, const char *expected_json, int expected_warnings, const char *label) {
    char standard_json[1024];
    snprintf(standard_json, sizeof standard_json, STANDARD, given.by_default);
    cJSON *environment = cJSON_Parse(given.environment);
    cJSON *mapped = cJSON_Parse(given.mapped);
    cJSON *settings = cJSON_Parse(given.settings);
    cJSON *standard = cJSON_Parse(standard_json);
    cJSON *warnings = cJSON_CreateArray();
    cJSON *expected = cJSON_Parse(expected_json);
    session_models models = {mapped, "m", 0, NULL, 0, 0, 0, NULL, NULL};
    session_facts facts = {&models, NULL, {NULL, NULL}, given.has_provider ? FRONT_DOOR : NULL, given.has_provider, settings,
                           !given.has_own_login};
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
    cJSON_Delete(environment);
}

static void a_session_with_no_provider_and_nothing_mapped_keeps_what_the_user_has(void) {
    expect_started((launch_case){"{\"MINE\": \"1\"}", "[]", 0, "{}", "true", 0}, "{\"MINE\": \"1\"}", 0, "bare session");
}

static void a_mapped_model_alone_adds_only_what_stands_beside_the_models(void) {
    expect_started((launch_case){"{}", MAPPED, 0, "{}", "true", 0},
                   "{\"ACME_START\": \"big\"}", 0, "mapped with no provider");
}

static void a_provider_adds_the_session_variables_as_their_default_says(void) {
    expect_started((launch_case){"{}", "[]", 1, "{}", "true", 0}, "{\"ACME_QUIET\": \"1\", \"ACME_STILL\": \"yes\"}", 0,
                   "on by default");
    expect_started((launch_case){"{}", "[]", 1, "{}", "false", 0}, "{}", 0, "off by default");
}

static void each_session_variable_has_a_setting_of_its_own(void) {
    expect_started((launch_case){"{}", "[]", 1, "{\"variables\": {\"ACME_QUIET\": false}}", "true", 0},
                   "{\"ACME_STILL\": \"yes\"}", 0, "one switched off");
    expect_started((launch_case){"{}", "[]", 1, "{\"variables\": {\"ACME_QUIET\": true}}", "false", 0},
                   "{\"ACME_QUIET\": \"1\"}", 0, "one switched on");
    expect_started((launch_case){"{}", "[]", 1, "{\"variables\": {\"ACME_QUIET\": \"false\"}}", "true", 0},
                   "{\"ACME_QUIET\": \"1\", \"ACME_STILL\": \"yes\"}", 1, "a setting that is no switch");
}

static void a_variable_can_hold_by_default_only_without_a_login_of_the_applications_own(void) {
    expect_started((launch_case){"{}", "[]", 1, "{}", "true", 1}, "{\"ACME_QUIET\": \"1\"}", 0, "a login of its own");
    expect_started((launch_case){"{}", "[]", 1, "{\"variables\": {\"ACME_STILL\": true}}", "true", 1},
                   "{\"ACME_QUIET\": \"1\", \"ACME_STILL\": \"yes\"}", 0, "a login of its own, switched on");
    expect_started((launch_case){"{}", "[]", 1, "{\"variables\": {\"ACME_STILL\": false}}", "true", 0},
                   "{\"ACME_QUIET\": \"1\"}", 0, "no login, switched off");
    expect_started((launch_case){"{}", "[]", 1, "{}", "false", 0}, "{}", 0, "no login, everything off by default");
}

static void a_variable_the_user_set_stands_even_when_it_is_empty(void) {
    const char *own = "{\"ACME_START\": \"mine\", \"ACME_WINDOW\": \"200000\", \"ACME_QUIET\": \"\", "
                      "\"ACME_STILL\": \"0\"}";
    expect_started((launch_case){own, MAPPED, 1, "{}", "true", 0}, own, 0, "the user's own values");
}

static void a_front_door_that_lists_nothing_leaves_the_assumed_window(void) {
    expect_started((launch_case){"{}", MAPPED, 1, "{}", "false", 0},
                   "{\"ACME_START\": \"big\", \"ACME_WINDOW\": \"60000\", \"ACME_REPLY\": \"15000\"}", 1,
                   "no listing");
}

/** What is added when a front door lists the mapped model `m` as `model_json` says, over what the user set in `own`. */
static void expect_limits(const char *model_json, const char *own, const char *expected, const char *warned) {
    char listing_json[256];
    char environment_json[256];
    char standard_json[1024];
    snprintf(listing_json, sizeof listing_json, "{\"data\": [%s]}", model_json);
    snprintf(environment_json, sizeof environment_json, "{\"ACME_START\": \"\"%s}", own);
    snprintf(standard_json, sizeof standard_json, STANDARD, "false");
    cJSON *listing = cJSON_Parse(listing_json);
    cJSON *known = cJSON_Parse("{\"m\": {\"window\": 80000, \"output\": 9000}}");
    cJSON *environment = cJSON_Parse(environment_json);
    cJSON *standard = cJSON_Parse(standard_json);
    cJSON *mapped = cJSON_Parse(MAPPED);
    cJSON *warnings = cJSON_CreateArray();
    session_models models = {mapped, "m", 0, NULL, 0, 0, 0, NULL, NULL};
    session_facts facts = {&models, "the map", {listing, known}, FRONT_DOOR, 1, NULL, 1};
    char added[128];
    CHECK(host_add_session_variables(environment, standard, &facts, warnings));
    const char *window = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, "ACME_WINDOW"));
    const char *reply = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, "ACME_REPLY"));
    const char *warning = cJSON_GetStringValue(cJSON_GetArrayItem(warnings, 0));
    snprintf(added, sizeof added, "%s %s", window == NULL ? "none" : window, reply == NULL ? "none" : reply);
    check_text(added, expected, model_json);
    CHECK(cJSON_GetArraySize(warnings) == (warned == NULL ? 0 : 1));
    CHECK(warned == NULL || (warning != NULL && check_text(warning, warned, model_json)));
    cJSON_Delete(warnings);
    cJSON_Delete(mapped);
    cJSON_Delete(standard);
    cJSON_Delete(environment);
    cJSON_Delete(known);
    cJSON_Delete(listing);
}

/** The variable for the reply would hold for the application's own model on the user's login too. */
static void the_own_login_is_told_of_no_shorter_reply(void) {
    cJSON *own_login = cJSON_Parse("{\"little\": []}");
    cJSON *listing = cJSON_Parse("{\"data\": [{\"id\": \"m\", \"size\": 50000, \"reply\": 9000}]}");
    char standard_json[1024];
    snprintf(standard_json, sizeof standard_json, STANDARD, "false");
    cJSON *standard = cJSON_Parse(standard_json);
    cJSON *mapped = cJSON_Parse(MAPPED);
    cJSON *environment = cJSON_CreateObject();
    cJSON *warnings = cJSON_CreateArray();
    session_models models = {mapped, "m", 0, NULL, 0, 0, 0, own_login, NULL};
    session_facts facts = {&models, "the map", {listing, NULL}, FRONT_DOOR, 1, NULL, 1};
    CHECK(host_add_session_variables(environment, standard, &facts, warnings));
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, "ACME_WINDOW")), "50000", "the window");
    CHECK(cJSON_GetObjectItemCaseSensitive(environment, "ACME_REPLY") == NULL);
    cJSON_Delete(warnings);
    cJSON_Delete(environment);
    cJSON_Delete(mapped);
    cJSON_Delete(standard);
    cJSON_Delete(listing);
    cJSON_Delete(own_login);
}

static void a_small_window_leaves_room_by_a_shorter_reply(void) {
    expect_limits("{\"id\": \"m\", \"size\": 64000}", "", "64000 16000", NULL);
    expect_limits("{\"id\": \"m\", \"size\": 64000, \"reply\": 8192}", "", "64000 8192", NULL);
    expect_limits("{\"id\": \"m\", \"size\": 64000, \"reply\": 60000}", "", "64000 16000", NULL);
    expect_limits("{\"id\": \"m\", \"size\": 99999}", "", "99999 20000", NULL);
    expect_limits("{\"id\": \"m\", \"size\": 100000, \"reply\": 8192}", "", "100000 none", NULL);
}

static void a_window_nobody_states_is_assumed_and_the_reply_follows_it(void) {
    const char *warning = "the provider of m does not say how large its context is, so 60000 tokens are "
                          "assumed: state the real size at its provider, or set ACME_WINDOW";
    expect_limits("{\"id\": \"m\"}", "", "60000 15000", warning);
    expect_limits("{\"id\": \"m\", \"size\": 0, \"reply\": 0}", "", "60000 15000", warning);
    expect_limits("{\"id\": \"m\"}", ", \"ACME_WINDOW\": \"32000\"", "32000 8000", NULL);
}

static void the_users_own_limits_stand_and_their_window_still_shortens_the_reply(void) {
    const char *large = "{\"id\": \"m\", \"size\": 200000}";
    expect_limits("{\"id\": \"m\", \"size\": 64000}", ", \"ACME_REPLY\": \"5\"", "64000 5", NULL);
    expect_limits(large, ", \"ACME_WINDOW\": \"32000\"", "32000 8000", NULL);
    expect_limits(large, ", \"ACME_WINDOW\": \"64k\"", "64k 16000", NULL);
    expect_limits(large, ", \"ACME_WINDOW\": \"64K\"", "64K 16000", NULL);
    expect_limits(large, ", \"ACME_WINDOW\": \"1m\"", "1m none", NULL);
    expect_limits(large, ", \"ACME_WINDOW\": \"64kb\"", "64kb none", NULL);
    expect_limits(large, ", \"ACME_WINDOW\": \"k\"", "k none", NULL);
}

static void a_model_too_small_to_use_is_named(void) {
    expect_limits("{\"id\": \"m\", \"size\": 32000}", "", "32000 8000",
                  "m has a context of 32000 tokens, too small for Acme, which will drop most of the conversation at "
                  "nearly every turn");
    expect_limits("{\"id\": \"m\", \"size\": 45000}", "", "45000 11250", NULL);
}

/** A slow provider's model keeps the size it had, and says that rather than that nobody states one. */
static void a_model_not_listed_yet_counts_as_at_an_earlier_start(void) {
    expect_limits("", "", "80000 9000",
                  "no provider has listed m so far, so its context counts as the 80000 tokens it had at an "
                  "earlier start");
}

/** What is said where nobody mapped anything and the models `ids` answer the tiers, the application's own too with has_own. */
static void expect_unmapped(const char *ids, int has_own, const char *expected, const char *const *warned, size_t count) {
    char standard_json[1024];
    char added[128];
    snprintf(standard_json, sizeof standard_json, STANDARD, "false");
    cJSON *standard = cJSON_Parse(standard_json);
    cJSON *listing = cJSON_Parse("{\"data\": [{\"id\": \"large\", \"size\": 1000000}, {\"id\": \"twin\", \"size\": 1000000}, {\"id\": \"middle\", \"size\": 200000}, "
                                 "{\"id\": \"little\", \"size\": 32000, \"reply\": 2048}]}");
    cJSON *environment = cJSON_CreateObject();
    cJSON *warnings = cJSON_CreateArray();
    session_models models = {cJSON_Parse(ids), NULL, has_own, NULL, 0, 0, 0, NULL, NULL};
    session_facts facts = {&models, "the setting map of door", {listing, NULL}, FRONT_DOOR, 1, NULL, 1};
    CHECK(host_add_session_variables(environment, standard, &facts, warnings));
    const char *reply = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, "ACME_REPLY"));
    snprintf(added, sizeof added, "%s %s", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, "ACME_WINDOW")),
             reply == NULL ? "none" : reply);
    check_text(added, expected, ids);
    CHECK(cJSON_GetArraySize(warnings) == (int)count);
    for (size_t index = 0; index < count; index++) {
        check_text(cJSON_GetStringValue(cJSON_GetArrayItem(warnings, (int)index)), warned[index], ids);
    }
    cJSON_Delete(models.ids);
    cJSON_Delete(warnings);
    cJSON_Delete(environment);
    cJSON_Delete(listing);
    cJSON_Delete(standard);
}

/** With one size there is nothing to choose between, so nothing is said. */
static void a_model_nobody_mapped_that_shrinks_the_session_is_named_with_where_to_choose(void) {
    const char *warned[2] = {"little has a context of 32000 tokens, too small for Acme, which will drop most of the "
                             "conversation at nearly every turn",
                             "little sets the limits of this whole session, a context of 32000 tokens and shorter replies, "
                             "though nobody mapped it, because nothing is mapped and it is the smallest model that answers: to choose, map a tier in the setting "
                             "map of door"};
    expect_unmapped("[\"large\", \"little\"]", 0, "32000 2048", warned, 2);
    expect_unmapped("[\"little\"]", 1, "32000 2048", warned, 2);
    expect_unmapped("[\"little\"]", 0, "32000 2048", warned, 1);
    expect_unmapped("[\"large\", \"twin\"]", 0, "1000000 none", NULL, 0);
    expect_unmapped("[\"large\"]", 1, "1000000 none", NULL, 0);
    const char *context[1] = {"middle sets the limits of this whole session, a context of 200000 tokens, though nobody mapped "
                              "it, because nothing is mapped and it is the smallest model that answers: to choose, map a tier "
                              "in the setting map of door"};
    expect_unmapped("[\"large\", \"middle\"]", 0, "200000 none", context, 1);
}

/** Limits where nothing is mapped and `late` may still join; assumes for nothing known of what it offers. */
static void expect_open(const char *ids, int assumes, const char *expected) {
    char standard_json[1024];
    char added[128];
    snprintf(standard_json, sizeof standard_json, STANDARD, "false");
    cJSON *standard = cJSON_Parse(standard_json);
    cJSON *listing = cJSON_Parse("{\"data\": [{\"id\": \"large\", \"size\": 1000000}, {\"id\": \"little\", \"size\": 50000}]}");
    cJSON *environment = cJSON_CreateObject();
    cJSON *warnings = cJSON_CreateArray();
    session_models models = {cJSON_Parse(ids), NULL, 0, "late", 1, 0, assumes, NULL, NULL};
    session_facts facts = {&models, "the setting map of door", {listing, NULL}, FRONT_DOOR, 1, NULL, 1};
    CHECK(host_add_session_variables(environment, standard, &facts, warnings));
    const char *start = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, "ACME_START"));
    const char *window = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, "ACME_WINDOW"));
    snprintf(added, sizeof added, "%s %s", start == NULL ? "none" : start, window == NULL ? "none" : window);
    check_text(added, expected, ids);
    CHECK(cJSON_GetArraySize(warnings) == 0);
    cJSON_Delete(models.ids);
    cJSON_Delete(warnings);
    cJSON_Delete(environment);
    cJSON_Delete(listing);
    cJSON_Delete(standard);
}

static void what_a_late_provider_offers_counts_with_the_assumed_window_until_it_is_known(void) {
    expect_open("[]", 1, "big 60000");
    expect_open("[\"large\"]", 1, "big 60000");
    expect_open("[\"little\"]", 1, "big 50000");
    expect_open("[\"large\"]", 0, "big 1000000");
}

#define COMPACTING                                                                                                    \
    "{\"application\": {\"label\": \"Acme\", \"proxy\": {\"modelVariables\": {\"listing\": \"/models\", "                \
    "\"window\": {\"variable\": \"ACME_WINDOW\", \"member\": \"size\", \"assumed\": 60000, "                               \
    "\"output\": {\"variable\": \"ACME_REPLY\", \"member\": \"reply\", \"below\": 1, \"share\": 0.25, \"most\": 1}, "      \
    "\"compaction\": {\"variable\": \"ACME_SHORTEN\", \"least\": 100000, \"kept\": 33000, \"unneededFrom\": 400000, "    \
    "\"percentVariable\": \"ACME_PERCENT\", \"percentKept\": 20000}}}}}}"
#define TOLD(id, tokens)                                                                                              \
    "Acme shortens a conversation on your own login once it holds about " tokens " tokens, so that " id " can take "  \
    "over from it: for longer ones put a model with a larger context there, or set ACME_SHORTEN yourself"

/**
 * Expects the window and the percentage the application is to shorten its conversations at, and what the user reads, with
 * the models of `own_login`, {slot: ids}, beside the own login; the front door lists every one of them.
 */
static void expect_shortened(const char *own_login_json, const char *environment_json, const char *expected, const char *warned) {
    cJSON *own_login = cJSON_Parse(own_login_json);
    cJSON *environment = cJSON_Parse(environment_json);
    cJSON *standard = cJSON_Parse(COMPACTING);
    cJSON *mapped = cJSON_Parse("[\"tiny\", \"small\", \"brief\", \"even\", \"huge\"]");
    cJSON *listing = cJSON_Parse("{\"data\": [{\"id\": \"tiny\", \"size\": 8000}, {\"id\": \"small\", \"size\": 65536}, "
                                 "{\"id\": \"brief\", \"size\": 131072, \"reply\": 8192}, {\"id\": \"even\", \"size\": 200000}, "
                                 "{\"id\": \"huge\", \"size\": 1000000}]}");
    cJSON *warnings = cJSON_CreateArray();
    session_models models = {mapped, "even", 0, NULL, 0, 0, 0, own_login, NULL};
    session_facts facts = {&models, "the map", {listing, NULL}, FRONT_DOOR, 1, NULL, 0};
    char added[128];
    CHECK(standard != NULL && listing != NULL && host_add_compaction(environment, standard, &facts, warnings));
    const char *window = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, "ACME_SHORTEN"));
    const char *percent = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, "ACME_PERCENT"));
    const char *warning = cJSON_GetStringValue(cJSON_GetArrayItem(warnings, 0));
    snprintf(added, sizeof added, "%s %s", window == NULL ? "none" : window, percent == NULL ? "none" : percent);
    check_text(added, expected, own_login_json);
    check_text(warning == NULL ? "nothing" : warning, warned, own_login_json);
    cJSON_Delete(warnings);
    cJSON_Delete(listing);
    cJSON_Delete(mapped);
    cJSON_Delete(standard);
    cJSON_Delete(environment);
    cJSON_Delete(own_login);
}

static void a_conversation_on_the_own_login_stays_short_enough_for_who_takes_over(void) {
    expect_shortened("{\"prime\": [\"even\"]}", "{}", "170000 none", TOLD("even", "137000"));
    expect_shortened("{\"prime\": [\"brief\"]}", "{}", "142880 none", TOLD("brief", "109000"));
    expect_shortened("{\"prime\": [\"small\"]}", "{}", "100000 45", TOLD("small", "36000"));
    expect_shortened("{\"prime\": [\"huge\", \"even\"], \"swift\": [\"brief\"]}", "{}", "142880 none", TOLD("brief", "109000"));
    expect_shortened("{\"prime\": [\"tiny\"]}", "{}", "100000 1", TOLD("tiny", "1"));
}

static void nothing_shortens_a_conversation_that_needs_it_not(void) {
    expect_shortened("{}", "{}", "none none", "nothing");
    expect_shortened("{\"prime\": []}", "{}", "none none", "nothing");
    expect_shortened("{\"prime\": [\"huge\"]}", "{}", "none none", "nothing");
    expect_shortened("{\"prime\": [\"small\"]}", "{\"ACME_SHORTEN\": \"900000\"}", "900000 none", "nothing");
    expect_shortened("{\"prime\": [\"small\"]}", "{\"ACME_PERCENT\": \"30\"}", "100000 30", TOLD("small", "24000"));
    expect_shortened("{\"prime\": [\"small\"]}", "{\"ACME_PERCENT\": \"70\"}", "100000 70",
                     "a conversation on your own login can outgrow small, which then cannot take over from it, as you set "
                     "ACME_PERCENT: set it to 45 or less, or put a model with a larger context there");
    expect_shortened("{\"prime\": [\"even\"]}", "{\"ACME_PERCENT\": \"50\"}", "170000 50", TOLD("even", "75000"));
}

/** The application told of no front door would send each prompt to its own service, whatever the user chose. */
static void an_application_is_not_started_without_its_front_doors_address(void) {
    char standard_json[1024];
    snprintf(standard_json, sizeof standard_json, STANDARD, "true");
    runtime_launch_place place = {cJSON_CreateObject(), "no-portable", "no-state", "no-cache"};
    loader_start loader = {cJSON_CreateObject(), cJSON_CreateArray(), cJSON_Parse(standard_json), NULL};
    launch_session session = {.place = &place, .loader_id = "acme-loader", .published = cJSON_CreateObject(),
                              .is_front_missing = 1};
    launch_models models;
    cJSON *refusal = NULL;
    cJSON *environment = host_launch_environment(&session, &loader, &models, &refusal);
    const char *message = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(refusal, "message"));
    CHECK(environment == NULL && message != NULL && strstr(message, "front door of acme-loader is not running") != NULL);
    host_end_launch_models(&models);
    cJSON_Delete(environment);
    cJSON_Delete(refusal);
    cJSON_Delete(session.published);
    cJSON_Delete(loader.standard);
    cJSON_Delete(loader.plugins);
    cJSON_Delete(loader.registration);
    cJSON_Delete(place.environment);
}

#define GUARDED_STANDARD                                                                                               \
    "{\"application\": {\"label\": \"Acme\", \"proxy\": {\"baseUrlVariable\": \"ACME_URL\", "                         \
    "\"placeholder\": {\"variable\": \"ACME_TOKEN\", \"authorizationPrefix\": \"Bearer \"}, "                         \
    "\"ownLogin\": {\"variables\": [\"ACME_KEY\"]}}}}"

static void hear(void *context, const char *line, const char *fix, int is_passing) {
    (void)is_passing;
    cJSON_AddItemToArray(context, cJSON_CreateString(line));
    CHECK(fix != NULL && fix[0] != 0);
}

/** The environment a launch hands on from environment_json, as a session keeps it, freed; what it said is added to said. */
static cJSON *handed_from(const char *environment_json, cJSON *said) {
    cJSON *found = cJSON_Parse(environment_json);
    runtime_launch_place place = {runtime_users_environment(found), "no-portable", "no-state", "no-cache"};
    loader_start loader = {cJSON_CreateObject(), cJSON_CreateObject(), cJSON_Parse(GUARDED_STANDARD), NULL};
    runtime_caller caller = {said, hear, NULL};
    launch_session session = {.place = &place, .loader_id = "acme-loader", .caller = &caller,
                              .published = cJSON_Parse("{\"address\": \"" FRONT_DOOR "\", \"authorization\": \"Bearer inner\"}")};
    launch_models models;
    cJSON *refusal = NULL;
    session.told_before = cJSON_CreateArray();
    cJSON *environment = host_launch_environment(&session, &loader, &models, &refusal);
    CHECK(environment != NULL && refusal == NULL);
    host_end_launch_models(&models);
    cJSON_Delete(refusal);
    cJSON_Delete(session.told_before);
    cJSON_Delete(session.published);
    cJSON_Delete(loader.standard);
    cJSON_Delete(loader.plugins);
    cJSON_Delete(loader.registration);
    cJSON_Delete(place.environment);
    cJSON_Delete(found);
    return environment;
}

static int says(const cJSON *said, const char *text) {
    const cJSON *line;
    cJSON_ArrayForEach(line, said) {
        if (strstr(line->valuestring, text) != NULL) {
            return 1;
        }
    }
    return 0;
}

static void a_launch_notes_no_token(void) {
    cJSON *said = cJSON_CreateArray();
    cJSON *environment = handed_from("{\"HOME\": \"/me\"}", said);
    const char *note = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, "SPISOR_LAUNCH"));
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, "ACME_TOKEN")), "inner", "the token");
    CHECK(note != NULL && strstr(note, "ACME_TOKEN") != NULL && strstr(note, "inner") == NULL);
    CHECK(!says(said, "ACME_TOKEN") && !says(said, "ACME_KEY"));
    cJSON_Delete(environment);
    cJSON_Delete(said);
}

/** An address of the user's own may have a login in it, whatever this front door asks for. */
static void a_launch_notes_no_login_of_the_address_it_replaced(void) {
    cJSON *said = cJSON_CreateArray();
    cJSON *environment = handed_from("{\"ACME_URL\": \"https://me:users-password@gateway.invalid\"}", said);
    const char *note = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, "SPISOR_LAUNCH"));
    CHECK(note != NULL && strstr(note, "ACME_URL") != NULL && strstr(note, "users-password") == NULL);
    cJSON_Delete(environment);
    cJSON_Delete(said);
}

#define AROUND(token)                                                                                                  \
    "{\"ACME_KEY\": \"\", \"ACME_TOKEN\": \"" token "\", \"SPISOR_LAUNCH\": \"{\\\"loader\\\":\\\"other-loader\\\","      \
    "\\\"changed\\\":{\\\"ACME_KEY\\\":{\\\"secret\\\":true},\\\"ACME_TOKEN\\\":{\\\"secret\\\":true}}}\"}"

/** Else the user looks for their own key in an application that never got it back. */
static void a_launch_inside_another_says_which_secrets_stay_as_that_one_left_them(void) {
    cJSON *said = cJSON_CreateArray();
    cJSON *environment = handed_from(AROUND("outer"), said);
    CHECK(says(said, "ACME_KEY stays") && says(said, "ACME_TOKEN stays"));
    cJSON_Delete(environment);
    cJSON_Delete(said);
    said = cJSON_CreateArray();
    environment = handed_from(AROUND("inner"), said);
    CHECK(says(said, "ACME_KEY stays") && !says(said, "ACME_TOKEN stays"));
    cJSON_Delete(environment);
    cJSON_Delete(said);
}

/** The other loader's secret is in a variable this one knows nothing of, and its own application's environment. */
static void a_launch_inside_another_notes_no_secret_of_that_one(void) {
    cJSON *said = cJSON_CreateArray();
    cJSON *environment = handed_from(
        "{\"ACME_TOKEN\": \"outer\", \"OTHER_URL\": \"http://127.0.0.1:1/outer-secret\", \"SPISOR_LAUNCH\": \"{\\\"loader\\\":"
        "\\\"other-loader\\\",\\\"changed\\\":{\\\"OTHER_URL\\\":{\\\"secret\\\":true}}}\"}", said);
    const char *note = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, "SPISOR_LAUNCH"));
    CHECK(note != NULL && strstr(note, "\"OTHER_URL\":{\"secret\":true}") != NULL);
    CHECK(note != NULL && strstr(note, "outer-secret") == NULL && strstr(note, "acme-loader") != NULL);
    CHECK(says(said, "OTHER_URL stays"));
    cJSON_Delete(environment);
    cJSON_Delete(said);
}

static void a_launch_inside_one_whose_note_cannot_be_read_says_so_and_notes_no_value(void) {
    cJSON *said = cJSON_CreateArray();
    cJSON *environment = handed_from("{\"ACME_URL\": \"http://127.0.0.1:1/outer-secret\", \"SPISOR_LAUNCH\": \"{\"}", said);
    const char *note = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, "SPISOR_LAUNCH"));
    CHECK(note != NULL && strstr(note, "\"set\"") == NULL && strstr(note, "\"before\"") == NULL);
    CHECK(says(said, "the note in SPISOR_LAUNCH of the application around this one cannot be read"));
    char *inside = cJSON_PrintUnformatted(environment);
    cJSON *said_inside = cJSON_CreateArray();
    cJSON_Delete(handed_from(inside, said_inside));
    CHECK(!says(said_inside, "cannot be read"));
    cJSON_free(inside);
    cJSON_Delete(said_inside);
    cJSON_Delete(environment);
    cJSON_Delete(said);
}

int main(void) {
    a_launch_inside_one_whose_note_cannot_be_read_says_so_and_notes_no_value();
    a_launch_inside_another_notes_no_secret_of_that_one();
    a_launch_notes_no_token();
    a_launch_notes_no_login_of_the_address_it_replaced();
    a_launch_inside_another_says_which_secrets_stay_as_that_one_left_them();
    an_application_is_not_started_without_its_front_doors_address();
    the_own_login_is_told_of_no_shorter_reply();
    a_conversation_on_the_own_login_stays_short_enough_for_who_takes_over();
    nothing_shortens_a_conversation_that_needs_it_not();
    what_a_late_provider_offers_counts_with_the_assumed_window_until_it_is_known();
    a_model_nobody_mapped_that_shrinks_the_session_is_named_with_where_to_choose();
    a_model_not_listed_yet_counts_as_at_an_earlier_start();
    a_window_nobody_states_is_assumed_and_the_reply_follows_it();
    a_small_window_leaves_room_by_a_shorter_reply();
    the_users_own_limits_stand_and_their_window_still_shortens_the_reply();
    a_model_too_small_to_use_is_named();
    a_session_with_no_provider_and_nothing_mapped_keeps_what_the_user_has();
    a_mapped_model_alone_adds_only_what_stands_beside_the_models();
    a_provider_adds_the_session_variables_as_their_default_says();
    each_session_variable_has_a_setting_of_its_own();
    a_variable_can_hold_by_default_only_without_a_login_of_the_applications_own();
    a_variable_the_user_set_stands_even_when_it_is_empty();
    a_front_door_that_lists_nothing_leaves_the_assumed_window();
    return check_summary("session_variables_test");
}
