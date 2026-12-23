#include <stdio.h>
#include <string.h>

#include "check.h"
#include "front_door_listing.h"
#include "http_fixture.h"
#include "session_tiers.h"
#include "spisor/allocation.h"

/**
 * @file
 * A tier the user mapped nothing to is handed its own name, and to show the model the front door says it answers it with, so
 * the application knows whom it talks to, unless that is smaller than what the user mapped; what the user set, and what the application's own
 * models answer, stays as it is.
 */

#define STANDARD                                                                                                  \
    "{\"application\": {\"proxy\": {\"modelVariables\": {\"tierModel\": \"ACME_{{TIER}}_MODEL\", "              \
    "\"tierModelName\": \"ACME_{{TIER}}_NAME\", \"listing\": \"/models\", \"ownModels\": \"acme-\", "           \
    "\"window\": {\"variable\": \"ACME_WINDOW\", \"member\": \"size\", \"output\": {\"variable\": \"ACME_REPLY\", "     \
    "\"member\": \"reply\"}}, "                                                                                  \
    "\"tiers\": [\"big\", \"middle\", \"small\", \"tiny\", \"odd\", \"set\"]}}}}"

static http_route answering(const char *path, int status, const char *body) {
    return (http_route){path, status, "", body, strlen(body), HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
}

static void expect_json_equal(const cJSON *actual, const char *expected_json, const char *label) {
    cJSON *expected = cJSON_Parse(expected_json);
    if (!cJSON_Compare(actual, expected, 1)) {
        char *printed = cJSON_PrintUnformatted(actual);
        fprintf(stderr, "%s: expected %s, got %s\n", label, expected_json, printed);
        cJSON_free(printed);
        check_failures++;
    }
    cJSON_Delete(expected);
}

static void each_tier_left_out_is_handed_the_model_that_answers_it(void) {
    http_route routes[5] = {answering("/models/middle", 200, "{\"id\": \"local\"}"),
                            answering("/models/small", 200, "{\"id\": \"acme-small-5\"}"),
                            answering("/models/tiny", 404, "{\"id\": \"no\"}"),
                            answering("/models/odd", 200, "{\"id\": \"a\\u001b[2J\"}"),
                            answering("/models/set", 200, "{\"id\": \"local\"}")};
    http_fixture *front_door = http_fixture_start(routes, 5);
    cJSON *standard = cJSON_Parse(STANDARD);
    cJSON *environment = cJSON_Parse("{\"ACME_BIG_MODEL\": \"mapped\", \"ACME_SET_MODEL\": \"mine\"}");
    cJSON *mapped = cJSON_Parse("[\"mapped\"]");
    char base_url[64];
    snprintf(base_url, sizeof base_url, "http://127.0.0.1:%u", (unsigned)http_fixture_port(front_door));
    runtime_model_sizes sizes = {NULL, NULL};
    session_models models = {mapped, NULL, 0, NULL, 0, 0, 0, NULL, NULL};
    CHECK(host_add_unmapped_tiers(environment, standard, base_url, &sizes, &models));
    CHECK(models.has_own);
    expect_json_equal(environment, "{\"ACME_BIG_MODEL\": \"mapped\", \"ACME_SET_MODEL\": \"mine\", "
                                   "\"ACME_MIDDLE_MODEL\": \"middle\", \"ACME_MIDDLE_NAME\": \"local\"}",
                      "the tiers' variables");
    expect_json_equal(mapped, "[\"mapped\", \"local\"]", "the models that can answer");
    char *asked = http_fixture_stop(front_door);
    CHECK(strstr(asked, "/models/big") == NULL && strstr(asked, "/models/set") == NULL);
    spisor_memory_release(asked);
    cJSON_Delete(mapped);
    cJSON_Delete(environment);
    cJSON_Delete(standard);
}

/** The model the tier `middle` is handed where the front door answers it with `model` and `limits` hold the session's. */
static void expect_handed(const char *limits, const char *awaited, const char *model, const char *expected, const char *shown) {
    char answer[64];
    char base_url[64];
    snprintf(answer, sizeof answer, "{\"id\": \"%s\"}", model);
    http_route routes[1] = {answering("/models/middle", 200, answer)};
    http_fixture *front_door = http_fixture_start(routes, 1);
    snprintf(base_url, sizeof base_url, "http://127.0.0.1:%u", (unsigned)http_fixture_port(front_door));
    cJSON *standard = cJSON_Parse(STANDARD);
    cJSON *environment = cJSON_Parse(limits);
    cJSON *listing = cJSON_Parse("{\"data\": [{\"id\": \"chosen\", \"size\": 200000, \"reply\": 8192}, "
                                 "{\"id\": \"larger\", \"size\": 200000, \"reply\": 8192}, {\"id\": \"narrow\", \"size\": 199999}, "
                                 "{\"id\": \"terse\", \"size\": 1000000, \"reply\": 8191}, {\"id\": \"open\", \"size\": 1000000}, "
                                 "{\"id\": \"silent\"}, {\"id\": \"spare\", \"size\": 1000}]}");
    runtime_model_sizes sizes = {listing, NULL};
    session_models models = {cJSON_Parse("[\"chosen\", \"spare\"]"), "chosen", 0, awaited, 0, 0, 0, NULL, "big"};
    CHECK(host_add_unmapped_tiers(environment, standard, base_url, &sizes, &models));
    const char *handed = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, "ACME_MIDDLE_MODEL"));
    const char *named = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, "ACME_MIDDLE_NAME"));
    check_text(handed == NULL ? "none" : handed, expected, model);
    check_text(named == NULL ? "none" : named, shown, model);
    expect_json_equal(models.ids, "[\"chosen\", \"spare\"]", "only what the user mapped");
    CHECK(!models.is_open && models.are_settled == (handed != NULL && awaited != NULL));
    cJSON_Delete(models.ids);
    cJSON_Delete(listing);
    cJSON_Delete(environment);
    cJSON_Delete(standard);
    spisor_memory_release(http_fixture_stop(front_door));
}

static void a_model_nobody_mapped_answers_only_when_it_reaches_the_limits_of_the_session(void) {
    const char *window = "{\"ACME_WINDOW\": \"200000\"}";
    expect_handed(window, NULL, "larger", "middle", "larger");
    expect_handed(window, NULL, "open", "middle", "open");
    expect_handed(window, NULL, "chosen", "middle", "chosen");
    expect_handed(window, NULL, "spare", "middle", "spare");
    expect_handed(window, NULL, "narrow", "big", "chosen");
    expect_handed(window, NULL, "terse", "big", "chosen");
    expect_handed(window, NULL, "silent", "big", "chosen");
    expect_handed(window, NULL, "unlisted", "big", "chosen");
    expect_handed(window, NULL, "acme-own", "none", "none");
    expect_handed("{\"ACME_WINDOW\": \"64k\", \"ACME_REPLY\": \"4000\"}", NULL, "terse", "middle", "terse");
    expect_handed("{\"ACME_WINDOW\": \"64k\", \"ACME_REPLY\": \"8192\"}", NULL, "terse", "big", "chosen");
    expect_handed("{\"ACME_WINDOW\": \"64kb\"}", NULL, "larger", "big", "chosen");
}

/** What answers the tier now need not once another provider joined, which may be smaller than the session's limits. */
static void a_tier_nobody_mapped_keeps_the_model_that_answers_it_while_a_provider_is_awaited(void) {
    const char *window = "{\"ACME_WINDOW\": \"200000\"}";
    expect_handed(window, "late", "larger", "larger", "larger");
    expect_handed(window, "late", "spare", "spare", "spare");
    expect_handed(window, "late", "chosen", "big", "chosen");
    expect_handed(window, "late", "narrow", "big", "chosen");
}

/** Whatever answers a tier now, the front door decides again at every request, once a provider that is late has joined. */
static void a_tier_is_left_to_the_front_door_while_a_provider_may_still_join(void) {
    http_route routes[4] = {answering("/models/middle", 200, "{\"id\": \"local\"}"),
                            answering("/models/small", 200, "{\"id\": \"acme-small-5\"}"),
                            answering("/models/tiny", 404, "{\"id\": \"no\"}"),
                            answering("/models/odd", 200, "{\"id\": \"a\\u001b[2J\"}")};
    http_fixture *front_door = http_fixture_start(routes, 4);
    char base_url[64];
    snprintf(base_url, sizeof base_url, "http://127.0.0.1:%u", (unsigned)http_fixture_port(front_door));
    cJSON *standard = cJSON_Parse(STANDARD);
    cJSON *environment = cJSON_Parse("{\"ACME_BIG_MODEL\": \"mine\", \"ACME_SET_MODEL\": \"mine\"}");
    runtime_model_sizes sizes = {NULL, NULL};
    session_models models = {cJSON_CreateArray(), NULL, 0, "late", 0, 0, 0, NULL, NULL};
    CHECK(host_add_unmapped_tiers(environment, standard, base_url, &sizes, &models));
    expect_json_equal(environment, "{\"ACME_BIG_MODEL\": \"mine\", \"ACME_SET_MODEL\": \"mine\", "
                                   "\"ACME_MIDDLE_MODEL\": \"middle\", \"ACME_MIDDLE_NAME\": \"middle\", "
                                   "\"ACME_TINY_MODEL\": \"tiny\", \"ACME_TINY_NAME\": \"tiny\", "
                                   "\"ACME_ODD_MODEL\": \"odd\", \"ACME_ODD_NAME\": \"odd\"}",
                      "each tier under its own name");
    expect_json_equal(models.ids, "[\"local\"]", "what answers now still counts");
    CHECK(models.is_open && !models.are_settled && models.has_own);
    cJSON_Delete(models.ids);
    cJSON_Delete(environment);
    cJSON_Delete(standard);
    spisor_memory_release(http_fixture_stop(front_door));
}

static void expect_tiers(const char *own_login_json, const char *awaited, const char *expected, const char *label) {
    http_route routes[1] = {answering("/models/middle", 200, "{\"id\": \"local\"}")};
    http_fixture *front_door = http_fixture_start(routes, 1);
    char base_url[64];
    snprintf(base_url, sizeof base_url, "http://127.0.0.1:%u", (unsigned)http_fixture_port(front_door));
    cJSON *standard = cJSON_Parse(STANDARD);
    cJSON *environment = cJSON_CreateObject();
    cJSON *own_login = cJSON_Parse(own_login_json);
    runtime_model_sizes sizes = {NULL, NULL};
    session_models models = {cJSON_CreateArray(), NULL, 0, awaited, 0, 0, 0, own_login, NULL};
    CHECK(host_add_unmapped_tiers(environment, standard, base_url, &sizes, &models));
    expect_json_equal(environment, expected, label);
    CHECK(models.has_own && !models.is_open);
    cJSON_Delete(models.ids);
    cJSON_Delete(own_login);
    cJSON_Delete(environment);
    cJSON_Delete(standard);
    char *asked = http_fixture_stop(front_door);
    CHECK(strstr(asked, "/models/big") == NULL);
    spisor_memory_release(asked);
}

/** A tier that may reach the own login keeps the application's name for it, the only one that login answers. */
static void a_tier_that_may_reach_the_own_login_is_left_to_the_application(void) {
    const char *middle = "{\"ACME_MIDDLE_MODEL\": \"middle\", \"ACME_MIDDLE_NAME\": \"local\"}";
    const char *settled = "{\"ACME_MIDDLE_MODEL\": \"local\", \"ACME_MIDDLE_NAME\": \"local\"}";
    expect_tiers("{\"Big\": true}", NULL, middle, "its own slot, whatever the case");
    expect_tiers("{\"big\": true}", "late", settled, "no tier under its own name while a provider is late");
    expect_tiers("{\"default\": true}", NULL, "{}", "the default slot answers every tier left out");
}

static void with_no_provider_there_yet_every_tier_is_left_open_unasked(void) {
    cJSON *standard = cJSON_Parse(STANDARD);
    cJSON *environment = cJSON_Parse("{\"ACME_SET_MODEL\": \"mine\"}");
    runtime_model_sizes sizes = {NULL, NULL};
    session_models models = {cJSON_CreateArray(), NULL, 0, "late", 0, 0, 0, NULL, NULL};
    CHECK(host_add_unmapped_tiers(environment, standard, NULL, &sizes, &models));
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, "ACME_SMALL_MODEL")), "small", "a tier");
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, "ACME_SET_MODEL")), "mine", "the user's");
    CHECK(models.is_open && cJSON_GetArraySize(models.ids) == 0);
    cJSON_Delete(models.ids);
    cJSON_Delete(environment);
    cJSON_Delete(standard);
}

static void a_listing_is_read_only_from_a_success_holding_json(void) {
    http_route routes[3] = {answering("/models", 200, "{\"data\": [{\"id\": \"a\"}]}"), answering("/busy", 503, "{\"data\": []}"),
                            answering("/text", 200, "no json")};
    http_fixture *front_door = http_fixture_start(routes, 3);
    char base_url[64];
    snprintf(base_url, sizeof base_url, "http://127.0.0.1:%u", (unsigned)http_fixture_port(front_door));
    cJSON *listing = runtime_front_door_listing(base_url, "/models", 5000);
    CHECK(runtime_listed_model(listing, "a") != NULL && runtime_listed_model(listing, "b") == NULL);
    CHECK(runtime_front_door_listing(base_url, "/busy", 5000) == NULL);
    CHECK(runtime_front_door_listing(base_url, "/text", 5000) == NULL);
    cJSON_Delete(listing);
    spisor_memory_release(http_fixture_stop(front_door));
}

int main(void) {
    a_tier_that_may_reach_the_own_login_is_left_to_the_application();
    with_no_provider_there_yet_every_tier_is_left_open_unasked();
    a_tier_is_left_to_the_front_door_while_a_provider_may_still_join();
    a_model_nobody_mapped_answers_only_when_it_reaches_the_limits_of_the_session();
    a_tier_nobody_mapped_keeps_the_model_that_answers_it_while_a_provider_is_awaited();
    each_tier_left_out_is_handed_the_model_that_answers_it();
    a_listing_is_read_only_from_a_success_holding_json();
    return check_summary("session_tiers_test");
}
