/** @file What a session's wire record keeps of the layers it lost: their ends, their pauses and where they listen. */

#include <math.h>

#include "check.h"
#include "session_repairs.h"

#define LANGUAGE "fixture-two"
#define NOW 1000000.0

static cJSON *wire_naming(const char *endpoint) {
    cJSON *wire = cJSON_CreateObject();
    cJSON_AddStringToObject(cJSON_AddObjectToObject(wire, "endpoints"), LANGUAGE, endpoint);
    return wire;
}

static int is_left_out(const cJSON *wire) {
    cJSON *left_out = runtime_left_out_layers(wire);
    int found = cJSON_GetObjectItemCaseSensitive(left_out, LANGUAGE) != NULL;
    cJSON_Delete(left_out);
    return found;
}

static void ends_are_counted_within_their_span(void) {
    cJSON *wire = wire_naming("one");
    CHECK(runtime_layer_ends(wire, LANGUAGE, NOW) == 0);
    CHECK(runtime_note_layer_end(wire, LANGUAGE, NOW) == 1);
    CHECK(runtime_note_layer_end(wire, LANGUAGE, NOW + 10) == 2);
    CHECK(runtime_layer_ends(wire, LANGUAGE, NOW + RUNTIME_REPAIR_SPAN_MILLISECONDS) == 1);
    CHECK(runtime_note_layer_end(wire, LANGUAGE, NOW + RUNTIME_REPAIR_SPAN_MILLISECONDS + 20) == 1);
    CHECK(!is_left_out(wire));
    cJSON_Delete(wire);
}

static void each_further_end_waits_longer(void) {
    CHECK(runtime_repair_pause(1) == 0 && runtime_repair_probation(1) == 0);
    for (int ends = 1; ends < RUNTIME_REPAIR_MOST_ENDS; ends++) {
        CHECK(runtime_repair_pause(ends + 1) > runtime_repair_pause(ends));
        CHECK(runtime_repair_probation(ends + 1) > runtime_repair_probation(ends));
    }
}

static void a_layer_started_again_joins_with_its_endpoint(void) {
    cJSON *wire = wire_naming("one");
    CHECK(runtime_note_layer_end(wire, LANGUAGE, NOW) == 1);
    CHECK(runtime_set_layer_again(wire, LANGUAGE, "two", NOW + 5));
    CHECK(runtime_repair_of(wire, LANGUAGE) == RUNTIME_REPAIR_AGAIN && is_left_out(wire));
    CHECK(runtime_repair_time(wire, LANGUAGE, "due") == NOW + 5);
    check_text(runtime_layer_endpoint(wire, LANGUAGE), "two", "where the new run listens");
    CHECK(!runtime_is_repair_kept(wire, LANGUAGE, NOW));
    CHECK(runtime_set_repair_time(wire, LANGUAGE, "until", NOW + 100));
    CHECK(runtime_is_repair_kept(wire, LANGUAGE, NOW) && !runtime_is_repair_kept(wire, LANGUAGE, NOW + 100));
    CHECK(runtime_set_layer_back(wire, LANGUAGE, 1));
    CHECK(runtime_repair_of(wire, LANGUAGE) == RUNTIME_REPAIR_NONE && !is_left_out(wire));
    check_text(runtime_layer_endpoint(wire, LANGUAGE), "two", "the session listens there now");
    CHECK(isnan(runtime_repair_time(wire, LANGUAGE, "due")));
    CHECK(runtime_layer_ends(wire, LANGUAGE, NOW) == 1);
    cJSON_Delete(wire);
}

static void a_layer_that_stays_away_says_why(void) {
    cJSON *wire = wire_naming("one");
    CHECK(runtime_set_layer_away(wire, LANGUAGE, "because"));
    CHECK(runtime_repair_of(wire, LANGUAGE) == RUNTIME_REPAIR_AWAY && is_left_out(wire));
    CHECK(runtime_is_repair_kept(wire, LANGUAGE, NOW));
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(runtime_repair_entry(wire, LANGUAGE), "text")),
               "because", "what the user is told");
    CHECK(runtime_set_layer_back(wire, LANGUAGE, 0));
    check_text(runtime_layer_endpoint(wire, LANGUAGE), "one", "the endpoint the session had for it");
    cJSON_Delete(wire);
}

int main(void) {
    ends_are_counted_within_their_span();
    each_further_end_waits_longer();
    a_layer_started_again_joins_with_its_endpoint();
    a_layer_that_stays_away_says_why();
    return check_summary("session_repairs_test");
}
