#include <string.h>

#include "check.h"
#include "spisor/model_map.h"

static void expect_fault(const char *map_json, const char *expected, const char *label) {
    cJSON *map = cJSON_Parse(map_json);
    const char *fault = spisor_model_map_fault(map);
    if (expected == NULL ? fault != NULL : (fault == NULL || strcmp(fault, expected) != 0)) {
        fprintf(stderr, "%s: expected %s, got %s\n", label, expected == NULL ? "no fault" : expected,
                fault == NULL ? "no fault" : fault);
        check_failures++;
    }
    cJSON_Delete(map);
}

static void a_map_of_chains_is_the_shape(void) {
    expect_fault("{}", NULL, "an empty map");
    expect_fault("{\"opus\": [{\"provider\": \"p\", \"model\": \"m\", \"name\": \"M\"}], \"sonnet\": [], "
                 "\"default\": [{\"provider\": \"p\", \"model\": \"m\", \"derived\": true}]}",
                 NULL, "chains of entries, an unread member kept");
}

/** No other shape is read as this one: a lone entry, null, an entry short of a member, or a name that is no text. */
static void every_other_shape_is_a_fault(void) {
    expect_fault("[]", "", "an array");
    expect_fault("\"opus\"", "", "a string");
    expect_fault("{\"opus\": {\"provider\": \"p\", \"model\": \"m\"}}", "opus", "a lone entry");
    expect_fault("{\"sonnet\": [], \"opus\": null}", "opus", "a null chain");
    expect_fault("{\"opus\": [{\"provider\": \"p\", \"model\": \"m\"}, {\"provider\": \"p\"}]}", "opus",
                 "an entry with no model");
    expect_fault("{\"opus\": [{\"provider\": \"\", \"model\": \"m\"}]}", "opus", "an empty provider");
    expect_fault("{\"opus\": [{\"provider\": \"p\", \"model\": \"m\", \"name\": 7}]}", "opus", "a name that is no text");
}

static void the_primary_is_the_first_entry_of_a_chain(void) {
    cJSON *chain = cJSON_Parse("[{\"provider\": \"p\", \"model\": \"first\"}, {\"provider\": \"q\", \"model\": \"second\"}]");
    cJSON *broken = cJSON_Parse("[{\"provider\": \"p\", \"model\": \"first\"}, {\"provider\": \"q\"}]");
    cJSON *empty = cJSON_Parse("[]");
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(spisor_model_map_primary(chain), "model")),
               "first", "the first entry");
    CHECK(spisor_model_map_primary(broken) == NULL);
    CHECK(spisor_model_map_primary(empty) == NULL);
    cJSON_Delete(empty);
    cJSON_Delete(broken);
    cJSON_Delete(chain);
}

int main(void) {
    a_map_of_chains_is_the_shape();
    every_other_shape_is_a_fault();
    the_primary_is_the_first_entry_of_a_chain();
    return check_summary("model_map_test");
}
