#include <stdio.h>
#include <string.h>

#include "check.h"
#include "front_door_listing.h"
#include "http_fixture.h"
#include "session_tiers.h"
#include "spisor/allocation.h"

/**
 * @file
 * A tier the user mapped nothing to is handed the model the front door says it answers it with, so the application knows
 * whom it talks to; what the user set, and what the application's own models answer, stays the application's.
 */

#define STANDARD                                                                                                  \
    "{\"application\": {\"proxy\": {\"modelVariables\": {\"tierModel\": \"ACME_{{TIER}}_MODEL\", "              \
    "\"tierModelName\": \"ACME_{{TIER}}_NAME\", \"listing\": \"/models\", \"ownModels\": \"acme-\", "           \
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
    CHECK(host_add_unmapped_tiers(environment, standard, base_url, mapped));
    expect_json_equal(environment, "{\"ACME_BIG_MODEL\": \"mapped\", \"ACME_SET_MODEL\": \"mine\", "
                                   "\"ACME_MIDDLE_MODEL\": \"local\", \"ACME_MIDDLE_NAME\": \"local\"}",
                      "the tiers' variables");
    expect_json_equal(mapped, "[\"mapped\", \"local\"]", "the models that can answer");
    char *asked = http_fixture_stop(front_door);
    CHECK(strstr(asked, "/models/big") == NULL && strstr(asked, "/models/set") == NULL);
    spisor_memory_release(asked);
    cJSON_Delete(mapped);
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
    each_tier_left_out_is_handed_the_model_that_answers_it();
    a_listing_is_read_only_from_a_success_holding_json();
    return check_summary("session_tiers_test");
}
