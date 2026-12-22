#include <stdio.h>
#include <string.h>

#include "check.h"
#include "front_door_window.h"
#include "http_fixture.h"
#include "spisor/allocation.h"

/**
 * @file
 * The window an application is told is the smallest its front door lists for the mapped models: one number serves every
 * model of a session, and a larger one would overflow the smallest.
 */

#define DECLARED "{\"variable\": \"ACME_WINDOW\", \"listing\": \"/models\", \"member\": \"size\"}"
#define LISTING                                                                                                \
    "{\"data\": [{\"id\": \"big\", \"size\": 1000000}, {\"id\": \"small\", \"size\": 32000}, "                 \
    "{\"id\": \"middle\", \"size\": 128000}, {\"id\": \"silent\"}, {\"id\": \"zero\", \"size\": 0}]}"

/** The window a front door answering `status` and `body` to its listing is found to hold for `mapped`. */
static double window_of(int status, const char *body, const char *mapped_json, cJSON *warnings) {
    http_route route = {"/models", status, "", body, strlen(body), HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    http_fixture *front_door = http_fixture_start(&route, 1);
    cJSON *declared = cJSON_Parse(DECLARED);
    cJSON *mapped = cJSON_Parse(mapped_json);
    double window = -1;
    char base_url[64];
    snprintf(base_url, sizeof base_url, "http://127.0.0.1:%u", (unsigned)http_fixture_port(front_door));
    CHECK(runtime_front_door_window(base_url, declared, mapped, &window, warnings));
    spisor_memory_release(http_fixture_stop(front_door));
    cJSON_Delete(mapped);
    cJSON_Delete(declared);
    return window;
}

static void expect_window(int status, const char *body, const char *mapped, double expected, const char *warned) {
    cJSON *warnings = cJSON_CreateArray();
    double window = window_of(status, body, mapped, warnings);
    const char *warning = cJSON_GetStringValue(cJSON_GetArrayItem(warnings, 0));
    if (window != expected) {
        fprintf(stderr, "%s: expected a window of %.0f, got %.0f\n", mapped, expected, window);
        check_failures++;
    }
    CHECK(cJSON_GetArraySize(warnings) == (warned == NULL ? 0 : 1));
    CHECK(warned == NULL || (warning != NULL && strstr(warning, warned) != NULL && strstr(warning, "set ACME_WINDOW") != NULL));
    cJSON_Delete(warnings);
}

static void the_smallest_window_of_the_mapped_models_is_found(void) {
    expect_window(200, LISTING, "[\"big\", \"middle\"]", 128000, NULL);
    expect_window(200, LISTING, "[\"small\", \"big\", \"middle\"]", 32000, NULL);
    expect_window(200, LISTING, "[\"big\"]", 1000000, NULL);
}

static void a_model_whose_window_is_not_listed_is_named_and_the_others_still_count(void) {
    expect_window(200, LISTING, "[\"silent\", \"middle\"]", 128000, "silent is mapped");
    expect_window(200, LISTING, "[\"zero\"]", 0, "zero is mapped");
    expect_window(200, LISTING, "[\"gone\"]", 0, "gone is mapped");
}

static void a_listing_that_cannot_be_read_finds_no_window(void) {
    expect_window(503, LISTING, "[\"big\"]", 0, "/models did not list the models");
    expect_window(200, "no json", "[\"big\"]", 0, "/models did not list the models");
}

int main(void) {
    the_smallest_window_of_the_mapped_models_is_found();
    a_model_whose_window_is_not_listed_is_named_and_the_others_still_count();
    a_listing_that_cannot_be_read_finds_no_window();
    return check_summary("front_door_window_test");
}
