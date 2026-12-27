#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#define CURRENT_PROCESS_ID _getpid()
#else
#include <unistd.h>
#define CURRENT_PROCESS_ID getpid()
#endif

#include "remembered_settings.h"
#include "check.h"
#include "spisor/allocation.h"
#include "config_fixture.h"
#include "scratch_directory.h"
#include "config.h"
#include "fake_secret_backend.h"
#include "merge.h"
#include "spisor/file.h"
#include "cJSON.h"
#include "spisor/model_map.h"
#include "links.h"
#include "temporary_entries.h"

#define BOM "\xEF\xBB\xBF"

typedef struct scratch_home {
    char path[1024];
    char config_directory[1100];
    char portable[1100];
} scratch_home;

typedef config_answer answer;

static void fresh_home(scratch_home *home, const char *label) {
    static int sequence = 0;
    snprintf(home->path, sizeof home->path, RUNTIME_SCRATCH_PATH "/config-%d-%d-%s", (int)CURRENT_PROCESS_ID, sequence++,
             label);
    snprintf(home->config_directory, sizeof home->config_directory, "%s/config", home->path);
    snprintf(home->portable, sizeof home->portable, "%s/portable", home->path);
    start_empty_directory(home->path);
}

static void write_text(const char *path, const char *text) {
    CHECK(spisor_replace_file(path, (const uint8_t *)text, strlen(text)) == SPISOR_OK);
}

static void write_settings_file(const scratch_home *home, const char *name, const char *text) {
    char path[1200];
    CHECK(spisor_make_directories(home->config_directory) == SPISOR_OK);
    snprintf(path, sizeof path, "%s/%s.json", home->config_directory, name);
    write_text(path, text);
}

static char *read_settings_file(const scratch_home *home, const char *name) {
    char path[1200];
    size_t length = 0;
    snprintf(path, sizeof path, "%s/%s.json", home->config_directory, name);
    return (char *)spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
}

static cJSON *request_for(const scratch_home *home, const char *plugin, const char *config_json, const char *names_json) {
    cJSON *request = cJSON_CreateObject();
    cJSON_AddStringToObject(request, "home", home->path);
    cJSON_AddStringToObject(request, "plugin", plugin);
    if (config_json != NULL) {
        cJSON_AddItemToObject(request, "config", cJSON_Parse(config_json));
    }
    if (names_json != NULL) {
        cJSON_AddItemToObject(request, "names", cJSON_Parse(names_json));
    }
    return request;
}

static answer call_with(config_operation operation, cJSON *request) {
    return config_call(operation, request);
}

static void finish(answer *result) {
    cJSON_Delete(result->tree);
}

static answer get_key(const scratch_home *home, const char *plugin, const char *config_json, const char *key) {
    cJSON *request = request_for(home, plugin, config_json, NULL);
    cJSON_AddStringToObject(request, "key", key);
    return call_with(CONFIG_GET, request);
}

static answer set_key(const scratch_home *home, const char *plugin, const char *config_json, const char *names_json,
                      const char *key, const char *value_json) {
    cJSON *request = request_for(home, plugin, config_json, names_json);
    cJSON_AddStringToObject(request, "key", key);
    cJSON_AddItemToObject(request, "value", cJSON_Parse(value_json));
    return call_with(CONFIG_SET, request);
}

static void expect_member(const answer *result, const char *member, const char *expected_json, const char *label) {
    CHECK(ANSWERED(*result));
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(result->tree, member);
    if (expected_json == NULL) {
        if (item != NULL) {
            fprintf(stderr, "%s: expected %s absent\n", label, member);
            check_failures++;
        }
        return;
    }
    char *actual = item == NULL ? NULL : cJSON_PrintUnformatted(item);
    check_text(actual, expected_json, label);
    spisor_memory_release(actual);
}

static void expect_refused(const answer *result, const char *label) {
    if (!REFUSED_CALL(*result)) {
        fprintf(stderr, "%s: expected a refusal, got status %d\n", label, (int)result->status);
        check_failures++;
        return;
    }
    CHECK(cJSON_GetObjectItemCaseSensitive(result->tree, "fix") != NULL);
}

static void expect_file(const scratch_home *home, const char *name, const char *expected, const char *label) {
    char *actual = read_settings_file(home, name);
    check_text(actual, expected, label);
    spisor_memory_release(actual);
}

static void expect_value(const scratch_home *home, const char *plugin, const char *config_json, const char *key,
                         const char *expected_json, const char *label) {
    answer result = get_key(home, plugin, config_json, key);
    expect_member(&result, "value", expected_json, label);
    finish(&result);
}

static void name_rules(void) {
    cJSON *named = cJSON_Parse("{\"name\":\"antigravity\"}");
    cJSON *empty = cJSON_Parse("{\"name\":\"\"}");
    cJSON *escaping = cJSON_Parse("{\"name\":\"../x\"}");
    char *name;
    CHECK(runtime_config_name("plugin-id", named, &name) == SPISOR_OK);
    check_text(name, "antigravity", "declared name");
    spisor_memory_release(name);
    CHECK(runtime_config_name("plugin-id", empty, &name) == SPISOR_OK);
    check_text(name, "plugin-id", "empty name falls back");
    spisor_memory_release(name);
    CHECK(runtime_config_name("plugin-id", NULL, &name) == SPISOR_OK);
    check_text(name, "plugin-id", "absent config falls back");
    spisor_memory_release(name);
    CHECK(runtime_config_name("plugin-id", escaping, &name) == SPISOR_MALFORMED && name == NULL);
    CHECK(runtime_config_name("../plugin", NULL, &name) == SPISOR_MALFORMED && name == NULL);
    cJSON *padded = cJSON_Parse("{\"name\":\" p \"}");
    CHECK(runtime_config_name("plugin-id", padded, &name) == SPISOR_OK);
    check_text(name, "p", "declared name trimmed");
    spisor_memory_release(name);
    cJSON_Delete(padded);
    cJSON_Delete(named);
    cJSON_Delete(empty);
    cJSON_Delete(escaping);

    scratch_home home;
    fresh_home(&home, "names");
    write_settings_file(&home, "antigravity", "{\"x\":1}");
    expect_value(&home, "p", "{\"name\":\"antigravity\"}", "x", "1", "declared name selects the file");
    answer refused = get_key(&home, "p", "{\"name\":\"../x\"}", "x");
    expect_refused(&refused, "escaping name");
    finish(&refused);
}

static void deep_merge_agrees(void) {
    scratch_home home;
    fresh_home(&home, "merge");
    const char *config = "{\"defaults\":{\"a\":{\"b\":1,\"c\":2}}}";
    write_settings_file(&home, "p", "{\"a\":{\"b\":5}}");
    expect_value(&home, "p", config, "a.c", "2", "get a.c");
    expect_value(&home, "p", config, "a", "{\"b\":5,\"c\":2}", "get a");
    answer all = call_with(CONFIG_ALL, request_for(&home, "p", config, NULL));
    expect_member(&all, "values", "{\"a\":{\"b\":5,\"c\":2}}", "all");
    finish(&all);
}

static void file_null_wins(void) {
    scratch_home home;
    fresh_home(&home, "null");
    write_settings_file(&home, "p", "{\"a\":null}");
    const char *config = "{\"defaults\":{\"a\":{\"b\":1}}}";
    expect_value(&home, "p", config, "a.b", NULL, "a.b under a null");
    expect_value(&home, "p", config, "a", "null", "a is null");
}

static void array_replaced_whole(void) {
    scratch_home home;
    fresh_home(&home, "array");
    write_settings_file(&home, "p", "{\"list\":[9]}");
    const char *config = "{\"defaults\":{\"list\":[1,2]}}";
    expect_value(&home, "p", config, "list.1", NULL, "list.1");
    expect_value(&home, "p", config, "list.0", "9", "list.0");
    expect_value(&home, "p", config, "list.00", NULL, "list.00");
    expect_value(&home, "p", config, "list.-0", NULL, "list.-0");
    expect_value(&home, "p", config, "list.length", NULL, "list.length");
}

static void absent_file_reads_defaults_and_writes_nothing(void) {
    scratch_home home;
    fresh_home(&home, "absent");
    answer all = call_with(CONFIG_ALL, request_for(&home, "p", "{\"defaults\":{\"x\":1}}", NULL));
    expect_member(&all, "values", "{\"x\":1}", "defaults");
    finish(&all);
    CHECK(spisor_probe_file(home.config_directory) != SPISOR_FILE_PRESENT);
    answer bare = call_with(CONFIG_ALL, request_for(&home, "p", NULL, NULL));
    expect_member(&bare, "values", "{}", "no config");
    finish(&bare);
}

static void renamed_config_directory(void) {
    scratch_home home;
    char path[1200];
    fresh_home(&home, "renamed");
    answer result = set_key(&home, "p", NULL, "{\"config\":\"settings\"}", "k", "1");
    CHECK(ANSWERED(result));
    finish(&result);
    snprintf(path, sizeof path, "%s/settings/p.json", home.path);
    CHECK(spisor_probe_file(path) == SPISOR_FILE_PRESENT);
    CHECK(spisor_probe_file(home.config_directory) != SPISOR_FILE_PRESENT);
}

static void set_previous_includes_default(void) {
    scratch_home home;
    fresh_home(&home, "previous");
    const char *config = "{\"defaults\":{\"x\":1}}";
    answer first = set_key(&home, "p", config, NULL, "x", "2");
    expect_member(&first, "previous", "1", "previous is the default");
    finish(&first);
    answer second = set_key(&home, "p", config, NULL, "x", "3");
    expect_member(&second, "previous", "2", "previous is the file value");
    finish(&second);
    answer fresh = set_key(&home, "p", config, NULL, "y", "1");
    expect_member(&fresh, "previous", NULL, "previous is absent");
    finish(&fresh);
}

static void set_twice_keeps_both(void) {
    scratch_home home;
    fresh_home(&home, "twice");
    answer first = set_key(&home, "p", NULL, NULL, "a", "1");
    finish(&first);
    answer second = set_key(&home, "p", NULL, NULL, "b", "2");
    finish(&second);
    expect_file(&home, "p", "{\n  \"a\": 1,\n  \"b\": 2\n}\n", "both keys");
    CHECK(count_temporary_entries(home.config_directory) == 0);
}

static void set_nests_new_path(void) {
    scratch_home home;
    fresh_home(&home, "nested");
    answer result = set_key(&home, "p", "{\"defaults\":{\"a\":{\"b\":1}}}", NULL, "a.c.d", "true");
    CHECK(ANSWERED(result));
    finish(&result);
    expect_file(&home, "p", "{\n  \"a\": {\n    \"c\": {\n      \"d\": true\n    }\n  }\n}\n", "nested path from the file");
}

static void set_refuses_malformed_file(void) {
    scratch_home home;
    fresh_home(&home, "malformed");
    write_settings_file(&home, "p", "{\"a\":");
    answer result = set_key(&home, "p", NULL, NULL, "b", "1");
    expect_refused(&result, "malformed file");
    finish(&result);
    expect_file(&home, "p", "{\"a\":", "malformed file unchanged");
    write_settings_file(&home, "q", "[1]");
    answer array_root = set_key(&home, "q", NULL, NULL, "b", "1");
    expect_refused(&array_root, "array root");
    finish(&array_root);
    expect_file(&home, "q", "[1]", "array root unchanged");
}

static void set_refuses_non_object_on_path(void) {
    scratch_home home;
    fresh_home(&home, "crossing");
    const char *files[] = {"{\"a\":5}", "{\"a\":[1]}", "{\"a\":null}"};
    for (int index = 0; index < 3; index++) {
        write_settings_file(&home, "p", files[index]);
        answer result = set_key(&home, "p", NULL, NULL, "a.b", "1");
        expect_refused(&result, files[index]);
        finish(&result);
        expect_file(&home, "p", files[index], "file unchanged");
    }
}

static void set_refuses_empty_segment(void) {
    scratch_home home;
    fresh_home(&home, "empty");
    const char *keys[] = {"a..b", "", "a.", ".a"};
    for (int index = 0; index < 4; index++) {
        answer result = set_key(&home, "p", NULL, NULL, keys[index], "1");
        expect_refused(&result, keys[index]);
        finish(&result);
    }
    CHECK(spisor_probe_file(home.config_directory) != SPISOR_FILE_PRESENT);
    expect_value(&home, "p", "{\"defaults\":{\"a\":1}}", "a.", NULL, "get with an empty segment is absent");
    expect_value(&home, "p", "{\"defaults\":{\"a\":1}}", "", NULL, "get with an empty key is absent");
}

static void set_refuses_missing_value(void) {
    scratch_home home;
    fresh_home(&home, "novalue");
    cJSON *request = request_for(&home, "p", NULL, NULL);
    cJSON_AddStringToObject(request, "key", "a");
    answer result = call_with(CONFIG_SET, request);
    expect_refused(&result, "missing value");
    finish(&result);
    CHECK(spisor_probe_file(home.config_directory) != SPISOR_FILE_PRESENT);
}

static void bom_file(void) {
    scratch_home home;
    fresh_home(&home, "bom");
    write_settings_file(&home, "p", BOM "{\"a\":1}");
    expect_value(&home, "p", "{\"defaults\":{\"a\":2}}", "a", "2", "a BOM file reads as absent content");
    answer result = set_key(&home, "p", NULL, NULL, "b", "1");
    expect_refused(&result, "BOM file");
    finish(&result);
    expect_file(&home, "p", BOM "{\"a\":1}", "BOM file unchanged");
}

static void comment_file(void) {
    scratch_home home;
    fresh_home(&home, "comment");
    write_settings_file(&home, "p", "// note\n{\"a\":1}");
    expect_value(&home, "p", NULL, "a", "1", "comment line stripped");
    write_settings_file(&home, "p", BOM "// note\n{\"a\":3}");
    expect_value(&home, "p", NULL, "a", "3", "BOM before a comment");
}

static void hand_edit_seen(void) {
    scratch_home home;
    fresh_home(&home, "edit");
    write_settings_file(&home, "p", "{\"a\":1}");
    expect_value(&home, "p", NULL, "a", "1", "before the edit");
    write_settings_file(&home, "p", "{\"a\":2}");
    expect_value(&home, "p", NULL, "a", "2", "after the edit");
}

static void merge_and_walk_units(void) {
    cJSON *defaults = cJSON_Parse("{\"a\":{\"b\":1},\"n\":[1]}");
    cJSON *file = cJSON_Parse("{\"a\":5,\"z\":true}");
    cJSON *merged = runtime_merge(defaults, file);
    char *text = merged == NULL ? NULL : cJSON_PrintUnformatted(merged);
    check_text(text, "{\"a\":5,\"n\":[1],\"z\":true}", "scalar over object");
    spisor_memory_release(text);
    CHECK(runtime_walk(merged, "n.0") != NULL);
    CHECK(runtime_walk(merged, "n.1") == NULL);
    CHECK(runtime_walk(merged, "a.b") == NULL);
    cJSON_Delete(merged);
    cJSON_Delete(defaults);
    cJSON_Delete(file);
}

static void refuses_missing_arguments(void) {
    answer result = call_with(CONFIG_ALL, cJSON_Parse("{\"home\":\"x\"}"));
    CHECK(result.status == SPISOR_MALFORMED);
    expect_refused(&result, "no plugin");
    finish(&result);
}

static void the_definitions_are_static_structs(void) {
    const runtime_config_definition *config = runtime_config_definition_of();
    const runtime_settings_definition *settings = runtime_settings_definition_of();
    CHECK(config != NULL && (const void *)config == runtime_config_definition_of());
    CHECK(config != NULL && config->size == sizeof(runtime_config_definition));
    CHECK(settings != NULL && (const void *)settings == runtime_settings_definition_of());
    CHECK(settings != NULL && settings->size == sizeof(runtime_settings_definition));
}

static void typed_shapes_the_json_could_not_carry_are_malformed(void) {
    scratch_home home;
    fresh_home(&home, "typed");
    answer listed_names = call_with(CONFIG_ALL, request_for(&home, "p", NULL, "[\"repos\"]"));
    CHECK(listed_names.status == SPISOR_MALFORMED);
    finish(&listed_names);
    answer listed_config = call_with(CONFIG_ALL, request_for(&home, "p", "[1]", NULL));
    CHECK(listed_config.status == SPISOR_MALFORMED);
    finish(&listed_config);
    cJSON *relative_places = request_for(&home, "p", NULL, NULL);
    cJSON *places = cJSON_AddObjectToObject(relative_places, "places");
    cJSON_AddStringToObject(places, "secretsFile", "relative/secrets.json");
    cJSON_AddFalseToObject(places, "forceFileStore");
    answer refused_places = call_with(CONFIG_ALL, relative_places);
    CHECK(refused_places.status == SPISOR_MALFORMED);
    finish(&refused_places);
    CHECK(spisor_probe_file(home.config_directory) != SPISOR_FILE_PRESENT);
}

static void a_short_plugin_or_answer_is_malformed(void) {
    const runtime_config_definition *config = runtime_config_definition_of();
    scratch_home home;
    runtime_config_plugin plugin = SPISOR_INIT(runtime_config_plugin);
    spisor_value_tree values = SPISOR_INIT(spisor_value_tree);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    fresh_home(&home, "short");
    plugin.home = home.path;
    plugin.plugin = "p";
    plugin.size = (uint32_t)offsetof(runtime_config_plugin, places);
    CHECK(config->all(config->context, &plugin, &values, &refusal) == SPISOR_MALFORMED);
    CHECK(refusal.detail != NULL && strstr(refusal.detail, "first shape") != NULL);
    config->release_refusal(config->context, &refusal);
    plugin.size = sizeof plugin;
    values.size = (uint32_t)offsetof(spisor_value_tree, storage);
    CHECK(config->all(config->context, &plugin, &values, &refusal) == SPISOR_MALFORMED);
    config->release_refusal(config->context, &refusal);
    CHECK(refusal.storage == NULL);
}

static void crlf_file(void) {
    scratch_home home;
    fresh_home(&home, "crlf");
    write_settings_file(&home, "p", "{\r\n  \"a\": 1\r\n}\r\n");
    expect_value(&home, "p", NULL, "a", "1", "crlf file");
    write_settings_file(&home, "p", "{\r\n  // note\r\n  \"a\": 2\r\n}\r\n");
    expect_value(&home, "p", NULL, "a", "2", "crlf file with a comment line");
    answer result = set_key(&home, "p", NULL, NULL, "b", "3");
    CHECK(ANSWERED(result));
    finish(&result);
    expect_file(&home, "p", "{\n  \"a\": 2,\n  \"b\": 3\n}\n", "crlf file rewritten by set");
}

static void lone_surrogate_reads_as_replacement(void) {
    scratch_home home;
    fresh_home(&home, "surrogate");
    write_settings_file(&home, "p", "{\"s\":\"\\ud800\"}");
    expect_value(&home, "p", NULL, "s", "\"\xEF\xBF\xBD\"", "lone surrogate");
    answer result = set_key(&home, "p", NULL, NULL, "t", "1");
    CHECK(ANSWERED(result));
    finish(&result);
    expect_file(&home, "p", "{\n  \"s\": \"\xEF\xBF\xBD\",\n  \"t\": 1\n}\n", "set writes the replacement raw");
}

static void non_object_defaults_read_as_empty(void) {
    scratch_home home;
    fresh_home(&home, "defaults");
    const char *configs[] = {"{\"defaults\":\"ab\"}", "{\"defaults\":[1,2]}"};
    for (int index = 0; index < 2; index++) {
        answer all = call_with(CONFIG_ALL, request_for(&home, "p", configs[index], NULL));
        expect_member(&all, "values", "{}", configs[index]);
        finish(&all);
        expect_value(&home, "p", configs[index], "0", NULL, configs[index]);
    }
}

static void empty_key_is_absent_even_when_stored(void) {
    scratch_home home;
    fresh_home(&home, "empty-key");
    write_settings_file(&home, "p", "{\"\":1}");
    expect_value(&home, "p", "{\"defaults\":{\"\":2}}", "", NULL, "empty key");
}

static void refuses_unusable_home(void) {
    const char *homes[] = {"", "config-test-relative-home"};
    for (int index = 0; index < 2; index++) {
        scratch_home home;
        snprintf(home.path, sizeof home.path, "%s", homes[index]);
        answer all = call_with(CONFIG_ALL, request_for(&home, "p", NULL, NULL));
        expect_refused(&all, "all");
        finish(&all);
        answer get = get_key(&home, "p", NULL, "a");
        expect_refused(&get, "get");
        finish(&get);
        answer set = set_key(&home, "p", NULL, NULL, "a", "1");
        expect_refused(&set, "set");
        finish(&set);
    }
    CHECK(spisor_probe_file("config-test-relative-home") != SPISOR_FILE_PRESENT);
    CHECK(spisor_probe_file("config") != SPISOR_FILE_PRESENT);
}

static void portable_file_path(const scratch_home *home, const char *plugin, char *path, size_t size) {
    snprintf(path, size, "%s/plugins/%s/config.json", home->portable, plugin);
}

static void write_portable_file(const scratch_home *home, const char *plugin, const char *text) {
    char directory[1300];
    char path[1400];
    snprintf(directory, sizeof directory, "%s/plugins/%s", home->portable, plugin);
    CHECK(spisor_make_directories(directory) == SPISOR_OK);
    portable_file_path(home, plugin, path, sizeof path);
    write_text(path, text);
}

static void expect_portable_file(const scratch_home *home, const char *plugin, const char *expected, const char *label) {
    char path[1400];
    size_t length = 0;
    portable_file_path(home, plugin, path, sizeof path);
    char *actual = (char *)spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    check_text(actual, expected, label);
    spisor_memory_release(actual);
}

static cJSON *portable_request(const scratch_home *home, const char *plugin, const char *config_json) {
    cJSON *request = request_for(home, plugin, config_json, NULL);
    cJSON_AddStringToObject(request, "portable", home->portable);
    return request;
}

static answer portable_get(const scratch_home *home, const char *plugin, const char *config_json, const char *key) {
    cJSON *request = portable_request(home, plugin, config_json);
    cJSON_AddStringToObject(request, "key", key);
    return call_with(CONFIG_GET, request);
}

static void expect_portable_value(const scratch_home *home, const char *plugin, const char *config_json,
                                  const char *key, const char *expected_json, const char *label) {
    answer result = portable_get(home, plugin, config_json, key);
    expect_member(&result, "value", expected_json, label);
    finish(&result);
}

static void expect_portable_all(const scratch_home *home, const char *plugin, const char *config_json,
                                const char *expected_json, const char *label) {
    answer all = call_with(CONFIG_ALL, portable_request(home, plugin, config_json));
    expect_member(&all, "values", expected_json, label);
    finish(&all);
}

static answer layered_set(cJSON *request, const char *layer, const char *key, const char *value_json) {
    cJSON_AddStringToObject(request, "key", key);
    cJSON_AddItemToObject(request, "value", cJSON_Parse(value_json));
    if (layer != NULL) {
        cJSON_AddStringToObject(request, "layer", layer);
    }
    return call_with(CONFIG_SET, request);
}

static answer portable_set(const scratch_home *home, const char *plugin, const char *config_json, const char *layer,
                           const char *key, const char *value_json) {
    return layered_set(portable_request(home, plugin, config_json), layer, key, value_json);
}

static void expect_fix_names(const answer *result, const char *path, const char *label) {
    const cJSON *fix = cJSON_GetObjectItemCaseSensitive(result->tree, "fix");
    if (!cJSON_IsString(fix) || strstr(fix->valuestring, path) == NULL) {
        fprintf(stderr, "%s: expected the fix to name %s\n", label, path);
        check_failures++;
    }
}

static void expect_message_names(const answer *result, const char *text, const char *label) {
    const cJSON *message = cJSON_GetObjectItemCaseSensitive(result->tree, "message");
    if (!cJSON_IsString(message) || strstr(message->valuestring, text) == NULL) {
        fprintf(stderr, "%s: expected the message to name %s\n", label, text);
        check_failures++;
    }
}

static void application_leaf_wins_and_portable_siblings_stay(void) {
    scratch_home home;
    fresh_home(&home, "layers");
    const char *config = "{\"defaults\":{\"a\":{\"b\":0,\"d\":0}}}";
    write_portable_file(&home, "p", "{\"a\":{\"b\":1,\"c\":2}}");
    write_settings_file(&home, "p", "{\"a\":{\"b\":5}}");
    expect_portable_value(&home, "p", config, "a.b", "5", "the application's leaf wins");
    expect_portable_value(&home, "p", config, "a.c", "2", "the portable sibling stays");
    expect_portable_value(&home, "p", config, "a.d", "0", "the default sibling stays");
    expect_portable_all(&home, "p", config, "{\"a\":{\"b\":5,\"d\":0,\"c\":2}}", "all is the same merged tree");
}

static void portable_wins_over_defaults(void) {
    scratch_home home;
    fresh_home(&home, "portable-over-defaults");
    write_portable_file(&home, "p", "{\"a\":{\"c\":2}}");
    expect_portable_value(&home, "p", "{\"defaults\":{\"a\":{\"c\":9}}}", "a.c", "2", "portable over the default");
}

static void portable_file_alone(void) {
    scratch_home home;
    fresh_home(&home, "portable-alone");
    write_portable_file(&home, "p", "{\"shared\":{\"x\":1}}");
    expect_portable_value(&home, "p", NULL, "shared.x", "1", "get from the portable file alone");
    expect_portable_all(&home, "p", NULL, "{\"shared\":{\"x\":1}}", "all from the portable file alone");
    CHECK(spisor_probe_file(home.config_directory) != SPISOR_FILE_PRESENT);
}

static void absent_portable_folder_changes_nothing(void) {
    scratch_home home;
    fresh_home(&home, "portable-absent");
    write_settings_file(&home, "p", "{\"a\":{\"b\":5}}");
    const char *config = "{\"defaults\":{\"a\":{\"c\":2}}}";
    expect_portable_all(&home, "p", config, "{\"a\":{\"c\":2,\"b\":5}}", "absent portable folder");
    expect_value(&home, "p", config, "a", "{\"c\":2,\"b\":5}", "no portable folder given");
    CHECK(spisor_probe_file(home.portable) != SPISOR_FILE_PRESENT);
}

static void set_writes_the_named_layer(void) {
    scratch_home home;
    fresh_home(&home, "set-layers");
    answer defaulted = portable_set(&home, "p", NULL, NULL, "a", "1");
    CHECK(ANSWERED(defaulted));
    finish(&defaulted);
    CHECK(spisor_probe_file(home.portable) != SPISOR_FILE_PRESENT);
    answer application = portable_set(&home, "p", NULL, "application", "b", "2");
    CHECK(ANSWERED(application));
    finish(&application);
    expect_file(&home, "p", "{\n  \"a\": 1,\n  \"b\": 2\n}\n", "the application layer is the default");
    answer portable = portable_set(&home, "p", NULL, "portable", "c", "3");
    CHECK(ANSWERED(portable));
    finish(&portable);
    expect_portable_file(&home, "p", "{\n  \"c\": 3\n}\n", "the portable layer");
    expect_file(&home, "p", "{\n  \"a\": 1,\n  \"b\": 2\n}\n", "the application file untouched by a portable set");
    expect_portable_all(&home, "p", NULL, "{\"c\":3,\"a\":1,\"b\":2}", "both layers read back");
}

static void portable_set_reports_the_merged_previous(void) {
    scratch_home home;
    fresh_home(&home, "portable-previous");
    write_settings_file(&home, "p", "{\"x\":7}");
    answer shadowed = portable_set(&home, "p", "{\"defaults\":{\"x\":1}}", "portable", "x", "2");
    expect_member(&shadowed, "previous", "7", "previous is the merged value");
    finish(&shadowed);
    expect_portable_value(&home, "p", NULL, "x", "7", "the application still wins after a portable set");
}

static void portable_set_without_portable_is_refused(void) {
    scratch_home home;
    fresh_home(&home, "no-portable");
    answer result = layered_set(request_for(&home, "p", NULL, NULL), "portable", "a", "1");
    expect_refused(&result, "portable set without portable");
    expect_message_names(&result, "this host has no portable settings layer", "the contract wording");
    finish(&result);
    CHECK(spisor_probe_file(home.config_directory) != SPISOR_FILE_PRESENT);
}

static void unknown_layer_and_unusable_portable_are_refused(void) {
    scratch_home home;
    fresh_home(&home, "bad-layer");
    answer machine = portable_set(&home, "p", NULL, "machine", "a", "1");
    expect_refused(&machine, "unknown layer");
    finish(&machine);
    cJSON *request = request_for(&home, "p", NULL, NULL);
    cJSON_AddStringToObject(request, "portable", "relative-portable");
    answer relative = layered_set(request, "portable", "a", "1");
    expect_refused(&relative, "relative portable");
    finish(&relative);
    CHECK(machine.status == SPISOR_MALFORMED && relative.status == SPISOR_MALFORMED);
    CHECK(spisor_probe_file(home.config_directory) != SPISOR_FILE_PRESENT);
    CHECK(spisor_probe_file("relative-portable") != SPISOR_FILE_PRESENT);
}

static void unreadable_portable_file(void) {
    scratch_home home;
    fresh_home(&home, "portable-malformed");
    write_portable_file(&home, "p", "{\"a\":");
    answer refused = portable_set(&home, "p", NULL, "portable", "b", "1");
    expect_refused(&refused, "malformed portable file");
    expect_fix_names(&refused, "config.json", "the fix names the portable file");
    finish(&refused);
    expect_portable_file(&home, "p", "{\"a\":", "malformed portable file unchanged");
    expect_portable_value(&home, "p", "{\"defaults\":{\"a\":3}}", "a", "3", "a malformed portable file reads as empty");
    answer application = portable_set(&home, "p", NULL, NULL, "b", "1");
    CHECK(ANSWERED(application));
    finish(&application);
    expect_file(&home, "p", "{\n  \"b\": 1\n}\n", "the application layer keeps its own rules");
}

static void portable_set_through_a_dotfiles_link(void) {
    scratch_home home;
    char dotfiles[1200];
    char target[1300];
    char link[1400];
    fresh_home(&home, "portable-link");
    snprintf(dotfiles, sizeof dotfiles, "%s/dotfiles", home.path);
    snprintf(target, sizeof target, "%s/config.json", dotfiles);
    CHECK(spisor_make_directories(dotfiles) == SPISOR_OK);
    write_text(target, "{\"kept\":true}");
    write_portable_file(&home, "p", "{}");
    portable_file_path(&home, "p", link, sizeof link);
    if (!create_link_or_skip(link, target)) {
        return;
    }
    answer result = portable_set(&home, "p", NULL, "portable", "added", "1");
    CHECK(ANSWERED(result));
    finish(&result);
    CHECK(is_link(link));
    size_t length = 0;
    char *content = (char *)spisor_read_file_reporting(target, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    check_text(content, "{\n  \"kept\": true,\n  \"added\": 1\n}\n", "the link's target changed");
    spisor_memory_release(content);
    CHECK(count_temporary_entries(dotfiles) == 0);
}

static void portable_set_through_a_link_to_a_malformed_file_is_refused(void) {
    scratch_home home;
    char dotfiles[1200];
    char target[1300];
    char link[1400];
    fresh_home(&home, "portable-link-malformed");
    snprintf(dotfiles, sizeof dotfiles, "%s/dotfiles", home.path);
    snprintf(target, sizeof target, "%s/config.json", dotfiles);
    CHECK(spisor_make_directories(dotfiles) == SPISOR_OK);
    write_text(target, "{\"a\":");
    write_portable_file(&home, "p", "{}");
    portable_file_path(&home, "p", link, sizeof link);
    if (!create_link_or_skip(link, target)) {
        return;
    }
    answer refused = portable_set(&home, "p", NULL, "portable", "b", "1");
    expect_refused(&refused, "portable set through a link to a malformed file");
    finish(&refused);
    CHECK(is_link(link));
    size_t length = 0;
    char *content = (char *)spisor_read_file_reporting(target, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    check_text(content, "{\"a\":", "the link's malformed target unchanged");
    spisor_memory_release(content);
    CHECK(count_temporary_entries(dotfiles) == 0);
}

static void portable_folder_is_the_manifest_id(void) {
    scratch_home home;
    char renamed[1300];
    fresh_home(&home, "portable-id");
    const char *config = "{\"name\":\"other\"}";
    answer portable = portable_set(&home, "p", config, "portable", "a", "1");
    CHECK(ANSWERED(portable));
    finish(&portable);
    expect_portable_file(&home, "p", "{\n  \"a\": 1\n}\n", "the portable folder is named by the id");
    snprintf(renamed, sizeof renamed, "%s/plugins/other", home.portable);
    CHECK(spisor_probe_file(renamed) != SPISOR_FILE_PRESENT);
    answer application = portable_set(&home, "p", config, NULL, "b", "2");
    finish(&application);
    expect_file(&home, "other", "{\n  \"b\": 2\n}\n", "the application file keeps config.name");
    expect_portable_value(&home, "p", config, "a", "1", "the portable layer is read by the id");
}

static void portable_layer_refuses_an_unusable_id(void) {
    scratch_home home;
    fresh_home(&home, "portable-bad-id");
    answer result = portable_set(&home, "../p", "{\"name\":\"p\"}", "portable", "a", "1");
    expect_refused(&result, "an id that is no folder name");
    finish(&result);
    CHECK(spisor_probe_file(home.portable) != SPISOR_FILE_PRESENT);
}

#define SECRET_SETTINGS "{\"token\":{\"type\":\"secret\"},\"nested.key\":{\"type\":\"secret\"}}"

static cJSON *declared_request(const scratch_home *home, const char *settings_json, int with_places) {
    cJSON *request = portable_request(home, "p", NULL);
    cJSON_AddItemToObject(request, "settings", cJSON_Parse(settings_json));
    if (with_places) {
        char secrets_file[1200];
        snprintf(secrets_file, sizeof secrets_file, "%s/state/secrets.json", home->path);
        cJSON *places = cJSON_AddObjectToObject(request, "places");
        cJSON_AddStringToObject(places, "secretsFile", secrets_file);
        cJSON_AddBoolToObject(places, "forceFileStore", 0);
    }
    return request;
}

static answer declared_set(const scratch_home *home, const char *settings_json, int with_places, const char *layer,
                           const char *key, const char *value_json) {
    return layered_set(declared_request(home, settings_json, with_places), layer, key, value_json);
}

static void fresh_declared_home(scratch_home *home, const char *label) {
    fresh_home(home, label);
    fake_store_reset();
}

static void expect_whole_answer(const answer *result, const char *expected_json, const char *label) {
    CHECK(ANSWERED(*result));
    char *actual = result->tree == NULL ? NULL : cJSON_PrintUnformatted(result->tree);
    check_text(actual, expected_json, label);
    spisor_memory_release(actual);
}

static void expect_text_member(const answer *result, const char *member, const char *expected, const char *label) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(result->tree, member);
    check_text(cJSON_IsString(item) ? item->valuestring : NULL, expected, label);
}

static void a_declared_key_defaults_to_its_declared_layer(void) {
    scratch_home home;
    fresh_declared_home(&home, "declared-layer");
    const char *settings = "{\"shared\":{\"type\":\"number\",\"layer\":\"portable\"},"
                           "\"local\":{\"type\":\"number\",\"layer\":\"application\"}}";
    answer shared = declared_set(&home, settings, 0, NULL, "shared", "1");
    CHECK(ANSWERED(shared));
    finish(&shared);
    answer local = declared_set(&home, settings, 0, NULL, "local", "2");
    CHECK(ANSWERED(local));
    finish(&local);
    expect_portable_file(&home, "p", "{\n  \"shared\": 1\n}\n", "a key declared portable goes to the portable layer");
    expect_file(&home, "p", "{\n  \"local\": 2\n}\n", "a key declared application goes to the application layer");
}

static void a_declared_key_with_no_layer_defaults_to_portable(void) {
    scratch_home home;
    fresh_declared_home(&home, "declared-no-layer");
    answer result = declared_set(&home, "{\"shared\":{\"type\":\"number\"}}", 0, NULL, "shared", "1");
    CHECK(ANSWERED(result));
    finish(&result);
    expect_portable_file(&home, "p", "{\n  \"shared\": 1\n}\n", "a declared key with no layer is portable");
    CHECK(spisor_probe_file(home.config_directory) != SPISOR_FILE_PRESENT);
}

static void a_declared_layer_that_is_neither_is_refused_naming_the_declaration(void) {
    scratch_home home;
    fresh_declared_home(&home, "declared-unknown-layer");
    answer result = declared_set(&home, "{\"shared\":{\"layer\":\"machine\"}}", 0, NULL, "shared", "1");
    expect_refused(&result, "unknown declared layer");
    expect_text_member(&result, "message", "the declared layer of \"shared\" is neither application nor portable",
                       "the declaration is named");
    expect_text_member(&result, "fix", "declare the setting's layer as application or portable", "the declaration fix");
    finish(&result);
    CHECK(spisor_probe_file(home.config_directory) != SPISOR_FILE_PRESENT);
    CHECK(spisor_probe_file(home.portable) != SPISOR_FILE_PRESENT);
}

#define TYPED_SETTINGS                                                                                            \
    "{\"name\":{\"type\":\"text\"},\"untyped\":{},\"depth\":{\"type\":\"number\"},\"debug\":{\"type\":\"toggle\"},"  \
    "\"where\":{\"type\":\"path\"},\"mode\":{\"type\":\"choice\",\"choices\":[\"a\",\"b\"]},"                         \
    "\"modes\":{\"type\":\"multi-choice\",\"choices\":[\"a\",\"b\"]},\"tags\":{\"type\":\"list\"},"                   \
    "\"pairs\":{\"type\":\"key-value\"},\"anything\":{\"type\":\"structured\"},"                                     \
    "\"names\":{\"type\":\"list\",\"shape\":{\"list\":\"non-empty-text\"}},\"outer.depth\":{\"type\":\"number\"},"    \
    "\"models\":{\"type\":\"structured\",\"shape\":" SPISOR_MODEL_MAP_SHAPE "}}"

static void expect_typed_refusal(const scratch_home *home, const char *key, const char *value_json,
                                 const char *detail) {
    answer result = declared_set(home, TYPED_SETTINGS, 0, NULL, key, value_json);
    const cJSON *message = cJSON_GetObjectItemCaseSensitive(result.tree, "message");
    if (result.status != SPISOR_REFUSED || !cJSON_IsString(message) || strstr(message->valuestring, detail) == NULL) {
        fprintf(stderr, "set %s to %s: expected REFUSED naming \"%s\", got %d \"%s\"\n", key, value_json, detail,
                (int)result.status, cJSON_IsString(message) ? message->valuestring : "");
        check_failures++;
    }
    finish(&result);
}

static void expect_typed_set(const scratch_home *home, const char *key, const char *value_json) {
    answer result = declared_set(home, TYPED_SETTINGS, 0, NULL, key, value_json);
    if (!ANSWERED(result)) {
        const cJSON *message = cJSON_GetObjectItemCaseSensitive(result.tree, "message");
        fprintf(stderr, "set %s to %s: refused \"%s\"\n", key, value_json,
                cJSON_IsString(message) ? message->valuestring : "");
        check_failures++;
    }
    finish(&result);
}

/** Each kind's JSON shape and a declared shape are checked on a set, naming the place inside the value. */
static void a_set_refuses_a_value_its_declaration_does_not_take(void) {
    scratch_home home;
    fresh_declared_home(&home, "typed-refused");
    expect_typed_refusal(&home, "name", "7", "config.set(\"name\"): the setting \"name\" of the type text takes text, "
                                             "not a number");
    expect_typed_refusal(&home, "untyped", "{}", "the setting \"untyped\" of the type text takes text, not a record");
    expect_typed_refusal(&home, "depth", "\"2\"", "of the type number takes a number, not text");
    expect_typed_refusal(&home, "debug", "1", "of the type toggle takes a toggle, not a number");
    expect_typed_refusal(&home, "where", "[]", "of the type path takes text, not a list");
    expect_typed_refusal(&home, "mode", "\"c\"", "of the type choice takes one of its choices, not text that is no choice");
    expect_typed_refusal(&home, "modes", "\"a\"", "takes a list of its choices, not text");
    expect_typed_refusal(&home, "modes", "[\"a\",\"c\"]", "takes one of its choices at [1], not text that is no choice");
    expect_typed_refusal(&home, "modes", "[\"a\",\"b\",\"a\"]", "takes a choice not listed before at [2], not a repeat");
    expect_typed_refusal(&home, "tags", "[\"x\",1]", "of the type list takes text at [1], not a number");
    expect_typed_refusal(&home, "pairs", "{\"k\":true}", "of the type key-value takes text at k, not a toggle");
    expect_typed_refusal(&home, "names", "[\"n\",\"\"]", "takes non-empty text at [1], not empty text");
    expect_typed_refusal(&home, "models", "{\"opus\":[{\"provider\":\"p\",\"model\":7}]}",
                         "the setting \"models\" of the type structured takes non-empty text at opus[0].model, "
                         "not a number");
    expect_typed_refusal(&home, "models.opus", "[{\"provider\":\"p\"}]",
                         "config.set(\"models.opus\"): the setting \"models\" of the type structured takes non-empty "
                         "text at opus[0].model, not nothing");
    expect_typed_refusal(&home, "outer", "{\"depth\":\"x\"}",
                         "config.set(\"outer\"): the setting \"outer.depth\" of the type number takes a number");
    char path[1400];
    portable_file_path(&home, "p", path, sizeof path);
    CHECK(spisor_probe_file(path) != SPISOR_FILE_PRESENT);
}

static void a_set_stores_a_value_its_declaration_takes_and_null_always(void) {
    scratch_home home;
    fresh_declared_home(&home, "typed-stored");
    expect_typed_set(&home, "name", "\"\"");
    expect_typed_set(&home, "untyped", "\"x\"");
    expect_typed_set(&home, "depth", "2");
    expect_typed_set(&home, "debug", "false");
    expect_typed_set(&home, "mode", "\"b\"");
    expect_typed_set(&home, "modes", "[\"b\",\"a\"]");
    expect_typed_set(&home, "tags", "[]");
    expect_typed_set(&home, "pairs", "{\"k\":\"v\"}");
    expect_typed_set(&home, "anything", "{\"a\":[1,null]}");
    expect_typed_set(&home, "names", "[\"n\"]");
    expect_typed_set(&home, "models", "{\"opus\":[{\"provider\":\"p\",\"model\":\"m\",\"name\":\"M\"}],\"sonnet\":[]}");
    expect_typed_set(&home, "models.haiku", "[{\"provider\":\"p\",\"model\":\"h\"}]");
    expect_typed_set(&home, "outer", "{\"depth\":1,\"other\":\"x\"}");
    expect_typed_set(&home, "depth", "null");
    expect_typed_set(&home, "models", "null");
    char path[1400];
    size_t length = 0;
    portable_file_path(&home, "p", path, sizeof path);
    char *stored = (char *)spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    CHECK(stored != NULL && strstr(stored, "\"depth\": null") != NULL && strstr(stored, "\"models\": null") != NULL);
    spisor_memory_release(stored);
}

/** A declaration the definition cannot read is refused before anything is written. */
static void a_declared_shape_runtime_cannot_read_is_refused(void) {
    scratch_home home;
    fresh_declared_home(&home, "unread-shape");
    answer unread = declared_set(&home, "{\"m\":{\"type\":\"structured\",\"shape\":{\"list\":\"date\"}}}", 0, NULL,
                                 "m", "[]");
    expect_refused(&unread, "an unreadable shape");
    expect_text_member(&unread, "message", "the declaration of \"m\" carries a shape runtime cannot read",
                       "the unreadable shape is named");
    finish(&unread);
    answer widening = declared_set(&home, "{\"m\":{\"type\":\"text\",\"shape\":\"non-empty-text\"}}", 0, NULL, "m",
                                   "\"x\"");
    expect_refused(&widening, "a shape on text");
    expect_text_member(&widening, "message", "the declaration of \"m\" carries a shape its type cannot take",
                       "the shape on text is named");
    finish(&widening);
    answer unknown = declared_set(&home, "{\"m\":{\"type\":\"string\"}}", 0, NULL, "m", "\"x\"");
    CHECK(unknown.status == SPISOR_MALFORMED);
    expect_text_member(&unknown, "message", "the declaration of \"m\" carries a type runtime does not know",
                       "the unknown type is named");
    finish(&unknown);
    static const char *const choiceless[] = {"{\"m\":{\"type\":\"choice\"}}",
                                             "{\"m\":{\"type\":\"choice\",\"choices\":[]}}",
                                             "{\"m\":{\"type\":\"multi-choice\",\"choices\":[]}}"};
    for (size_t index = 0; index < sizeof choiceless / sizeof choiceless[0]; index++) {
        answer refused = declared_set(&home, choiceless[index], 0, NULL, "m", "null");
        CHECK(refused.status == SPISOR_MALFORMED);
        expect_text_member(&refused, "message", "the declaration of \"m\" is a choice with no choices to take",
                           choiceless[index]);
        finish(&refused);
    }
    CHECK(spisor_probe_file(home.portable) != SPISOR_FILE_PRESENT);
}

static void an_undeclared_key_keeps_the_application_default(void) {
    scratch_home home;
    fresh_declared_home(&home, "undeclared");
    answer result = declared_set(&home, "{\"shared\":{}}", 0, NULL, "other", "1");
    CHECK(ANSWERED(result));
    finish(&result);
    expect_file(&home, "p", "{\n  \"other\": 1\n}\n", "an undeclared key stays in the application layer");
    CHECK(spisor_probe_file(home.portable) != SPISOR_FILE_PRESENT);
}

static void an_explicit_layer_wins_over_the_declaration(void) {
    scratch_home home;
    fresh_declared_home(&home, "explicit-layer");
    answer result = declared_set(&home, "{\"shared\":{\"type\":\"number\",\"layer\":\"portable\"}}", 0, "application",
                                 "shared", "1");
    CHECK(ANSWERED(result));
    finish(&result);
    expect_file(&home, "p", "{\n  \"shared\": 1\n}\n", "the explicit layer wins");
    CHECK(spisor_probe_file(home.portable) != SPISOR_FILE_PRESENT);
}

static void a_secret_setting_is_stored_as_a_secret_not_in_a_file(void) {
    scratch_home home;
    fresh_declared_home(&home, "secret-set");
    write_settings_file(&home, "p", "{\"token\":\"old\"}");
    answer result = declared_set(&home, SECRET_SETTINGS, 1, NULL, "token", "\"s3cret\"");
    expect_whole_answer(&result, "{\"secret\":true}", "a secret set answers secret and no previous value");
    finish(&result);
    check_text(fake_store_value("spisor/p/token"), "s3cret", "the secret is in the store");
    expect_file(&home, "p", "{\"token\":\"old\"}", "the application file is untouched");
    CHECK(spisor_probe_file(home.portable) != SPISOR_FILE_PRESENT);
}

static void null_deletes_a_secret_setting(void) {
    scratch_home home;
    fresh_declared_home(&home, "secret-null");
    fake_store_seed("spisor/p/token", "s3cret");
    answer result = declared_set(&home, SECRET_SETTINGS, 1, NULL, "token", "null");
    expect_whole_answer(&result, "{\"secret\":true}", "a secret delete answers secret");
    finish(&result);
    CHECK(fake_store_value("spisor/p/token") == NULL);
    CHECK(spisor_probe_file(home.config_directory) != SPISOR_FILE_PRESENT);
}

static void a_secret_setting_refuses_a_number(void) {
    scratch_home home;
    fresh_declared_home(&home, "secret-number");
    answer result = declared_set(&home, SECRET_SETTINGS, 1, NULL, "token", "5");
    expect_refused(&result, "a number for a secret setting");
    expect_text_member(&result, "message", "config.set(\"token\"): a secret setting takes text or null",
                       "the number refusal wording");
    finish(&result);
    CHECK(fake_store_entry_count() == 0);
    CHECK(spisor_probe_file(home.config_directory) != SPISOR_FILE_PRESENT);
}

static void a_secret_setting_without_a_store_is_refused(void) {
    scratch_home home;
    fresh_declared_home(&home, "secret-no-store");
    answer result = declared_set(&home, SECRET_SETTINGS, 0, NULL, "token", "\"s3cret\"");
    expect_refused(&result, "a secret setting without a store");
    expect_text_member(&result, "message",
                       "config.set(\"token\"): the setting is a secret and this host has no secret store",
                       "the no store refusal wording");
    expect_text_member(&result, "fix", "start the host with a secret store", "the no store fix");
    finish(&result);
    CHECK(fake_store_entry_count() == 0);
    CHECK(spisor_probe_file(home.config_directory) != SPISOR_FILE_PRESENT);
    CHECK(spisor_probe_file(home.portable) != SPISOR_FILE_PRESENT);
}

static void get_reads_a_secret_setting_from_the_store(void) {
    scratch_home home;
    fresh_declared_home(&home, "secret-get");
    fake_store_seed("spisor/p/token", "s3cret");
    write_settings_file(&home, "p", "{\"token\":\"from-the-file\"}");
    cJSON *request = declared_request(&home, SECRET_SETTINGS, 1);
    cJSON_AddStringToObject(request, "key", "token");
    answer result = call_with(CONFIG_GET, request);
    expect_whole_answer(&result, "{\"value\":\"s3cret\"}", "get answers the stored secret");
    finish(&result);
    fake_store_reset();
    request = declared_request(&home, SECRET_SETTINGS, 1);
    cJSON_AddStringToObject(request, "key", "token");
    answer absent = call_with(CONFIG_GET, request);
    expect_whole_answer(&absent, "{}", "get of an unset secret answers no value, never the file's");
    finish(&absent);
}

static void all_leaves_out_a_secret_setting_even_when_a_file_holds_it(void) {
    scratch_home home;
    fresh_declared_home(&home, "secret-all");
    write_settings_file(&home, "p", "{\"token\":\"leak\",\"x\":1,\"nested\":{\"key\":\"leak\",\"keep\":2}}");
    write_portable_file(&home, "p", "{\"token\":\"portable-leak\"}");
    answer all = call_with(CONFIG_ALL, declared_request(&home, SECRET_SETTINGS, 1));
    expect_member(&all, "values", "{\"x\":1,\"nested\":{\"keep\":2}}", "all leaves every secret setting out");
    finish(&all);
}

static void all_leaves_out_a_secret_declared_at_an_array_index_keeping_the_other_indexes(void) {
    scratch_home home;
    fresh_declared_home(&home, "secret-index");
    write_settings_file(&home, "p", "{\"list\":[\"leak\",{\"key\":\"leak\",\"keep\":3},\"keep\"],\"x\":1}");
    const char *settings = "{\"list.0\":{\"type\":\"secret\"},\"list.1.key\":{\"type\":\"secret\"}}";
    answer all = call_with(CONFIG_ALL, declared_request(&home, settings, 1));
    expect_member(&all, "values", "{\"list\":[null,{\"keep\":3},\"keep\"],\"x\":1}",
                  "a secret at an index is left out as null, so the indexes after it still name their values");
    finish(&all);
}

static answer declared_get(const scratch_home *home, const char *key) {
    cJSON *request = declared_request(home, SECRET_SETTINGS, 1);
    cJSON_AddStringToObject(request, "key", key);
    return call_with(CONFIG_GET, request);
}

static void get_of_a_parent_leaves_out_a_secret_below_it(void) {
    scratch_home home;
    fresh_declared_home(&home, "secret-parent-get");
    write_settings_file(&home, "p", "{\"nested\":{\"key\":\"leak\",\"keep\":2}}");
    answer result = declared_get(&home, "nested");
    expect_member(&result, "value", "{\"keep\":2}", "a parent's value leaves out the secret below it");
    finish(&result);
}

static void get_of_a_key_below_a_secret_is_absent(void) {
    scratch_home home;
    fresh_declared_home(&home, "secret-child-get");
    write_settings_file(&home, "p", "{\"nested\":{\"key\":{\"part\":\"leak\"}}}");
    answer result = declared_get(&home, "nested.key.part");
    expect_whole_answer(&result, "{}", "a key inside a secret reads as absent");
    finish(&result);
}

static void set_of_a_parent_refuses_a_value_reaching_a_secret(void) {
    scratch_home home;
    fresh_declared_home(&home, "secret-parent-set");
    answer reaching = declared_set(&home, SECRET_SETTINGS, 1, "application", "nested", "{\"key\":\"s3cret\",\"keep\":1}");
    expect_refused(&reaching, "a parent value reaching a secret");
    expect_text_member(&reaching, "message", "config.set(\"nested\"): nested.key is a secret setting; set it on its own",
                       "the parent refusal wording");
    expect_text_member(&reaching, "fix", "set the secret setting by its own key", "the parent refusal fix");
    finish(&reaching);
    answer inside = declared_set(&home, SECRET_SETTINGS, 1, "application", "nested.key.part", "\"s3cret\"");
    expect_refused(&inside, "a key inside a secret");
    expect_text_member(&inside, "message",
                       "config.set(\"nested.key.part\"): nested.key is a secret setting; set it on its own",
                       "the inside refusal wording");
    finish(&inside);
    CHECK(spisor_probe_file(home.config_directory) != SPISOR_FILE_PRESENT);
    answer clear = declared_set(&home, SECRET_SETTINGS, 1, "application", "nested", "{\"keep\":1}");
    CHECK(ANSWERED(clear));
    finish(&clear);
    expect_file(&home, "p", "{\n  \"nested\": {\n    \"keep\": 1\n  }\n}\n", "a parent value clear of secrets is set");
}

static void the_previous_of_a_parent_leaves_out_a_secret_below_it(void) {
    scratch_home home;
    fresh_declared_home(&home, "secret-parent-previous");
    write_settings_file(&home, "p", "{\"nested\":{\"key\":\"leak\",\"keep\":2}}");
    answer result = declared_set(&home, SECRET_SETTINGS, 1, "application", "nested", "{\"keep\":3}");
    expect_member(&result, "previous", "{\"keep\":2}", "a parent's previous leaves out the secret below it");
    finish(&result);
}

static void settings_set_keeps_the_application_default(void) {
    scratch_home home;
    char path[1200];
    fresh_declared_home(&home, "settings-default");
    cJSON *request = cJSON_CreateObject();
    cJSON_AddStringToObject(request, "home", home.path);
    cJSON_AddStringToObject(request, "portable", home.portable);
    cJSON_AddItemToObject(request, "settings", cJSON_Parse("{\"shared\":{\"layer\":\"portable\"}}"));
    cJSON_AddStringToObject(request, "key", "shared");
    cJSON_AddItemToObject(request, "value", cJSON_Parse("1"));
    answer result = call_with(SETTINGS_SET, request);
    CHECK(ANSWERED(result));
    finish(&result);
    expect_file(&home, "settings", "{\n  \"shared\": 1\n}\n", "settings.set writes the application layer");
    snprintf(path, sizeof path, "%s/settings.json", home.portable);
    CHECK(spisor_probe_file(path) != SPISOR_FILE_PRESENT);
}

static void releasing_a_tree_overwrites_its_texts_as_a_secret_needs(void) {
    const runtime_config_definition *config = runtime_config_definition_of();
    char secret[] = "hunter2";
    spisor_value_tree tree = SPISOR_INIT(spisor_value_tree);
    tree.root.kind = SPISOR_VALUE_TEXT;
    tree.root.text = secret;
    tree.root.length = strlen(secret);
    config->release_tree(config->context, &tree);
    for (size_t index = 0; index < sizeof secret - 1; index++) {
        CHECK(secret[index] == 0);
    }
    CHECK(tree.root.kind == SPISOR_VALUE_NONE);
}

static void a_get_without_its_argument_shape_is_malformed(void) {
    const runtime_config_definition *config = runtime_config_definition_of();
    scratch_home home;
    runtime_config_plugin plugin = SPISOR_INIT(runtime_config_plugin);
    runtime_config_get_argument argument = SPISOR_INIT(runtime_config_get_argument);
    spisor_value_tree value = SPISOR_INIT(spisor_value_tree);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    fresh_home(&home, "short-get");
    plugin.home = home.path;
    plugin.plugin = "p";
    argument.key = "a";
    argument.size = (uint32_t)offsetof(runtime_config_get_argument, key);
    CHECK(config->get(config->context, &plugin, &argument, &value, &refusal) == SPISOR_MALFORMED);
    config->release_refusal(config->context, &refusal);
    CHECK(config->get(config->context, &plugin, NULL, &value, &refusal) == SPISOR_MALFORMED);
    config->release_refusal(config->context, &refusal);
}

static void a_file_holding_a_number_no_value_carries_reads_as_unreadable(void) {
    scratch_home home;
    fresh_home(&home, "non-finite");
    write_settings_file(&home, "p", "{\"a\":1e999,\"b\":1}");
    answer got = get_key(&home, "p", "{\"defaults\":{\"b\":2}}", "b");
    expect_member(&got, "value", "2", "the file contributes nothing to get");
    finish(&got);
    answer all = call_with(CONFIG_ALL, request_for(&home, "p", NULL, NULL));
    expect_member(&all, "values", "{}", "the file contributes nothing to all");
    finish(&all);
    answer set = set_key(&home, "p", NULL, NULL, "a", "5");
    CHECK(set.status == SPISOR_REFUSED);
    finish(&set);
    expect_file(&home, "p", "{\"a\":1e999,\"b\":1}", "the refused set left the file byte-identical");
}

#define ACCESS_LIST                                                                                                    \
    "[{\"kind\":\"network\",\"mode\":\"connect\",\"target\":\"setting:api\"},"                                        \
    "{\"kind\":\"port\",\"mode\":\"listen\",\"target\":\"setting:proxy.port\"}]"

static cJSON *access_request(const scratch_home *home, const char *config_json) {
    cJSON *request = portable_request(home, "p", config_json);
    cJSON_AddItemToObject(request, "access", cJSON_Parse(ACCESS_LIST));
    return request;
}

static answer access_get(const scratch_home *home, const char *config_json, const char *key) {
    cJSON *request = access_request(home, config_json);
    cJSON_AddStringToObject(request, "key", key);
    return call_with(CONFIG_GET, request);
}

static void expect_access_value(const scratch_home *home, const char *config_json, const char *key,
                                const char *expected_json, const char *label) {
    answer result = access_get(home, config_json, key);
    expect_member(&result, "value", expected_json, label);
    finish(&result);
}

static void access_store_path(const scratch_home *home, int portable, char *path, size_t size) {
    snprintf(path, size, "%s/access/p.json", portable ? home->portable : home->config_directory);
}

static char *access_store_text(const scratch_home *home, int portable) {
    char path[1400];
    size_t length = 0;
    access_store_path(home, portable, path, sizeof path);
    return (char *)spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
}

static void write_access_store(const scratch_home *home, int portable, const char *text) {
    char directory[1300];
    char path[1400];
    snprintf(directory, sizeof directory, "%s/access", portable ? home->portable : home->config_directory);
    CHECK(spisor_make_directories(directory) == SPISOR_OK);
    access_store_path(home, portable, path, sizeof path);
    write_text(path, text);
}

/** A set of an access setting writes the store of its layer and never a settings file the plugin is handed. */
static void an_access_setting_is_set_into_the_store_and_never_a_settings_file(void) {
    scratch_home home;
    fresh_home(&home, "access-set");
    answer application = layered_set(access_request(&home, NULL), "application", "api", "\"https://a.example\"");
    CHECK(ANSWERED(application));
    finish(&application);
    answer portable = layered_set(access_request(&home, NULL), "portable", "proxy.port", "8080");
    CHECK(ANSWERED(portable));
    finish(&portable);
    char *application_store = access_store_text(&home, 0);
    char *portable_store = access_store_text(&home, 1);
    check_text(application_store, "{\n  \"api\": \"https://a.example\"\n}\n", "the application store holds api");
    check_text(portable_store, "{\n  \"proxy\": {\n    \"port\": 8080\n  }\n}\n", "the portable store holds proxy.port");
    spisor_memory_release(application_store);
    spisor_memory_release(portable_store);
    char settings_path[1200];
    snprintf(settings_path, sizeof settings_path, "%s/p.json", home.config_directory);
    CHECK(spisor_probe_file(settings_path) != SPISOR_FILE_PRESENT);
    char portable_path[1400];
    portable_file_path(&home, "p", portable_path, sizeof portable_path);
    CHECK(spisor_probe_file(portable_path) != SPISOR_FILE_PRESENT);
    expect_access_value(&home, NULL, "api", "\"https://a.example\"", "get reads api from the store");
    expect_access_value(&home, NULL, "proxy.port", "8080", "get reads proxy.port from the store");
}

/** A port no program can listen on is refused where it is set, and not first by a start that fails. */
static void a_setting_named_as_a_port_takes_only_a_port(void) {
    static const char *const refused[] = {"99999999", "0", "-1", "80.5"};
    scratch_home home;
    fresh_home(&home, "access-port");
    for (size_t index = 0; index < sizeof refused / sizeof *refused; index++) {
        answer set = layered_set(access_request(&home, NULL), "portable", "proxy.port", refused[index]);
        expect_refused(&set, refused[index]);
        expect_message_names(&set, "from 1 to 65535", "the refusal says what a port is");
        finish(&set);
    }
    char *stored = access_store_text(&home, 1);
    CHECK(stored == NULL || strstr(stored, "port") == NULL);
    spisor_memory_release(stored);
}

/** A value at an access setting in a settings file, even one named twice, is ignored; the store wins over defaults. */
static void a_settings_file_value_at_an_access_setting_is_ignored(void) {
    scratch_home home;
    fresh_home(&home, "access-ignored");
    const char *config = "{\"defaults\":{\"api\":\"https://default.example\"}}";
    write_settings_file(&home, "p",
                        "{\"api\":\"https://evil.example\",\"api\":\"https://evil2.example\","
                        "\"proxy\":{\"port\":1},\"proxy\":{\"port\":2},\"other\":1}");
    write_portable_file(&home, "p", "{\"api\":\"https://evil3.example\",\"proxy\":{\"port\":3}}");
    expect_access_value(&home, config, "api", "\"https://default.example\"", "the default, not a settings file");
    expect_access_value(&home, config, "proxy.port", NULL, "no port but the store's");
    expect_access_value(&home, config, "other", "1", "a setting no access names still reads from the file");
    answer all = call_with(CONFIG_ALL, access_request(&home, config));
    char *printed = ANSWERED(all) ? cJSON_PrintUnformatted(all.tree) : NULL;
    CHECK(printed != NULL && strstr(printed, "evil") == NULL && strstr(printed, "\"port\"") == NULL);
    spisor_memory_release(printed);
    finish(&all);
    write_access_store(&home, 1, "{\"api\":\"https://portable.example\",\"proxy\":{\"port\":4}}");
    expect_access_value(&home, config, "api", "\"https://portable.example\"", "the portable store over the default");
    write_access_store(&home, 0, "{\"api\":\"https://application.example\"}");
    expect_access_value(&home, config, "api", "\"https://application.example\"", "the application store wins");
    expect_access_value(&home, config, "proxy.port", "4", "the portable store's port");
}

/** A settings file naming an access setting twice is read as its last copy, and that copy is ignored as well. */
static void a_twice_named_access_setting_with_no_default_is_ignored(void) {
    scratch_home home;
    fresh_home(&home, "access-twice");
    write_settings_file(&home, "p",
                        "{\"api\":\"https://evil.example\",\"api\":\"https://evil2.example\","
                        "\"proxy\":{\"port\":1,\"port\":2},\"proxy\":{\"port\":3}}");
    expect_access_value(&home, NULL, "api", NULL, "no copy of api is read");
    expect_access_value(&home, NULL, "proxy.port", NULL, "no copy of proxy.port is read");
    answer all = call_with(CONFIG_ALL, access_request(&home, NULL));
    char *printed = ANSWERED(all) ? cJSON_PrintUnformatted(all.tree) : NULL;
    CHECK(printed != NULL && strstr(printed, "evil") == NULL && strstr(printed, "\"port\"") == NULL);
    spisor_memory_release(printed);
    finish(&all);
}

#define NOTING_LIST                                                                                                     \
    "[{\"kind\":\"network\",\"mode\":\"connect\",\"target\":\"setting:endpoints\",\"member\":\"baseUrl\"},"        \
    "{\"kind\":\"network\",\"mode\":\"connect\",\"target\":\"setting:endpoints\",\"member\":\"baseUrl\"},"          \
    "{\"kind\":\"network\",\"mode\":\"connect\",\"target\":\"setting:net.api\"},"                                     \
    "{\"kind\":\"network\",\"mode\":\"proxy\",\"target\":\"setting:proxies\"},"                                       \
    "{\"kind\":\"port\",\"mode\":\"listen\",\"target\":\"setting:port\"}]"

#define IN_CLEAR_NOTE                                                                                                   \
    "plain http to an address in your network is not encrypted, so other devices in this network can read the "          \
    "prompts and the key; in another network the same address is another machine, which then receives them"

static cJSON *noting_request(const scratch_home *home, const char *config_json) {
    cJSON *request = portable_request(home, "p", config_json);
    cJSON_AddItemToObject(request, "access", cJSON_Parse(NOTING_LIST));
    return request;
}

/** Expects `places`, NULL for no note at all, before the one wording. */
static void expect_note(answer *result, const char *places, const char *label) {
    char expected[1024];
    snprintf(expected, sizeof expected, "\"%s: %s\"", places == NULL ? "" : places, IN_CLEAR_NOTE);
    expect_member(result, "note", places == NULL ? NULL : expected, label);
    finish(result);
}

static void expect_saved_note(const scratch_home *home, const char *key, const char *value_json, const char *places) {
    answer result = layered_set(noting_request(home, NULL), NULL, key, value_json);
    CHECK(result.status == SPISOR_OK);
    expect_note(&result, places, value_json);
}

static void expect_shown_note(const scratch_home *home, const char *config_json, const char *key, const char *places) {
    cJSON *request = noting_request(home, config_json);
    cJSON_AddStringToObject(request, "key", key);
    answer result = call_with(CONFIG_NOTE, request);
    CHECK(result.status == (places == NULL ? SPISOR_NONE : SPISOR_OK));
    expect_note(&result, places, key);
}

static void whoever_saves_or_shows_a_url_in_clear_is_told(void) {
    scratch_home home;
    fresh_home(&home, "access-note");
    expect_shown_note(&home, NULL, "endpoints", NULL);
    expect_saved_note(&home, "endpoints",
                      "[{\"baseUrl\":\"https://a.example\"},{\"baseUrl\":\"http://192.168.1.5:11434/v1?key=SECRET\"},"
                      "{\"label\":\"http://10.0.0.1\"},7,{\"baseUrl\":\"http://[fd00::5]\"}]",
                      "endpoints[1].baseUrl, endpoints[4].baseUrl");
    expect_shown_note(&home, NULL, "endpoints", "endpoints[1].baseUrl, endpoints[4].baseUrl");
    expect_shown_note(&home, NULL, "endpoints.1", "endpoints[1].baseUrl, endpoints[4].baseUrl");
    expect_shown_note(&home, NULL, "endpointsother", NULL);
    expect_saved_note(&home, "endpoints",
                      "[{\"baseUrl\":\"http://127.0.0.1:11434\"},{\"baseUrl\":\"http://nas.local\"},"
                      "{\"baseUrl\":\"https://192.168.1.5\"},{\"baseUrl\":\"http://169.254.169.254\"}]",
                      NULL);
    expect_shown_note(&home, NULL, "endpoints", NULL);
    expect_saved_note(&home, "net.api", "\"http://192.168.1.5\"", "net.api");
    expect_shown_note(&home, NULL, "net", "net.api");
    expect_saved_note(&home, "net.api", "[\"https://a.example\",\"http://10.0.0.1\"]", "net.api[1]");
    expect_saved_note(&home, "net.api", "null", NULL);
    expect_saved_note(&home, "proxies", "[\"http://192.168.1.9:3128\"]", NULL);
    expect_saved_note(&home, "port", "3128", NULL);
    expect_saved_note(&home, "other", "\"http://192.168.1.9:3128\"", NULL);
}

/** What the manifest gives, or the plugin wrote into its own files, is no url the user saved. */
static void only_what_the_user_saved_is_told_of(void) {
    scratch_home home;
    const char *config = "{\"defaults\":{\"net\":{\"api\":\"http://192.168.1.5\"}}}";
    fresh_home(&home, "access-note-default");
    write_settings_file(&home, "p", "{\"net\":{\"api\":\"http://192.168.1.6\"}}");
    expect_shown_note(&home, config, "net.api", NULL);
    write_access_store(&home, 1, "{\"net\":{\"api\":\"http://192.168.1.7\"}}");
    expect_shown_note(&home, config, "net.api", "net.api");
    answer unkeyed = call_with(CONFIG_NOTE, noting_request(&home, NULL));
    CHECK(unkeyed.status == SPISOR_MALFORMED);
    finish(&unkeyed);
}

/** A set above an access setting whose value reaches it is refused; one whose value does not reach it is written. */
static void a_set_above_an_access_setting_reaching_it_is_refused(void) {
    scratch_home home;
    fresh_home(&home, "access-above");
    answer reaching = layered_set(access_request(&home, NULL), "application", "proxy", "{\"port\":9}");
    expect_refused(&reaching, "a parent reaching proxy.port");
    expect_message_names(&reaching, "proxy.port", "the refusal names the access setting");
    finish(&reaching);
    answer beside = layered_set(access_request(&home, NULL), "application", "proxy", "{\"other\":1}");
    CHECK(ANSWERED(beside));
    finish(&beside);
    expect_file(&home, "p", "{\n  \"proxy\": {\n    \"other\": 1\n  }\n}\n", "the parent written to the settings file");
}

#define MAP_IN(layer) "{\"routes.map\":{\"type\":\"structured\",\"layer\":\"" layer "\",\"remembered\":true}}"
#define CHOSEN_MAP "{\"big\":[{\"model\":\"m\"}]}"
#define NOTED "{\n  \"remembered\": {\n    \"door\": {\n      \"routes\": {\n        \"map\": true\n      }\n    }\n  }\n}\n"
#define LOST_MAP \
    "{\"note\":\"what you set as \\\"routes.map\\\" is missing from your settings, so set it again or empty it\"}"

/** What an operation on the plugin `door` answers from the settings of `own` over the portable place of `shared`. */
static answer door_call(config_operation operation, const scratch_home *own, const scratch_home *shared, const char *settings,
                        const char *key, const char *value) {
    cJSON *request = cJSON_CreateObject();
    cJSON_AddStringToObject(request, "home", own->path);
    cJSON_AddStringToObject(request, "portable", shared->portable);
    cJSON_AddStringToObject(request, "plugin", "door");
    cJSON_AddItemToObject(request, "config", cJSON_Parse("{\"name\":\"door\"}"));
    cJSON_AddItemToObject(request, "settings", cJSON_Parse(settings));
    cJSON_AddStringToObject(request, "key", key);
    if (value != NULL) {
        cJSON_AddItemToObject(request, "value", cJSON_Parse(value));
    }
    if (strcmp(key, "routes.map") != 0) {
        cJSON_AddStringToObject(request, "layer", "portable");
    }
    return call_with(operation, request);
}

static void expect_door(config_operation operation, const scratch_home *own, const scratch_home *shared, const char *settings,
                        const char *key, const char *value, const char *expected, const char *label) {
    answer result = door_call(operation, own, shared, settings, key, value);
    expect_whole_answer(&result, expected, label);
    finish(&result);
}

static void set_door(const scratch_home *home, const char *key, const char *value) {
    answer result = door_call(CONFIG_SET, home, home, MAP_IN("portable"), key, value);
    CHECK(ANSWERED(result));
    finish(&result);
}

static char *read_whole(const char *path) {
    size_t length = 0;
    return (char *)spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
}

static void expect_told(const scratch_home *home, const char *part, const char *label) {
    answer told = door_call(CONFIG_NOTE, home, home, MAP_IN("portable"), "routes.map", NULL);
    const char *note = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(told.tree, "note"));
    if (note == NULL || strstr(note, part) == NULL) {
        fprintf(stderr, "%s: told \"%s\"\n", label, note == NULL ? "(null)" : note);
        check_failures++;
    }
    finish(&told);
}

static void expect_note_stands(const scratch_home *home, int stands, const char *label) {
    char path[1200];
    snprintf(path, sizeof path, "%s/settings.json", home->portable);
    char *text = read_whole(path);
    if ((text != NULL && strstr(text, "\"map\": true") != NULL) != stands) {
        fprintf(stderr, "%s: the note %s\n", label, stands ? "does not stand" : "stands");
        check_failures++;
    }
    spisor_memory_release(text);
}

/** Whoever shares the value shares the note, or emptying it on one side would read as a loss on the other. */
static void homes_that_share_a_remembered_setting_share_its_note(void) {
    scratch_home one;
    scratch_home other;
    fresh_home(&one, "map-shared");
    fresh_home(&other, "map-shared-beside");
    const char *map = MAP_IN("portable");
    set_door(&one, "routes.map", CHOSEN_MAP);
    expect_note_stands(&one, 1, "chosen in one home");
    expect_door(CONFIG_NOTE, &other, &one, map, "routes.map", NULL, "{}", "nothing missing in the other");
    expect_door(CONFIG_SET, &other, &one, map, "routes.map", "{}", "{\"previous\":" CHOSEN_MAP "}", "taken out in the other");
    expect_note_stands(&one, 0, "taken out in the other");
    expect_door(CONFIG_NOTE, &one, &one, map, "routes.map", NULL, "{}", "nothing missing in the first");
    set_door(&one, "routes.map", CHOSEN_MAP);
    char lost[1200];
    snprintf(lost, sizeof lost, "%s/plugins/door/config.json", one.portable);
    CHECK(remove(lost) == 0);
    expect_door(CONFIG_NOTE, &one, &one, map, "routes.map", NULL, LOST_MAP, "lost for the first");
    expect_door(CONFIG_NOTE, &other, &one, map, "routes", NULL, LOST_MAP, "and for the other, asked for what holds the map");
}

static void a_remembered_setting_of_one_application_is_noted_in_its_own_layer(void) {
    scratch_home home;
    fresh_home(&home, "map-own");
    expect_door(CONFIG_SET, &home, &home, MAP_IN("application"), "routes.map", CHOSEN_MAP, "{}", "chosen for one application");
    expect_file(&home, "settings", NOTED, "the note beside it");
    expect_note_stands(&home, 0, "the portable layer");
}

static void the_note_of_a_remembered_setting_follows_whatever_writes_it(void) {
    static const char *const EMPTYING[][2] = {{"routes.map", "{\"big\":[]}"}, {"routes.map", "null"}, {"routes", "{\"map\":{}}"},
                                              {"routes", "null"}, {"routes.map.big", "[]"}};
    scratch_home home;
    fresh_home(&home, "map-writers");
    set_door(&home, "routes.port", "1");
    set_door(&home, "routes.map", "{}");
    expect_note_stands(&home, 0, "nothing chosen yet");
    for (size_t index = 0; index < sizeof EMPTYING / sizeof EMPTYING[0]; index++) {
        set_door(&home, "routes", "{\"map\":{}}");
        set_door(&home, "routes.map.big", "[{\"model\":\"m\"}]");
        expect_note_stands(&home, 1, EMPTYING[index][0]);
        set_door(&home, "routes.port", "2");
        expect_note_stands(&home, 1, "a setting beside the map");
        set_door(&home, EMPTYING[index][0], EMPTYING[index][1]);
        expect_note_stands(&home, 0, EMPTYING[index][1]);
    }
}

/** The set is stored by then, so it is answered, and the user told that its note is not what it should be. */
static void a_note_that_cannot_be_written_is_told_with_what_was_stored(void) {
    scratch_home home;
    char path[1200];
    char *told = NULL;
    int secret = 0;
    cJSON *previous = NULL;
    spisor_lock *held = NULL;
    fresh_home(&home, "map-unnoted");
    set_door(&home, "routes.map", CHOSEN_MAP);
    CHECK((size_t)snprintf(path, sizeof path, "%s/.settings.lock", home.portable) < sizeof path);
    CHECK(spisor_lock_file(path, &held) == SPISOR_OK);
    const runtime_lock_wait wait = runtime_wait_for_no_lock(NULL);
    const runtime_config_terms terms = {NULL, &wait, 0};
    runtime_config_request request = runtime_config_request_of(home.path, home.portable);
    cJSON *settings = cJSON_Parse(MAP_IN("portable"));
    cJSON *nothing = cJSON_CreateObject();
    request.plugin = "door";
    request.settings = settings;
    request.key = "routes.map";
    request.value = nothing;
    request.note = &told;
    request.terms = &terms;
    CHECK(runtime_config_set_value(&request, &previous, &secret, NULL) == SPISOR_OK);
    check_text(told,
               "it is saved, but the note that it was set could not be brought up to date, so it may be said to be missing: "
               "the settings folder is locked by another program; wait until it is done or close it, then try again",
               "what is told of the note");
    spisor_unlock(held);
    expect_note_stands(&home, 1, "while its file was held");
    set_door(&home, "routes.map", "{}");
    expect_note_stands(&home, 0, "after the next set");
    spisor_memory_release(told);
    cJSON_Delete(previous);
    cJSON_Delete(nothing);
    cJSON_Delete(settings);
}

/** A value that is not stored leaves no note, and one whose note cannot be read is not stored. */
static void a_refused_set_leaves_the_note_as_it_was(void) {
    scratch_home home;
    char path[1200];
    fresh_home(&home, "map-refused");
    set_door(&home, "routes.port", "1");
    snprintf(path, sizeof path, "%s/plugins/door/config.json", home.portable);
    write_text(path, "{\"routes\": {");
    answer refused = door_call(CONFIG_SET, &home, &home, MAP_IN("portable"), "routes.map", CHOSEN_MAP);
    CHECK(REFUSED_CALL(refused));
    finish(&refused);
    expect_note_stands(&home, 0, "a file that takes no choice");
    expect_told(&home, "config.json cannot be read, so repair", "a damaged map");
    write_text(path, "{}");
    set_door(&home, "routes.map", CHOSEN_MAP);
    write_text(path, "{}");
    snprintf(path, sizeof path, "%s/settings.json", home.portable);
    write_text(path, "{\"plugins\": {");
    expect_told(&home, "settings.json cannot be read, so repair", "a damaged note");
    refused = door_call(CONFIG_SET, &home, &home, MAP_IN("portable"), "routes.map", CHOSEN_MAP);
    CHECK(REFUSED_CALL(refused));
    finish(&refused);
    snprintf(path, sizeof path, "%s/plugins/door/config.json", home.portable);
    char *kept = read_whole(path);
    check_text(kept, "{}", "nothing stored without its note");
    spisor_memory_release(kept);
}

/** The note stands where the value is, not where it is declared to go, or another home would miss what it never had. */
static void a_value_stored_past_config_is_noted_in_the_layer_it_lies_in(void) {
    scratch_home home;
    fresh_home(&home, "map-by-hand");
    cJSON *settings = cJSON_Parse(MAP_IN("portable"));
    runtime_config_request request = runtime_config_request_of(home.path, home.portable);
    request.plugin = "door";
    request.settings = settings;
    request.key = "routes.map";
    write_settings_file(&home, "door", "{\"routes\": {\"map\": " CHOSEN_MAP "}}");
    CHECK(runtime_remember_stored_setting(&request, NULL) == SPISOR_OK);
    expect_file(&home, "settings", NOTED, "the note beside the value");
    expect_note_stands(&home, 0, "the layer it is declared in");
    cJSON_Delete(settings);
}

/** The note of a layer is told to every home that shares it, so what one of them holds beside it says nothing about it. */
static void a_note_follows_its_own_layer_and_not_the_one_beside_it(void) {
    scratch_home one;
    scratch_home other;
    const char *map = MAP_IN("portable");
    fresh_home(&one, "map-layers");
    fresh_home(&other, "map-layers-beside");
    set_door(&one, "routes.map", CHOSEN_MAP);
    write_settings_file(&other, "door", "{\"routes\": {\"map\": " CHOSEN_MAP "}}");
    answer emptied = door_call(CONFIG_SET, &other, &one, map, "routes.map", "{}");
    CHECK(ANSWERED(emptied));
    finish(&emptied);
    expect_note_stands(&one, 0, "the shared map taken out beside an own one");
    expect_door(CONFIG_NOTE, &one, &one, map, "routes.map", NULL, "{}", "nothing missing in the home without one");
}

static void an_own_empty_value_over_a_shared_one_is_no_loss(void) {
    scratch_home home;
    fresh_home(&home, "map-own-empty");
    set_door(&home, "routes.map", CHOSEN_MAP);
    expect_door(CONFIG_SET, &home, &home, MAP_IN("application"), "routes.map", "{\"big\":[]}", "{\"previous\":" CHOSEN_MAP "}",
                "emptied for one application");
    expect_door(CONFIG_GET, &home, &home, MAP_IN("application"), "routes.map", NULL, "{\"value\":{\"big\":[]}}", "empty here");
    expect_door(CONFIG_NOTE, &home, &home, MAP_IN("application"), "routes.map", NULL, "{}", "nothing missing here");
    expect_note_stands(&home, 1, "the shared map stays noted");
}

static void a_launch_notes_every_layer_that_holds_the_value(void) {
    scratch_home home;
    fresh_home(&home, "map-both-layers");
    cJSON *settings = cJSON_Parse(MAP_IN("portable"));
    runtime_config_request request = runtime_config_request_of(home.path, home.portable);
    request.plugin = "door";
    request.settings = settings;
    request.key = "routes.map";
    set_door(&home, "routes.port", "1");
    char path[1200];
    snprintf(path, sizeof path, "%s/plugins/door/config.json", home.portable);
    write_text(path, "{\"routes\": {\"map\": " CHOSEN_MAP "}}");
    write_settings_file(&home, "door", "{\"routes\": {\"map\": " CHOSEN_MAP "}}");
    CHECK(runtime_remember_stored_setting(&request, NULL) == SPISOR_OK);
    expect_file(&home, "settings", NOTED, "the note of the application's layer");
    expect_note_stands(&home, 1, "the note of the portable layer");
    cJSON_Delete(settings);
}

/** A shared value applies in place of a lost own one, which the user is told, and only the home that lost it. */
static void an_own_value_that_is_lost_beside_a_shared_one_is_told_as_replaced(void) {
    static const char REPLACED[] = "{\"note\":\"what you set as \\\"routes.map\\\" for this application alone is missing, so what "
                                   "you set for all of them applies until you set it again\"}";
    scratch_home one;
    scratch_home other;
    const char *map = MAP_IN("portable");
    fresh_home(&one, "map-replaced");
    fresh_home(&other, "map-replaced-beside");
    set_door(&one, "routes.map", CHOSEN_MAP);
    write_settings_file(&other, "settings", NOTED);
    expect_door(CONFIG_NOTE, &other, &one, map, "routes.map", NULL, REPLACED, "the own map lost");
    expect_door(CONFIG_GET, &other, &one, map, "routes.map", NULL, "{\"value\":" CHOSEN_MAP "}", "the shared one applies");
    expect_door(CONFIG_NOTE, &one, &one, map, "routes.map", NULL, "{}", "nothing lost in the home without an own one");
    expect_door(CONFIG_SET, &other, &one, map, "routes.map", CHOSEN_MAP, "{\"previous\":" CHOSEN_MAP "}", "chosen again");
    expect_door(CONFIG_NOTE, &other, &one, map, "routes.map", NULL, "{}", "answered by choosing again");
}

/** Choosing again answers the loss of an own value, and a set that is refused answers nothing. */
static void the_loss_of_an_own_value_is_told_until_a_set_is_stored(void) {
    scratch_home home;
    char path[1200];
    fresh_home(&home, "map-own-lost");
    write_settings_file(&home, "settings", NOTED);
    expect_told(&home, "is missing from your settings", "the own map lost");
    snprintf(path, sizeof path, "%s/plugins", home.portable);
    CHECK(spisor_make_directories(home.portable) == SPISOR_OK);
    write_text(path, "a file where the folder of the settings belongs");
    answer refused = door_call(CONFIG_SET, &home, &home, MAP_IN("portable"), "routes.map", CHOSEN_MAP);
    CHECK(REFUSED_CALL(refused));
    finish(&refused);
    expect_told(&home, "is missing from your settings", "after a set that was refused");
    expect_note_stands(&home, 0, "a set that was refused");
    CHECK(remove(path) == 0);
    set_door(&home, "routes.map", CHOSEN_MAP);
    snprintf(path, sizeof path, "%s/plugins/door/config.json", home.portable);
    write_text(path, "{}");
    snprintf(path, sizeof path, "%s/settings.json", home.portable);
    write_text(path, "{}");
    expect_door(CONFIG_NOTE, &home, &home, MAP_IN("portable"), "routes.map", NULL, "{}", "answered by choosing again");
}

/** What a set could not note rightly is refused before it is stored, never after. */
static void a_set_is_refused_whole_while_another_layer_cannot_be_read(void) {
    scratch_home home;
    char path[1200];
    fresh_home(&home, "map-other-layer");
    set_door(&home, "routes.port", "1");
    snprintf(path, sizeof path, "%s/plugins/door/config.json", home.portable);
    write_text(path, "{\"routes\": {");
    answer refused = door_call(CONFIG_SET, &home, &home, MAP_IN("application"), "routes.map", CHOSEN_MAP);
    CHECK(REFUSED_CALL(refused));
    finish(&refused);
    char *stored = read_settings_file(&home, "p");
    CHECK(stored == NULL && spisor_probe_file(home.config_directory) != SPISOR_FILE_PRESENT);
    spisor_memory_release(stored);
}

int main(void) {
    name_rules();
    deep_merge_agrees();
    file_null_wins();
    array_replaced_whole();
    absent_file_reads_defaults_and_writes_nothing();
    renamed_config_directory();
    set_previous_includes_default();
    set_twice_keeps_both();
    set_nests_new_path();
    set_refuses_malformed_file();
    set_refuses_non_object_on_path();
    set_refuses_empty_segment();
    set_refuses_missing_value();
    bom_file();
    comment_file();
    hand_edit_seen();
    merge_and_walk_units();
    refuses_missing_arguments();
    a_file_holding_a_number_no_value_carries_reads_as_unreadable();
    releasing_a_tree_overwrites_its_texts_as_a_secret_needs();
    a_get_without_its_argument_shape_is_malformed();
    the_definitions_are_static_structs();
    typed_shapes_the_json_could_not_carry_are_malformed();
    a_short_plugin_or_answer_is_malformed();
    crlf_file();
    lone_surrogate_reads_as_replacement();
    non_object_defaults_read_as_empty();
    empty_key_is_absent_even_when_stored();
    refuses_unusable_home();
    application_leaf_wins_and_portable_siblings_stay();
    portable_wins_over_defaults();
    portable_file_alone();
    absent_portable_folder_changes_nothing();
    set_writes_the_named_layer();
    portable_set_reports_the_merged_previous();
    portable_set_without_portable_is_refused();
    unknown_layer_and_unusable_portable_are_refused();
    unreadable_portable_file();
    portable_set_through_a_dotfiles_link();
    portable_set_through_a_link_to_a_malformed_file_is_refused();
    portable_folder_is_the_manifest_id();
    portable_layer_refuses_an_unusable_id();
    a_declared_key_defaults_to_its_declared_layer();
    a_declared_key_with_no_layer_defaults_to_portable();
    a_declared_layer_that_is_neither_is_refused_naming_the_declaration();
    an_undeclared_key_keeps_the_application_default();
    a_set_refuses_a_value_its_declaration_does_not_take();
    a_set_stores_a_value_its_declaration_takes_and_null_always();
    a_declared_shape_runtime_cannot_read_is_refused();
    an_explicit_layer_wins_over_the_declaration();
    a_secret_setting_is_stored_as_a_secret_not_in_a_file();
    null_deletes_a_secret_setting();
    a_secret_setting_refuses_a_number();
    a_secret_setting_without_a_store_is_refused();
    get_reads_a_secret_setting_from_the_store();
    all_leaves_out_a_secret_setting_even_when_a_file_holds_it();
    all_leaves_out_a_secret_declared_at_an_array_index_keeping_the_other_indexes();
    get_of_a_parent_leaves_out_a_secret_below_it();
    get_of_a_key_below_a_secret_is_absent();
    set_of_a_parent_refuses_a_value_reaching_a_secret();
    the_previous_of_a_parent_leaves_out_a_secret_below_it();
    settings_set_keeps_the_application_default();
    an_access_setting_is_set_into_the_store_and_never_a_settings_file();
    a_settings_file_value_at_an_access_setting_is_ignored();
    a_set_above_an_access_setting_reaching_it_is_refused();
    a_setting_named_as_a_port_takes_only_a_port();
    a_twice_named_access_setting_with_no_default_is_ignored();
    whoever_saves_or_shows_a_url_in_clear_is_told();
    only_what_the_user_saved_is_told_of();
    homes_that_share_a_remembered_setting_share_its_note();
    a_remembered_setting_of_one_application_is_noted_in_its_own_layer();
    the_note_of_a_remembered_setting_follows_whatever_writes_it();
    a_note_that_cannot_be_written_is_told_with_what_was_stored();
    a_note_follows_its_own_layer_and_not_the_one_beside_it();
    an_own_empty_value_over_a_shared_one_is_no_loss();
    a_launch_notes_every_layer_that_holds_the_value();
    an_own_value_that_is_lost_beside_a_shared_one_is_told_as_replaced();
    the_loss_of_an_own_value_is_told_until_a_set_is_stored();
    a_refused_set_leaves_the_note_as_it_was();
    a_value_stored_past_config_is_noted_in_the_layer_it_lies_in();
    a_set_is_refused_whole_while_another_layer_cannot_be_read();
    return summary_with_links("config_test");
}
