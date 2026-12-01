#include "check.h"
#include "spisor/json_file.h"
#include "spisor/model_map.h"
#include "spisor/setting_shape.h"

/**
 * The model map's declared shape and its reader give the same verdict on every vector, so the declaration a plugin
 * copies and the reader routing and the front door use cannot drift apart.
 */
static void the_declared_shape_and_the_reader_agree_on_every_vector(void) {
    spisor_json_file_state state = SPISOR_JSON_FILE_ABSENT;
    cJSON *vectors = spisor_read_json_file(SPISOR_MODEL_MAP_VECTORS_PATH, &state);
    cJSON *shape = cJSON_Parse(SPISOR_MODEL_MAP_SHAPE);
    char place[256];
    spisor_shape_fault fault = {place, sizeof place, NULL, NULL};
    const cJSON *vector;
    int count = 0;
    CHECK(spisor_shape_is_readable(shape, &fault));
    CHECK(cJSON_IsArray(vectors));
    cJSON_ArrayForEach(vector, vectors) {
        const cJSON *map = cJSON_GetObjectItemCaseSensitive(vector, "map");
        int read = spisor_model_map_fault(map) == NULL;
        int held = spisor_shape_holds(shape, map, &fault);
        if (read != held) {
            fprintf(stderr, "%s: the reader %s it, the shape %s it\n",
                    cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(vector, "label")),
                    read ? "accepts" : "refuses", held ? "accepts" : "refuses");
            check_failures++;
        }
        count++;
    }
    CHECK(count > 0);
    cJSON_Delete(shape);
    cJSON_Delete(vectors);
}

int main(void) {
    the_declared_shape_and_the_reader_agree_on_every_vector();
    return check_summary("model_map_shape_test");
}
