#include <stdio.h>
#include <string.h>

#include "check.h"
#include "front_door_window.h"

/**
 * @file
 * The window an application is told is the smallest of the mapped models: one number serves every model of a session,
 * and a larger one would overflow the smallest. A size nobody told is a guess that is always said, with why.
 */

#define DECLARED                                                                                                \
    "{\"variable\": \"ACME_WINDOW\", \"member\": \"size\", \"output\": {\"member\": \"reply\"}, "              \
    "\"assumed\": 200000, \"stateAs\": \"at its provider\"}"
#define LISTING                                                                                                 \
    "{\"data\": [{\"id\": \"big\", \"size\": 1000000}, {\"id\": \"small\", \"size\": 32000, \"reply\": 4096}, " \
    "{\"id\": \"middle\", \"size\": 128000}, {\"id\": \"silent\", \"reply\": 8192}, {\"id\": \"zero\", \"size\": 0}]}"
#define KNOWN                                                                                                   \
    "{\"slow\": {\"window\": 64000, \"output\": 5000}, \"silent\": {\"window\": 1000, \"output\": 1}, "         \
    "\"middle\": {\"window\": 7, \"output\": 0}}"
#define UNSTATED(id)                                                                                            \
    id " is mapped, but its provider does not say how large its context is, so 200000 tokens are assumed: state the real " \
       "size at its provider, or set ACME_WINDOW"

static void expect_smallest(const char *listing_json, const char *mapped_json, runtime_smallest_model expected,
                            const char *warned) {
    cJSON *warnings = cJSON_CreateArray();
    cJSON *mapped = cJSON_Parse(mapped_json);
    cJSON *declared = cJSON_Parse(DECLARED);
    cJSON *listing = listing_json == NULL ? NULL : cJSON_Parse(listing_json);
    cJSON *known = cJSON_Parse(KNOWN);
    runtime_model_sizes sizes = {listing, known};
    runtime_smallest_model found;
    CHECK(runtime_smallest_window(&sizes, declared, mapped, &found, warnings));
    if (found.window != expected.window || found.output != expected.output) {
        fprintf(stderr, "%s: expected %.0f and %.0f, got %.0f and %.0f\n", mapped_json, expected.window, expected.output,
                found.window, found.output);
        check_failures++;
    }
    CHECK((expected.id == NULL) == (found.id == NULL));
    CHECK(expected.id == NULL || found.id == NULL || check_text(found.id, expected.id, mapped_json));
    CHECK(cJSON_GetArraySize(warnings) == (warned == NULL ? 0 : 1));
    if (warned != NULL) {
        check_text(cJSON_GetStringValue(cJSON_GetArrayItem(warnings, 0)), warned, mapped_json);
    }
    cJSON_Delete(known);
    cJSON_Delete(listing);
    cJSON_Delete(declared);
    cJSON_Delete(mapped);
    cJSON_Delete(warnings);
}

static void the_smallest_window_of_the_mapped_models_is_found(void) {
    expect_smallest(LISTING, "[\"big\", \"middle\"]", (runtime_smallest_model){"middle", 128000, 0}, NULL);
    expect_smallest(LISTING, "[\"small\", \"big\", \"middle\"]", (runtime_smallest_model){"small", 32000, 4096}, NULL);
    expect_smallest(LISTING, "[]", (runtime_smallest_model){NULL, 0, 0}, NULL);
}

static void a_model_whose_provider_states_no_window_counts_with_the_assumed_one_and_is_named(void) {
    expect_smallest(LISTING, "[\"silent\", \"middle\"]", (runtime_smallest_model){"middle", 128000, 0}, UNSTATED("silent"));
    expect_smallest(LISTING, "[\"big\", \"silent\"]", (runtime_smallest_model){"silent", 200000, 8192}, UNSTATED("silent"));
    expect_smallest(LISTING, "[\"zero\"]", (runtime_smallest_model){"zero", 200000, 0}, UNSTATED("zero"));
}

/** A provider that has not listed its models yet states nothing, which is no advice to state a size. */
static void a_model_nobody_listed_yet_counts_as_it_did_or_with_the_assumed_window_and_says_which(void) {
    expect_smallest(LISTING, "[\"big\", \"slow\"]", (runtime_smallest_model){"slow", 64000, 5000},
                    "slow is mapped, but no provider has listed it so far, so its context counts as the 64000 tokens it had "
                    "at an earlier start");
    expect_smallest(LISTING, "[\"gone\"]", (runtime_smallest_model){"gone", 200000, 0},
                    "gone is mapped, but no provider has listed it so far, because one is slow or none offers it, so a "
                    "context of 200000 tokens is assumed until a start finds it listed: check the model map, start again, "
                    "or set ACME_WINDOW");
}

static void with_no_listing_every_model_counts_so_without_a_line_of_its_own(void) {
    expect_smallest(NULL, "[\"big\", \"small\"]", (runtime_smallest_model){"big", 200000, 0}, NULL);
    expect_smallest(NULL, "[\"big\", \"slow\"]", (runtime_smallest_model){"slow", 64000, 5000}, NULL);
}

static void expect_noted(const char *mapped_json, const char *expected_json, int expected_change, int expected_whole) {
    cJSON *listing = cJSON_Parse(LISTING);
    cJSON *declared = cJSON_Parse(DECLARED);
    cJSON *mapped = cJSON_Parse(mapped_json);
    cJSON *known = cJSON_Parse(KNOWN);
    cJSON *expected = cJSON_Parse(expected_json);
    int is_changed = -1;
    int is_whole = -1;
    CHECK(runtime_note_sizes(listing, declared, mapped, known, &is_changed, &is_whole));
    if (!cJSON_Compare(known, expected, 1) || is_changed != expected_change || is_whole != expected_whole) {
        char *noted = cJSON_PrintUnformatted(known);
        fprintf(stderr, "%s: noted %s, changed %d, whole %d\n", mapped_json, noted, is_changed, is_whole);
        cJSON_free(noted);
        check_failures++;
    }
    cJSON_Delete(expected);
    cJSON_Delete(known);
    cJSON_Delete(mapped);
    cJSON_Delete(declared);
    cJSON_Delete(listing);
}

static void a_listed_size_is_noted_one_no_longer_stated_forgotten_and_one_not_listed_kept(void) {
    expect_noted("[\"small\", \"silent\", \"slow\"]",
                 "{\"slow\": {\"window\": 64000, \"output\": 5000}, \"middle\": {\"window\": 7, \"output\": 0}, "
                 "\"small\": {\"window\": 32000, \"output\": 4096}}",
                 1, 0);
    expect_noted("[\"zero\"]", KNOWN, 0, 1);
}

int main(void) {
    the_smallest_window_of_the_mapped_models_is_found();
    a_model_whose_provider_states_no_window_counts_with_the_assumed_one_and_is_named();
    a_model_nobody_listed_yet_counts_as_it_did_or_with_the_assumed_window_and_says_which();
    with_no_listing_every_model_counts_so_without_a_line_of_its_own();
    a_listed_size_is_noted_one_no_longer_stated_forgotten_and_one_not_listed_kept();
    return check_summary("front_door_window_test");
}
