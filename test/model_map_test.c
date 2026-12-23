#include <string.h>

#include "check.h"
#include "spisor/json_file.h"
#include "spisor/model_map.h"

/** Every vector of test/vectors/model-map.json answers its fault: null for none, "" for no object, else the slot. */
static void each_vector_answers_its_fault(void) {
    spisor_json_file_state state = SPISOR_JSON_FILE_ABSENT;
    cJSON *vectors = spisor_read_json_file(SPISOR_MODEL_MAP_VECTORS_PATH, &state);
    const cJSON *vector;
    int count = 0;
    CHECK(cJSON_IsArray(vectors));
    cJSON_ArrayForEach(vector, vectors) {
        const char *label = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(vector, "label"));
        const char *expected = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(vector, "fault"));
        const char *fault = spisor_model_map_fault(cJSON_GetObjectItemCaseSensitive(vector, "map"));
        if (expected == NULL ? fault != NULL : (fault == NULL || strcmp(fault, expected) != 0)) {
            fprintf(stderr, "%s: expected %s, got %s\n", label, expected == NULL ? "no fault" : expected,
                    fault == NULL ? "no fault" : fault);
            check_failures++;
        }
        count++;
    }
    CHECK(count > 0);
    cJSON_Delete(vectors);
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

static int is_own_login(const char *entry_json) {
    cJSON *entry = cJSON_Parse(entry_json);
    int is_own = spisor_model_map_is_own_login(entry);
    cJSON_Delete(entry);
    return is_own;
}

static int holds_own_login(const char *chain_json) {
    cJSON *chain = cJSON_Parse(chain_json);
    int holds = spisor_model_map_holds_own_login(chain);
    cJSON_Delete(chain);
    return holds;
}

static void the_own_login_is_told_apart(void) {
    CHECK(is_own_login("{\"ownLogin\": true}"));
    CHECK(!is_own_login("{\"ownLogin\": false, \"provider\": \"p\", \"model\": \"m\"}"));
    CHECK(!is_own_login("{\"provider\": \"p\", \"model\": \"m\"}"));
    CHECK(!is_own_login("true"));
    CHECK(holds_own_login("[{\"provider\": \"p\", \"model\": \"m\"}, {\"ownLogin\": true}]"));
    CHECK(!holds_own_login("[{\"provider\": \"p\", \"model\": \"m\"}]"));
    CHECK(!holds_own_login("[{\"ownLogin\": true}, 7]"));
    CHECK(!holds_own_login("{\"ownLogin\": true}"));
}

int main(void) {
    the_own_login_is_told_apart();
    each_vector_answers_its_fault();
    the_primary_is_the_first_entry_of_a_chain();
    return check_summary("model_map_test");
}
