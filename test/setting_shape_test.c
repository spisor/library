#include <string.h>

#include "check.h"
#include "spisor/model_map.h"
#include "spisor/setting_shape.h"

static void expect_readable(const char *shape_json, const char *label) {
    cJSON *shape = cJSON_Parse(shape_json);
    char place[256];
    spisor_shape_fault fault = {place, sizeof place, NULL, NULL};
    if (!spisor_shape_is_readable(shape, &fault)) {
        fprintf(stderr, "%s: refused at \"%s\": %s, not %s\n", label, fault.path, fault.expected, fault.found);
        check_failures++;
    }
    cJSON_Delete(shape);
}

static void expect_unreadable(const char *shape_json, const char *path, const char *found, const char *label) {
    cJSON *shape = cJSON_Parse(shape_json);
    char place[256];
    spisor_shape_fault fault = {place, sizeof place, NULL, NULL};
    if (spisor_shape_is_readable(shape, &fault)) {
        fprintf(stderr, "%s: read as a shape\n", label);
        check_failures++;
    } else {
        check_text(fault.path, path, label);
        check_text(fault.found, found, label);
    }
    cJSON_Delete(shape);
}

static void each_form_of_the_vocabulary_is_read(void) {
    expect_readable("\"text\"", "text");
    expect_readable("\"non-empty-text\"", "non-empty-text");
    expect_readable("\"number\"", "number");
    expect_readable("\"toggle\"", "toggle");
    expect_readable("\"on\"", "on");
    expect_readable("{\"any\": [\"text\", {\"list\": \"text\"}]}", "one of two");
    expect_readable("{\"list\": \"number\"}", "a list");
    expect_readable("{\"record\": {\"list\": \"toggle\"}}", "a record of lists");
    expect_readable("{\"fields\": {}}", "no fields");
    expect_readable("{\"fields\": {\"a\": \"text\", \"b\": {\"list\": \"text\"}}, \"required\": [\"a\"]}", "fields");
    expect_readable(SPISOR_MODEL_MAP_SHAPE, "the model map");
}

/** The vocabulary is closed: anything else is refused, naming where inside the shape. */
static void nothing_else_is_a_shape(void) {
    expect_unreadable("\"string\"", "", "a name that is no shape", "an unknown name");
    expect_unreadable("7", "", "a number", "a number");
    expect_unreadable("null", "", "null", "null");
    expect_unreadable("[\"text\"]", "", "a list", "a list");
    expect_unreadable("{}", "", "a record", "an empty record");
    expect_unreadable("{\"list\": \"text\", \"min\": 1}", "", "a record", "a list with a range");
    expect_unreadable("{\"pattern\": \"^a\"}", "", "a record", "a pattern");
    expect_unreadable("{\"list\": \"texts\"}", "list", "a name that is no shape", "a list of an unknown name");
    expect_unreadable("{\"record\": {\"list\": {}}}", "record.list", "a record", "deep inside");
    expect_unreadable("{\"any\": \"text\"}", "any", "text", "one of no list");
    expect_unreadable("{\"any\": []}", "any", "an empty list", "one of none");
    expect_unreadable("{\"any\": [\"text\", \"date\"]}", "any[1]", "a name that is no shape", "one of an unknown name");
    expect_unreadable("{\"any\": [\"text\"], \"list\": \"text\"}", "", "a record", "one of beside another");
    expect_unreadable("{\"required\": [\"a\"]}", "", "a record", "required without fields");
    expect_unreadable("{\"fields\": [\"a\"]}", "fields", "a list", "fields as a list");
    expect_unreadable("{\"fields\": {\"a\": \"text\", \"b\": \"date\"}}", "fields.b", "a name that is no shape",
                      "a field of an unknown name");
    expect_unreadable("{\"fields\": {\"a\": \"text\"}, \"required\": \"a\"}", "required", "text",
                      "required as text");
    expect_unreadable("{\"fields\": {\"a\": \"text\"}, \"required\": [\"a\", \"b\"]}", "required[1]",
                      "a name fields does not declare", "a required name no field declares");
    expect_unreadable("{\"fields\": {\"a\": \"text\"}, \"required\": [1]}", "required[0]", "a number",
                      "a required number");
    expect_unreadable("{\"fields\": {\"a\": \"text\"}, \"optional\": [\"a\"]}", "", "a record", "another member");
}

static void expect_holds(const char *shape_json, const char *value_json, const char *label) {
    cJSON *shape = cJSON_Parse(shape_json);
    cJSON *value = cJSON_Parse(value_json);
    char place[256];
    spisor_shape_fault fault = {place, sizeof place, NULL, NULL};
    if (!spisor_shape_holds(shape, value, &fault)) {
        fprintf(stderr, "%s: refused at \"%s\": %s, not %s\n", label, fault.path, fault.expected, fault.found);
        check_failures++;
    }
    cJSON_Delete(value);
    cJSON_Delete(shape);
}

static void expect_fault(const char *shape_json, const char *value_json, const char *path, const char *expected,
                         const char *found, const char *label) {
    cJSON *shape = cJSON_Parse(shape_json);
    cJSON *value = cJSON_Parse(value_json);
    char place[256];
    spisor_shape_fault fault = {place, sizeof place, NULL, NULL};
    if (spisor_shape_holds(shape, value, &fault)) {
        fprintf(stderr, "%s: held\n", label);
        check_failures++;
    } else {
        check_text(fault.path, path, label);
        check_text(fault.expected, expected, label);
        check_text(fault.found, found, label);
    }
    cJSON_Delete(value);
    cJSON_Delete(shape);
}

static void a_value_of_the_shape_holds(void) {
    expect_holds("\"text\"", "\"\"", "empty text is text");
    expect_holds("\"non-empty-text\"", "\"a\"", "non-empty text");
    expect_holds("\"number\"", "-1.5", "a number");
    expect_holds("\"toggle\"", "false", "a toggle");
    expect_holds("\"on\"", "true", "on");
    expect_holds("{\"any\": [\"number\", {\"list\": \"text\"}]}", "7", "the first of two");
    expect_holds("{\"list\": {\"any\": [\"number\", {\"list\": \"text\"}]}}", "[7, [\"a\"], 8]", "each its own of two");
    expect_holds("{\"list\": \"number\"}", "[]", "an empty list");
    expect_holds("{\"record\": \"text\"}", "{\"a\": \"x\", \"b\": \"\"}", "a record of text");
    expect_holds("{\"fields\": {\"a\": \"number\"}, \"required\": [\"a\"]}", "{\"a\": 1, \"other\": [null]}",
                 "an unread member");
    expect_holds("{\"fields\": {\"a\": \"number\"}}", "{}", "an absent optional field");
}

static void a_fault_names_the_place_inside_the_value(void) {
    expect_fault("\"text\"", "7", "", "text", "a number", "a number for text");
    expect_fault("\"non-empty-text\"", "\"\"", "", "non-empty text", "empty text", "empty text");
    expect_fault("\"number\"", "\"7\"", "", "a number", "text", "text for a number");
    expect_fault("\"toggle\"", "0", "", "a toggle", "a number", "a number for a toggle");
    expect_fault("\"text\"", "null", "", "text", "null", "null inside a value");
    expect_fault("\"on\"", "false", "", "a toggle that is on", "a toggle", "off for on");
    expect_fault("\"on\"", "1", "", "a toggle that is on", "a number", "a number for on");
    expect_fault("{\"record\": {\"any\": [\"number\", {\"list\": \"text\"}]}}", "{\"a\": [\"x\", 1]}", "a[1]", "text",
                 "a number", "the last of two names the place");
    expect_fault("{\"fields\": {\"a\": {\"any\": [\"number\", {\"list\": \"text\"}]}}, \"required\": [\"a\"]}", "{}", "a",
                 "a list", "nothing", "a required one of two absent");
    expect_fault("{\"list\": \"text\"}", "{}", "", "a list", "a record", "a record for a list");
    expect_fault("{\"list\": \"text\"}", "[\"a\", 1]", "[1]", "text", "a number", "a list element");
    expect_fault("{\"record\": \"text\"}", "[]", "", "a record", "a list", "a list for a record");
    expect_fault("{\"record\": {\"list\": \"text\"}}", "{\"a\": [], \"b\": [\"x\", true]}", "b[1]", "text",
                 "a toggle", "a record of lists");
    expect_fault("{\"fields\": {\"a\": \"text\"}}", "\"a\"", "", "a record", "text", "text for fields");
    expect_fault("{\"fields\": {\"a\": {\"list\": \"text\"}}, \"required\": [\"a\"]}", "{}", "a", "a list",
                 "nothing", "a required field absent");
    expect_fault(SPISOR_MODEL_MAP_SHAPE, "{\"prime\": [{\"provider\": \"p\", \"model\": 7}]}", "prime[0].model",
                 "non-empty text", "a number", "the model map's model");
}

int main(void) {
    each_form_of_the_vocabulary_is_read();
    nothing_else_is_a_shape();
    a_value_of_the_shape_holds();
    a_fault_names_the_place_inside_the_value();
    return check_summary("setting_shape_test");
}
