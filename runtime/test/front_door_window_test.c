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

#define DECLARED "{\"variable\": \"ACME_WINDOW\", \"listing\": \"/models\", \"member\": \"size\", \"output\": {\"member\": \"reply\"}, " \
    "\"assumed\": 200000, \"stateAs\": \"at its provider\"}"
#define LISTING                                                                                                \
    "{\"data\": [{\"id\": \"big\", \"size\": 1000000}, {\"id\": \"small\", \"size\": 32000, \"reply\": 4096}, "                 \
    "{\"id\": \"middle\", \"size\": 128000}, {\"id\": \"silent\", \"reply\": 8192}, {\"id\": \"zero\", \"size\": 0}]}"

/** The smallest model a front door answering `status` and `body` to its listing is found to hold among `mapped`. */
static runtime_smallest_model smallest_of(int status, const char *body, const cJSON *mapped, cJSON *warnings) {
    http_route route = {"/models", status, "", body, strlen(body), HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    http_fixture *front_door = http_fixture_start(&route, 1);
    cJSON *declared = cJSON_Parse(DECLARED);
    runtime_smallest_model smallest = {"unset", -1, -1};
    char base_url[64];
    snprintf(base_url, sizeof base_url, "http://127.0.0.1:%u", (unsigned)http_fixture_port(front_door));
    CHECK(runtime_front_door_window(base_url, declared, mapped, &smallest, warnings));
    spisor_memory_release(http_fixture_stop(front_door));
    cJSON_Delete(declared);
    return smallest;
}

static void expect_smallest(int status, const char *body, const char *mapped_json, runtime_smallest_model expected,
                            const char *warned) {
    cJSON *warnings = cJSON_CreateArray();
    cJSON *mapped = cJSON_Parse(mapped_json);
    runtime_smallest_model found = smallest_of(status, body, mapped, warnings);
    const char *warning = cJSON_GetStringValue(cJSON_GetArrayItem(warnings, 0));
    if (found.window != expected.window || found.output != expected.output) {
        fprintf(stderr, "%s: expected %.0f and %.0f, got %.0f and %.0f\n", mapped_json, expected.window, expected.output,
                found.window, found.output);
        check_failures++;
    }
    CHECK((expected.id == NULL) == (found.id == NULL));
    CHECK(expected.id == NULL || found.id == NULL || check_text(found.id, expected.id, mapped_json));
    CHECK(cJSON_GetArraySize(warnings) == (warned == NULL ? 0 : 1));
    CHECK(warned == NULL || (warning != NULL && strstr(warning, warned) != NULL && 
                             strstr(warning, ", so a context of 200000 tokens is assumed: state the real one at its "
                                             "provider, or set ACME_WINDOW") != NULL));
    cJSON_Delete(mapped);
    cJSON_Delete(warnings);
}

static void the_smallest_window_of_the_mapped_models_is_found(void) {
    expect_smallest(200, LISTING, "[\"big\", \"middle\"]", (runtime_smallest_model){"middle", 128000, 0}, NULL);
    expect_smallest(200, LISTING, "[\"small\", \"big\", \"middle\"]", (runtime_smallest_model){"small", 32000, 4096}, NULL);
    expect_smallest(200, LISTING, "[\"big\"]", (runtime_smallest_model){"big", 1000000, 0}, NULL);
}

static void a_model_whose_window_is_unknown_counts_with_the_assumed_one_and_is_named(void) {
    expect_smallest(200, LISTING, "[\"silent\", \"middle\"]", (runtime_smallest_model){"middle", 128000, 0}, "silent is mapped");
    expect_smallest(200, LISTING, "[\"big\", \"silent\"]", (runtime_smallest_model){"silent", 200000, 8192}, "silent is mapped");
    expect_smallest(200, LISTING, "[\"zero\"]", (runtime_smallest_model){"zero", 200000, 0}, "zero is mapped");
    expect_smallest(200, LISTING, "[\"gone\"]", (runtime_smallest_model){"gone", 200000, 0}, "gone is mapped");
}

static void a_listing_that_cannot_be_read_leaves_the_assumed_window(void) {
    expect_smallest(503, LISTING, "[\"big\", \"small\"]", (runtime_smallest_model){"big", 200000, 0}, "/models did not list the models");
    expect_smallest(200, "no json", "[\"big\"]", (runtime_smallest_model){"big", 200000, 0}, "/models did not list the models");
}

int main(void) {
    the_smallest_window_of_the_mapped_models_is_found();
    a_model_whose_window_is_unknown_counts_with_the_assumed_one_and_is_named();
    a_listing_that_cannot_be_read_leaves_the_assumed_window();
    return check_summary("front_door_window_test");
}
