#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <string.h>

#include "catalog_call.h"
#include "check.h"
#include "config.h"
#include "host_facts.h"
#include "runtime/config.h"
#include "runtime/places.h"
#include "runtime/ui.h"
#include "runtime_testing_fixture.h"
#include "spisor/allocation.h"
#include "spisor/json_allocation.h"
#include "spisor/json_value.h"
#include "tree_snapshot.h"

#define LOADER "test-loader"
#define ALPHA                                                                                                      \
    "{\"id\": \"alpha\", \"version\": \"1.0.0\", \"entry\": \"index.js\", \"config\": {\"defaults\": {\"depth\": 2}}," \
    " \"settings\": {\"depth\": {\"type\": \"number\", \"layer\": \"application\"}, \"token\": {\"type\": \"secret\"},"    \
    " \"mode\": {\"type\": \"choice\", \"choices\": [\"a\", \"b\"]},"                                              \
    " \"tags\": {\"type\": \"list\", \"shape\": {\"list\": \"non-empty-text\"}}}}"
#define BETA "{\"id\": \"beta\", \"version\": \"2.0.0\", \"entry\": \"index.js\"}"
#define GAMMA "{\"id\": \"gamma\", \"version\": \"3.0.0\", \"entry\": \"index.js\"}"
#define TRAVEL(id)                                                                                                 \
    "{\"id\": \"" id "\", \"version\": \"1.0.0\", \"entry\": \"index.js\", \"actions\": {\"add\": {\"inputs\": "      \
    "{\"town\": {\"type\": \"text\"}}, \"ready\": {\"file\": \"towns.json\", \"input\": \"town\"}}}}"
#define TOWNS "{\"ready\": [{\"id\": \"ulm\", \"label\": \"Ulm\", \"notes\": [\"on the river\"]}]}"
#define FILE_REFERENCE \
    "{\"plugin.json\": {\"url\": \"plugin.json\", \"sha256\": \"" \
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\", \"size\": 3}}"

/** A home laid out with its places resolved, and the session read from it. */
typedef struct session_home {
    laid_out home;
    spisor_value_tree manifests[3];
    runtime_testing_install installs[3];
    runtime_places_answer places;
    spisor_status status;
    runtime_ui_session_answer answer;
    spisor_refusal refusal;
} session_home;

static const runtime_ui_definition *ui(void) {
    return (const runtime_ui_definition *)runtime_ui_definition_of();
}

static const runtime_places_definition *places_service(void) {
    return (const runtime_places_definition *)runtime_places_definition_of();
}

/** Lays out host_id's home with the plugins of `manifests`, the first given settings, and resolves its places. */
static void lay_out_session_home(session_home *home, const char *label, const char *host_id,
                                 const char *const *manifests, size_t count, const spisor_value *first_settings) {
    runtime_boot_library libraries[2];
    runtime_testing_home_argument argument;
    runtime_places_resolve_argument resolve = SPISOR_INIT(runtime_places_resolve_argument);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    memset(home, 0, sizeof *home);
    home->answer.size = (uint32_t)sizeof home->answer;
    home->refusal.size = (uint32_t)sizeof home->refusal;
    start_parent(label);
    for (size_t index = 0; index < count; index++) {
        home->manifests[index] = tree_of(parsed(manifests[index]));
        home->installs[index].manifest = &home->manifests[index].root;
        home->installs[index].entry_source = entry_source;
        home->installs[index].settings = index == 0 ? first_settings : NULL;
    }
    default_libraries(libraries);
    argument = home_argument(base, home->installs, count, libraries);
    argument.host_id = host_id;
    home->home = lay_out_argument(&argument);
    CHECK(home->home.status == SPISOR_OK);
    home->places.size = (uint32_t)sizeof home->places;
    resolve.environment = home->home.answer.variables;
    resolve.environment_count = home->home.answer.variable_count;
    CHECK(places_service()->resolve(NULL, &resolve, &home->places, &refusal) == SPISOR_OK);
    places_service()->release_refusal(NULL, &refusal);
}

static void open_session(session_home *home, const char *loader) {
    runtime_ui_session_argument argument = SPISOR_INIT(runtime_ui_session_argument);
    ui()->release_session_answer(NULL, &home->answer);
    ui()->release_refusal(NULL, &home->refusal);
    argument.places = &home->places;
    argument.loader = loader;
    home->status = ui()->session(NULL, &argument, &home->answer, &home->refusal);
}

/** open_session with the home's own environment and NO_COLOR set to no_color, the answer's size `answer_size`. */
static void open_session_with_no_color(session_home *home, const char *no_color, uint32_t answer_size) {
    runtime_ui_session_argument argument = SPISOR_INIT(runtime_ui_session_argument);
    runtime_variable environment[64];
    size_t count = home->home.answer.variable_count;
    CHECK(count < 64);
    for (size_t index = 0; index < count && index < 63; index++) {
        environment[index] = home->home.answer.variables[index];
    }
    environment[count] = (runtime_variable){"NO_COLOR", no_color};
    ui()->release_session_answer(NULL, &home->answer);
    ui()->release_refusal(NULL, &home->refusal);
    home->answer.size = answer_size;
    argument.places = &home->places;
    argument.loader = LOADER;
    argument.environment = environment;
    argument.environment_count = count + 1;
    home->status = ui()->session(NULL, &argument, &home->answer, &home->refusal);
    home->answer.size = (uint32_t)sizeof home->answer;
}

static void finish_session_home(session_home *home) {
    ui()->release_session_answer(NULL, &home->answer);
    ui()->release_refusal(NULL, &home->refusal);
    places_service()->release_answer(NULL, &home->places);
    testing()->release_home_answer(NULL, &home->home.answer);
    testing()->release_refusal(NULL, &home->home.refusal);
    for (size_t index = 0; index < 3; index++) {
        spisor_value_release(&home->manifests[index]);
    }
    finish_parent();
}

static const char *value_text(const spisor_value *record, const char *key) {
    const spisor_value *member = record == NULL ? NULL : spisor_value_member(record, key, strlen(key));
    return member != NULL && member->kind == SPISOR_VALUE_TEXT ? member->text : NULL;
}

static const char *row_id(const spisor_value *group, size_t index) {
    return group != NULL && index < group->count ? value_text(&group->items[index], "id") : NULL;
}

static const runtime_setting_declaration *declaration_of(const runtime_config_plugin *config, const char *key) {
    for (size_t index = 0; index < config->setting_count; index++) {
        if (strcmp(config->settings[index].key, key) == 0) {
            return &config->settings[index];
        }
    }
    return NULL;
}

/** What config's get answers for key through the plugin's config, as text: a number printed, NULL for none. */
static void expect_config_value(const runtime_config_plugin *config, const char *key, const char *expected) {
    const runtime_config_definition *service = (const runtime_config_definition *)runtime_config_definition_of();
    runtime_config_get_argument argument = SPISOR_INIT(runtime_config_get_argument);
    spisor_value_tree value = SPISOR_INIT(spisor_value_tree);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    char printed[64] = "";
    argument.key = key;
    CHECK(service->get(NULL, config, &argument, &value, &refusal) == SPISOR_OK);
    if (value.root.kind == SPISOR_VALUE_TEXT) {
        snprintf(printed, sizeof printed, "%s", value.root.text);
    } else if (value.root.kind == SPISOR_VALUE_NUMBER) {
        snprintf(printed, sizeof printed, "%g", value.root.number);
    }
    check_text(printed, expected, key);
    service->release_tree(NULL, &value);
    service->release_refusal(NULL, &refusal);
}

/** Sets key to the value of value_json through the plugin's config, as the settings view writes, answering the status. */
static spisor_status set_through_config(const runtime_config_plugin *config, const char *key, const char *value_json) {
    const runtime_config_definition *service = (const runtime_config_definition *)runtime_config_definition_of();
    runtime_settings_change change = SPISOR_INIT(runtime_settings_change);
    runtime_config_set_answer answer = SPISOR_INIT(runtime_config_set_answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_value_tree value = SPISOR_INIT(spisor_value_tree);
    cJSON *json = cJSON_Parse(value_json);
    spisor_status status = spisor_value_of_json(json, &value);
    change.key = key;
    change.value = &value.root;
    if (status == SPISOR_OK) {
        status = service->set(NULL, config, &change, &answer, &refusal);
    }
    service->release_set_answer(NULL, &answer);
    service->release_refusal(NULL, &refusal);
    spisor_value_release(&value);
    cJSON_Delete(json);
    return status;
}

/** The description's choices and shape reach the config the settings view writes through, and its sets are checked. */
static void expect_declared_checks(const runtime_config_plugin *config) {
    const runtime_setting_declaration *mode = declaration_of(config, "mode");
    const runtime_setting_declaration *tags = declaration_of(config, "tags");
    CHECK(mode != NULL && mode->choices != NULL && mode->choices->kind == SPISOR_VALUE_LIST && mode->shape == NULL);
    CHECK(tags != NULL && tags->shape != NULL && tags->shape->kind == SPISOR_VALUE_RECORD && tags->choices == NULL);
    CHECK(set_through_config(config, "mode", "\"c\"") == SPISOR_REFUSED);
    CHECK(set_through_config(config, "tags", "[\"\"]") == SPISOR_REFUSED);
    CHECK(set_through_config(config, "tags", "[\"t\"]") == SPISOR_OK);
}

static void expect_alpha_config(const session_home *home, const runtime_ui_session_plugin *alpha) {
    const runtime_config_plugin *config = alpha->config;
    const runtime_setting_declaration *depth = declaration_of(config, "depth");
    const runtime_setting_declaration *token = declaration_of(config, "token");
    check_text(config->plugin, "alpha", "the config's plugin");
    check_text(config->home, home->home.answer.home, "the config's home");
    check_text(config->portable, home->places.portable, "the config's portable place");
    CHECK(config->names == NULL && config->config != NULL && config->setting_count == 4);
    CHECK(depth != NULL && depth->layer == RUNTIME_SETTINGS_LAYER_APPLICATION);
    check_text(depth == NULL ? NULL : depth->type, "number", "depth's type");
    CHECK(token != NULL && token->layer == RUNTIME_SETTINGS_LAYER_DEFAULT);
    check_text(token == NULL ? NULL : token->type, "secret", "token's type");
    CHECK(config->places != NULL && config->places->force_file_store == home->places.force_file_store);
    check_text(config->places == NULL ? NULL : config->places->secrets_file, home->places.secrets_file,
               "the secrets file");
    expect_config_value(config, "greeting", "hi");
    expect_config_value(config, "depth", "2");
    expect_declared_checks(config);
}

static void a_loader_answers_each_enabled_plugin_with_its_description_and_config(void) {
    static const char *const manifests[2] = {ALPHA, BETA};
    session_home home;
    spisor_value_tree settings = tree_of(parsed("{\"greeting\": \"hi\"}"));
    lay_out_session_home(&home, "two-plugins", LOADER, manifests, 2, &settings.root);
    char *before = tree_snapshot(parent, NULL);
    open_session(&home, LOADER);
    char *after = tree_snapshot(parent, NULL);
    CHECK(home.status == SPISOR_OK);
    check_text(after, before, "the home after a session");
    check_text(home.answer.host, LOADER, "the session's host");
    CHECK(home.answer.plugin_count == 2 && home.answer.descriptions != NULL &&
          home.answer.descriptions->count == 2);
    if (home.status == SPISOR_OK && home.answer.plugin_count == 2) {
        check_text(home.answer.plugins[0].id, "alpha", "the first plugin");
        check_text(home.answer.plugins[0].version, "1.0.0", "alpha's version");
        check_text(home.answer.plugins[1].id, "beta", "the second plugin");
        CHECK(home.answer.plugins[1].description == &home.answer.descriptions->items[1]);
        check_text(value_text(home.answer.plugins[0].description, "entry"), "index.js", "alpha's description");
        expect_alpha_config(&home, &home.answer.plugins[0]);
        check_text(home.answer.plugins[1].config->plugin, "beta", "beta's config");
        CHECK(home.answer.plugins[1].config->setting_count == 0);
    }
    CHECK(home.answer.ui != NULL && home.answer.ui->kind == SPISOR_VALUE_RECORD && home.answer.ui->count == 0);
    CHECK(home.answer.installed != NULL && home.answer.installed->count == 2);
    check_text(row_id(home.answer.installed, 0), "alpha", "the first installed row");
    CHECK(home.answer.detected != NULL && home.answer.detected->count == 0);
    CHECK(home.answer.available != NULL && home.answer.available->count == 0);
    CHECK(home.answer.problems != NULL && home.answer.problems->count == 0);
    CHECK(home.answer.source_count == 1 && home.answer.sources[0].kind == RUNTIME_CATALOG_LOCAL);
    spisor_memory_release(before);
    spisor_memory_release(after);
    spisor_value_release(&settings);
    finish_session_home(&home);
}

static void no_loader_answers_spisor_hosts_own_layer(void) {
    static const char *const manifests[1] = {GAMMA};
    session_home home;
    cJSON *refusal = NULL;
    cJSON *ui_settings = parsed("{\"theme\": \"dark\"}");
    lay_out_session_home(&home, "own-layer", "spisor-host", manifests, 1, NULL);
    CHECK(runtime_set_ecosystem_setting(home.home.answer.home, home.places.portable, "ui", ui_settings,
                                        RUNTIME_SETTINGS_LAYER_APPLICATION, &refusal));
    open_session(&home, NULL);
    CHECK(home.status == SPISOR_OK && home.answer.plugin_count == 1);
    check_text(home.answer.host, "spisor-host", "the session's host");
    check_text(home.answer.plugin_count == 1 ? home.answer.plugins[0].id : NULL, "gamma", "spisor-host's plugin");
    check_text(value_text(home.answer.ui, "theme"), "dark", "the host's ui settings");
    open_session(&home, LOADER);
    CHECK(home.status == SPISOR_REFUSED && strstr(home.refusal.detail, LOADER) != NULL);
    cJSON_Delete(ui_settings);
    cJSON_Delete(refusal);
    finish_session_home(&home);
}

static void no_loader_refuses_while_spisor_host_is_not_registered(void) {
    static const char *const manifests[1] = {ALPHA};
    session_home home;
    lay_out_session_home(&home, "unregistered", LOADER, manifests, 1, NULL);
    open_session(&home, NULL);
    CHECK(home.status == SPISOR_REFUSED && strstr(home.refusal.detail, "spisor-host") != NULL);
    finish_session_home(&home);
}

/** A catalog item for plugin id at version written in language, its one file a placeholder the session never fetches. */
static void list_plugin_item_in(cJSON *items, const char *id, const char *version, const char *language) {
    char item[512];
    snprintf(item, sizeof item, "{\"kind\": \"plugin\", \"language\": \"%s\", \"latest\": \"%s\", \"versions\": {\"%s\": {\"files\": %s}}}",
             language, version, version, FILE_REFERENCE);
    cJSON_AddItemToObject(items, id, parsed(item));
}

static void list_plugin_item(cJSON *items, const char *id, const char *version) {
    list_plugin_item_in(items, id, version, "typescript");
}

/** Writes index as the catalog the home's one local source names. */
static void write_catalog_index(const cJSON *index) {
    char *printed = cJSON_PrintUnformatted(index);
    char *catalog = runtime_joined(base, "catalog/index.json");
    write_text(catalog, printed);
    spisor_memory_release(catalog);
    cJSON_free(printed);
}

/** Rewrites the installed manifest of the plugin at `install` with `from` replaced by `to`, of the same length. */
static char *rewrite_manifest(const session_home *home, size_t install, const char *from, const char *to) {
    char *manifest = runtime_joined(home->home.answer.installs[install].bundle, "plugin.json");
    size_t length = 0;
    uint8_t *content = spisor_read_file_reporting(manifest, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    char *text = content == NULL ? NULL : spisor_memory_allocate_zeroed(length + 1, 1);
    char *at;
    CHECK(text != NULL && strlen(from) == strlen(to));
    if (text != NULL) {
        memcpy(text, content, length);
    }
    at = text == NULL ? NULL : strstr(text, from);
    CHECK(at != NULL);
    if (at != NULL) {
        memcpy(at, to, strlen(to));
        CHECK(spisor_replace_file(manifest, (const uint8_t *)text, length) == SPISOR_OK);
    }
    spisor_memory_release(text);
    spisor_memory_release(content);
    return manifest;
}

/** The one problem the session answered, checked to name id at version (NULL for none) and to hold `detail`. */
static void expect_one_problem(const session_home *home, const char *id, const char *version, const char *detail) {
    const spisor_value *problems = home->answer.problems;
    const spisor_value *problem = problems != NULL && problems->count == 1 ? &problems->items[0] : NULL;
    const char *problem_detail = value_text(problem, "detail");
    CHECK(home->status == SPISOR_OK && problem != NULL);
    check_text(value_text(problem, "id"), id, "the problem's plugin");
    if (version == NULL) {
        CHECK(value_text(problem, "version") == NULL);
    } else {
        check_text(value_text(problem, "version"), version, "the problem's version");
    }
    CHECK(problem_detail != NULL && strstr(problem_detail, detail) != NULL);
    CHECK(value_text(problem, "fix") != NULL);
}

static void one_broken_plugin_of_two_answers_the_other_and_a_problem_naming_its_manifest(void) {
    static const char *const manifests[2] = {ALPHA, BETA};
    session_home home;
    cJSON *index = parsed("{\"format\": 2, \"items\": {}}");
    lay_out_session_home(&home, "one-broken", LOADER, manifests, 2, NULL);
    char *manifest = rewrite_manifest(&home, 0, "{\"id\"", "x\"id\"");
    list_plugin_item(cJSON_GetObjectItemCaseSensitive(index, "items"), "alpha", "1.0.0");
    list_plugin_item(cJSON_GetObjectItemCaseSensitive(index, "items"), "beta", "2.0.0");
    write_catalog_index(index);
    open_session(&home, LOADER);
    CHECK(home.status == SPISOR_OK && home.answer.plugin_count == 1);
    check_text(home.answer.plugin_count == 1 ? home.answer.plugins[0].id : NULL, "beta", "the plugin left");
    CHECK(home.answer.descriptions != NULL && home.answer.descriptions->count == 1);
    expect_one_problem(&home, "alpha", "1.0.0", home.home.answer.installs[0].bundle);
    CHECK(home.answer.installed != NULL && home.answer.installed->count == 1);
    check_text(row_id(home.answer.installed, 0), "beta", "the installed row");
    CHECK(home.answer.detected != NULL && home.answer.detected->count == 0);
    CHECK(home.answer.available != NULL && home.answer.available->count == 0);
    cJSON_Delete(index);
    spisor_memory_release(manifest);
    finish_session_home(&home);
}

static void an_unreadable_manifest_is_a_problem_saying_it_cannot_be_read(void) {
    static const char *const manifests[1] = {ALPHA};
    session_home home;
    lay_out_session_home(&home, "unreadable", LOADER, manifests, 1, NULL);
    char *manifest = rewrite_manifest(&home, 0, "{\"id\"", "x\"id\"");
    open_session(&home, LOADER);
    CHECK(home.status == SPISOR_OK && home.answer.plugin_count == 0);
    expect_one_problem(&home, "alpha", "1.0.0", "cannot be read");
    expect_one_problem(&home, "alpha", "1.0.0", home.home.answer.installs[0].bundle);
    spisor_memory_release(manifest);
    finish_session_home(&home);
}

static void a_manifest_its_scope_refuses_is_a_problem_naming_it(void) {
    static const char *const manifests[1] = {ALPHA};
    session_home home;
    lay_out_session_home(&home, "scope-refused", LOADER, manifests, 1, NULL);
    char *manifest = rewrite_manifest(&home, 0, "\"application\"", "\"applicatio_\"");
    open_session(&home, LOADER);
    CHECK(home.status == SPISOR_OK && home.answer.plugin_count == 0);
    expect_one_problem(&home, "alpha", "1.0.0", manifest);
    expect_one_problem(&home, "alpha", "1.0.0", "applicatio_");
    spisor_memory_release(manifest);
    finish_session_home(&home);
}

static void an_enabled_plugin_with_no_version_installed_is_a_problem_not_available(void) {
    static const char *const manifests[1] = {ALPHA};
    session_home home;
    cJSON *refusal = NULL;
    cJSON *enabled = cJSON_CreateTrue();
    cJSON *index = parsed("{\"format\": 2, \"items\": {}}");
    lay_out_session_home(&home, "not-installed", LOADER, manifests, 1, NULL);
    CHECK(runtime_set_ecosystem_setting(home.home.answer.home, home.places.portable, "plugins.omega.enabled", enabled,
                                        RUNTIME_SETTINGS_LAYER_APPLICATION, &refusal));
    list_plugin_item(cJSON_GetObjectItemCaseSensitive(index, "items"), "omega", "0.1.0");
    write_catalog_index(index);
    open_session(&home, LOADER);
    CHECK(home.status == SPISOR_OK && home.answer.plugin_count == 1);
    expect_one_problem(&home, "omega", "0.1.0", "enabled but not installed");
    CHECK(home.answer.available != NULL && home.answer.available->count == 0);
    CHECK(home.answer.detected != NULL && home.answer.detected->count == 0);
    cJSON_Delete(index);
    cJSON_Delete(enabled);
    cJSON_Delete(refusal);
    finish_session_home(&home);
}

static void sources_that_yield_no_catalog_are_one_problem_and_the_plugins_still_answer(void) {
    static const char *const manifests[1] = {ALPHA};
    session_home home;
    lay_out_session_home(&home, "no-catalog", LOADER, manifests, 1, NULL);
    char *catalog = runtime_joined(base, "catalog/index.json");
    CHECK(remove(catalog) == 0);
    open_session(&home, LOADER);
    CHECK(home.status == SPISOR_OK && home.answer.plugin_count == 1);
    expect_one_problem(&home, "catalog", NULL, "no catalog source yields a catalog");
    CHECK(home.answer.source_count == 1);
    spisor_memory_release(catalog);
    finish_session_home(&home);
}

static void the_groups_split_the_catalog_by_what_runs_and_what_is_cached(void) {
    static const char *const manifests[2] = {ALPHA, BETA};
    session_home home;
    cJSON *refusal = NULL;
    cJSON *disabled = cJSON_CreateFalse();
    cJSON *index = parsed("{\"format\": 2, \"items\": {}}");
    cJSON *items = cJSON_GetObjectItemCaseSensitive(index, "items");
    lay_out_session_home(&home, "groups", LOADER, manifests, 2, NULL);
    CHECK(runtime_set_ecosystem_setting(home.home.answer.home, home.places.portable, "plugins.beta.enabled", disabled,
                                        RUNTIME_SETTINGS_LAYER_APPLICATION, &refusal));
    list_plugin_item(items, "alpha", "1.0.0");
    list_plugin_item(items, "beta", "2.1.0");
    list_plugin_item(items, "omega", "0.1.0");
    write_catalog_index(index);
    open_session(&home, LOADER);
    CHECK(home.status == SPISOR_OK && home.answer.plugin_count == 1);
    CHECK(home.answer.installed->count == 1 && home.answer.detected->count == 1 && home.answer.available->count == 1);
    check_text(row_id(home.answer.installed, 0), "alpha", "the installed row");
    check_text(row_id(home.answer.detected, 0), "beta", "the detected row");
    check_text(value_text(&home.answer.detected->items[0], "version"), "2.0.0", "the detected row's cached version");
    check_text(row_id(home.answer.available, 0), "omega", "the available row");
    check_text(value_text(&home.answer.available->items[0], "version"), "0.1.0", "the available row's latest");
    CHECK(home.answer.problems != NULL && home.answer.problems->count == 0);
    cJSON_Delete(index);
    cJSON_Delete(disabled);
    cJSON_Delete(refusal);
    finish_session_home(&home);
}

static int is_switched_off(const spisor_value *rows, size_t index) {
    const spisor_value *off = spisor_value_member(&rows->items[index], "switchedOff", strlen("switchedOff"));
    return off != NULL && off->kind == SPISOR_VALUE_BOOLEAN && off->boolean;
}

/** One the user switched off has to be found again, with its name, though no catalog lists it any more. */
static void a_plugin_switched_off_is_a_detected_row_whatever_a_catalog_lists(void) {
    static const char *const manifests[2] = {ALPHA, BETA};
    session_home home;
    cJSON *refusal = NULL;
    cJSON *disabled = cJSON_CreateFalse();
    cJSON *index = parsed("{\"format\": 2, \"items\": {}}");
    lay_out_session_home(&home, "switched-off", LOADER, manifests, 2, NULL);
    CHECK(runtime_set_ecosystem_setting(home.home.answer.home, home.places.portable, "plugins.beta.enabled", disabled,
                                        RUNTIME_SETTINGS_LAYER_APPLICATION, &refusal));
    write_catalog_index(index);
    open_session(&home, LOADER);
    CHECK(home.status == SPISOR_OK && home.answer.detected->count == 1);
    check_text(row_id(home.answer.detected, 0), "beta", "the plugin switched off");
    CHECK(is_switched_off(home.answer.detected, 0));
    cJSON_Delete(index);
    cJSON_Delete(disabled);
    cJSON_Delete(refusal);
    finish_session_home(&home);
}

static const spisor_value *at_member(const spisor_value *record, const char *key) {
    return record == NULL ? NULL : spisor_value_member(record, key, strlen(key));
}

static void write_towns(const session_home *home, size_t install, const char *text) {
    char *path = runtime_joined(home->home.answer.installs[install].bundle, "towns.json");
    write_text(path, text);
    spisor_memory_release(path);
}

static void expect_ulm(const spisor_value *list, const char *label) {
    CHECK(list != NULL && list->kind == SPISOR_VALUE_LIST && list->count == 1);
    check_text(list == NULL || list->count != 1 ? NULL : value_text(&list->items[0], "id"), "ulm", label);
}

/** An interface shows them whole of a plugin that runs, and in short of one that is off, as a catalog has them. */
static void what_is_ready_to_pick_is_answered_for_a_plugin_that_runs_and_one_that_is_off(void) {
    static const char *const manifests[3] = {TRAVEL("alpha"), TRAVEL("beta"), TRAVEL("gamma")};
    session_home home;
    cJSON *refusal = NULL;
    cJSON *disabled = cJSON_CreateFalse();
    cJSON *index = parsed("{\"format\": 2, \"items\": {}}");
    lay_out_session_home(&home, "ready", LOADER, manifests, 3, NULL);
    write_towns(&home, 0, TOWNS);
    write_towns(&home, 1, TOWNS);
    write_towns(&home, 2, "{}");
    CHECK(runtime_set_ecosystem_setting(home.home.answer.home, home.places.portable, "plugins.beta.enabled", disabled,
                                        RUNTIME_SETTINGS_LAYER_APPLICATION, &refusal));
    write_catalog_index(index);
    open_session(&home, LOADER);
    CHECK(home.status == SPISOR_OK && home.answer.plugin_count == 2 && home.answer.detected->count == 1);
    if (home.status == SPISOR_OK && home.answer.plugin_count == 2 && home.answer.detected->count == 1) {
        const spisor_value *ready = at_member(at_member(at_member(home.answer.plugins[0].description, "actions"), "add"), "ready");
        expect_ulm(at_member(ready, "entries"), "the entry of the plugin that runs");
        expect_ulm(at_member(&home.answer.detected->items[0], "ready"), "the entry of the plugin that is off");
        const spisor_value *wrong = at_member(at_member(at_member(home.answer.plugins[1].description, "actions"), "add"), "ready");
        const char *problem = value_text(wrong, "problem");
        CHECK(at_member(wrong, "entries") == NULL);
        CHECK(problem != NULL && strstr(problem, "towns.json has no list called ready") != NULL);
    }
    CHECK(home.answer.problems->count == 0);
    cJSON_Delete(index);
    cJSON_Delete(disabled);
    cJSON_Delete(refusal);
    finish_session_home(&home);
}

static void a_catalog_s_row_says_what_is_ready_to_pick(void) {
    static const char *const manifests[1] = {ALPHA};
    session_home home;
    cJSON *index = parsed("{\"format\": 2, \"items\": {}}");
    cJSON *items = cJSON_GetObjectItemCaseSensitive(index, "items");
    lay_out_session_home(&home, "ready-catalog", LOADER, manifests, 1, NULL);
    list_plugin_item(items, "travel", "1.0.0");
    cJSON_AddItemToObject(cJSON_GetObjectItemCaseSensitive(items, "travel"), "ready",
                          parsed("[{\"action\": \"add\", \"id\": \"ulm\", \"label\": \"Ulm\"}]"));
    write_catalog_index(index);
    open_session(&home, LOADER);
    CHECK(home.status == SPISOR_OK && home.answer.available->count == 1);
    if (home.status == SPISOR_OK && home.answer.available->count == 1) {
        expect_ulm(at_member(&home.answer.available->items[0], "ready"), "the entry a catalog lists");
    }
    cJSON_Delete(index);
    finish_session_home(&home);
}

static void expect_both_plugins_answered(const session_home *home, const char *label) {
    if (home->status != SPISOR_OK || home->answer.plugin_count != 2) {
        fprintf(stderr, "%s: expected both plugins, got status %d, %zu plugins and \"%s\"\n", label, (int)home->status,
                home->answer.plugin_count, home->refusal.detail == NULL ? "(none)" : home->refusal.detail);
        check_failures++;
        return;
    }
    check_text(home->answer.plugins[0].id, "alpha", label);
    check_text(home->answer.plugins[1].id, "beta", label);
}

/** No language can hold this loader's front door, which refuses its start, and the interface still lists its plugins. */
static void a_loader_requiring_no_plugin_over_two_languages_answers_its_plugins(void) {
    static const char *const manifests[2] = {ALPHA, BETA};
    session_home home;
    cJSON *index = parsed("{\"format\": 2, \"items\": {}}");
    cJSON *items = cJSON_GetObjectItemCaseSensitive(index, "items");
    lay_out_session_home(&home, "two-doors", LOADER, manifests, 2, NULL);
    list_plugin_item_in(items, "alpha", "1.0.0", "typescript");
    list_plugin_item_in(items, "beta", "2.0.0", "fixture-one");
    write_catalog_index(index);
    open_session(&home, LOADER);
    expect_both_plugins_answered(&home, "two languages and no front door");
    cJSON_Delete(index);
    finish_session_home(&home);
}

/** A first required plugin no catalog lists refuses the loader's start, and the interface still lists its plugins. */
static void a_loader_whose_first_required_plugin_no_catalog_lists_answers_its_plugins(void) {
    static const char *const manifests[2] = {ALPHA, BETA};
    session_home home;
    lay_out_session_home(&home, "unlisted-door", LOADER, manifests, 2, NULL);
    char *standard = runtime_joined(home.places.cache, "bundles/" LOADER "/1.0.0/host.json");
    char *directory = runtime_joined(home.places.cache, "bundles/" LOADER "/1.0.0");
    CHECK(spisor_make_directories(directory) == SPISOR_OK);
    write_text(standard, "{\"plugins\": [\"brewed\"]}");
    open_session(&home, LOADER);
    expect_both_plugins_answered(&home, "an unlisted front door");
    spisor_memory_release(directory);
    spisor_memory_release(standard);
    finish_session_home(&home);
}

/** Registers LOADER with the label and the required plugins of standard. */
static void register_facts_of(const session_home *home, const char *standard) {
    cJSON *read = cJSON_Parse(standard);
    cJSON *facts = cJSON_CreateObject();
    cJSON *application = cJSON_GetObjectItemCaseSensitive(read, "application");
    CHECK(cJSON_AddItemToObject(facts, "label", cJSON_DetachItemFromObjectCaseSensitive(application, "label")) &&
          cJSON_AddItemToObject(facts, "requires", cJSON_DetachItemFromObjectCaseSensitive(read, "plugins")));
    char *text = cJSON_PrintUnformatted(facts);
    register_facts_in(home->places.state, LOADER, text);
    cJSON_free(text);
    cJSON_Delete(facts);
    cJSON_Delete(read);
}

/** Has LOADER say standard of itself, in the file of its version and in its registration. */
static void write_standard(const session_home *home, const char *standard) {
    char *path = runtime_joined(home->places.cache, "bundles/" LOADER "/1.0.0/host.json");
    char *directory = runtime_joined(home->places.cache, "bundles/" LOADER "/1.0.0");
    CHECK(spisor_make_directories(directory) == SPISOR_OK);
    write_text(path, standard);
    register_facts_of(home, standard);
    spisor_memory_release(directory);
    spisor_memory_release(path);
}

#define DOOR(shape)                                                                                                     \
    "{\"id\": \"door\", \"version\": \"1.0.0\", \"entry\": \"index.js\", \"settings\": {\"routes.map\": {\"type\": "  \
    "\"structured\"" shape "}}, \"frontDoor\": {\"modelMap\": \"setting:routes.map\"}}"
#define MODEL_FIELDS "{\"fields\": {\"provider\": \"text\"}, \"required\": [\"provider\"]}"
#define OWN_FIELDS "{\"fields\": {\"ownLogin\": \"on\"}, \"required\": [\"ownLogin\"]}"
#define PROXY_STANDARD                                                                                             \
    "{\"application\": {\"label\": \"An App\", \"proxy\": {\"providerCapability\": \"some.provider\", "              \
    "\"ownLogin\": {\"label\": \"Your app login\", \"variables\": []}, "                                            \
    "\"modelVariables\": {\"tiers\": [\"big\", \"small\"], \"window\": {\"compaction\": {}}}}}, "                 \
    "\"plugins\": [\"door\"]}"

/** The login is offered only where the front door's map can hold it, since choosing it is refused elsewhere. */
static void the_own_login_is_named_only_where_the_front_door_takes_it(void) {
    static const char *const doors[3] = {DOOR(""), DOOR(", \"shape\": {\"record\": {\"list\": " MODEL_FIELDS "}}"),
                                         DOOR(", \"shape\": {\"record\": {\"list\": {\"any\": [" OWN_FIELDS ", " MODEL_FIELDS
                                              "]}}}")};
    for (int index = 0; index < 3; index++) {
        session_home home;
        char label[32];
        snprintf(label, sizeof label, "own-login-%d", index);
        lay_out_session_home(&home, label, LOADER, &doors[index], 1, NULL);
        write_standard(&home, PROXY_STANDARD);
        open_session(&home, LOADER);
        const runtime_ui_session_loader *loader = home.answer.loader;
        CHECK(home.status == SPISOR_OK && loader != NULL && (loader->own_login != NULL) == (index == 2));
        finish_session_home(&home);
    }
}

/** What an application is called, who provides its models and where its slots are mapped is its loader's to say. */
static void a_loader_answers_its_application_and_where_its_models_are_mapped(void) {
    static const char *const manifests[2] = {ALPHA, DOOR(", \"shape\": {\"record\": {\"list\": " OWN_FIELDS "}}")};
    session_home home;
    lay_out_session_home(&home, "loader-facts", LOADER, manifests, 2, NULL);
    open_session(&home, LOADER);
    CHECK(home.status == SPISOR_OK && home.answer.loader == NULL);
    write_standard(&home, PROXY_STANDARD);
    open_session(&home, LOADER);
    const runtime_ui_session_loader *loader = home.answer.loader;
    CHECK(home.status == SPISOR_OK && loader != NULL);
    if (loader != NULL) {
        check_text(loader->application, "An App", "the application");
        check_text(loader->provider_capability, "some.provider", "the provider capability");
        check_text(loader->front_door, "door", "the front door");
        check_text(loader->model_map, "routes.map", "the setting of the model map");
        check_text(loader->own_login, "Your app login", "the application's own login");
        CHECK(loader->is_shortened == 1);
        CHECK(loader->slot_count == 2 && strcmp(loader->slots[1], "small") == 0);
    }
    write_standard(&home, "{\"application\": {\"label\": \"An App\"}, \"plugins\": [\"alpha\"]}");
    open_session(&home, LOADER);
    loader = home.answer.loader;
    CHECK(loader != NULL && loader->provider_capability == NULL && loader->front_door == NULL &&
          loader->model_map == NULL && loader->own_login == NULL && loader->slot_count == 0 &&
          loader->is_shortened == 0);
    finish_session_home(&home);
}

/** A page would read a damaged file as one that says nothing, and show models that are chosen as none. */
static void settings_of_the_front_door_that_cannot_be_read_are_a_problem(void) {
    static const char *const manifests[1] = {DOOR(", \"shape\": {\"record\": {\"list\": " OWN_FIELDS "}}")};
    session_home home;
    lay_out_session_home(&home, "damaged-map", LOADER, manifests, 1, NULL);
    write_standard(&home, PROXY_STANDARD);
    char *folder = runtime_joined(home.places.portable, "plugins/door");
    char *settings = runtime_joined(folder, "config.json");
    CHECK(spisor_make_directories(folder) == SPISOR_OK);
    write_text(settings, "{\"routes\": {\"map\": {\"big\": [{\"ownLo");
    open_session(&home, LOADER);
    CHECK(home.status == SPISOR_OK && home.answer.plugin_count == 1);
    expect_one_problem(&home, "door", "1.0.0", "config.json cannot be read");
    write_text(settings, "{\"routes\": {\"map\": {}}}");
    open_session(&home, LOADER);
    CHECK(home.status == SPISOR_OK && home.answer.problems->count == 0);
    spisor_memory_release(settings);
    spisor_memory_release(folder);
    finish_session_home(&home);
}

/** The session of a loader that requires another front door leaves it out, which the plugin list says. */
static void a_front_door_of_another_application_is_said_to_be_left_out(void) {
    static const char *const manifests[2] = {ALPHA, DOOR(", \"shape\": {\"record\": {\"list\": " OWN_FIELDS "}}")};
    session_home home;
    lay_out_session_home(&home, "left-out", LOADER, manifests, 2, NULL);
    write_standard(&home, "{\"application\": {\"label\": \"An App\"}, \"plugins\": [\"alpha\"]}");
    open_session(&home, LOADER);
    CHECK(home.status == SPISOR_OK && home.answer.plugin_count == 1);
    expect_one_problem(&home, "door", NULL, "serves another application and runs only in its sessions");
    finish_session_home(&home);
}

#define ASKING_DOOR(consumed)                                                                                       \
    "{\"id\": \"door\", \"version\": \"1.0.0\", \"entry\": \"index.js\", \"capabilities\": {\"consumes\": [" consumed "]}}"

static void expect_capability(const char *label, const char *door, const char *expected) {
    const char *const manifests[1] = {door};
    session_home home;
    lay_out_session_home(&home, label, LOADER, manifests, 1, NULL);
    write_standard(&home, "{\"application\": {\"label\": \"An App\"}, \"plugins\": [\"door\"]}");
    open_session(&home, LOADER);
    const runtime_ui_session_loader *loader = home.answer.loader;
    CHECK(home.status == SPISOR_OK && loader != NULL);
    const char *answered = loader == NULL ? NULL : loader->provider_capability;
    if ((answered == NULL) != (expected == NULL) || (expected != NULL && strcmp(answered, expected) != 0)) {
        fprintf(stderr, "%s: answered %s\n", label, answered == NULL ? "(none)" : answered);
        check_failures++;
    }
    finish_session_home(&home);
}

/** An application a plugin of its own serves declares no proxy, and its front door still says what it takes. */
static void a_loader_that_names_no_capability_answers_the_one_its_front_door_consumes(void) {
    expect_capability("door-one", ASKING_DOOR("\"some.provider\""), "some.provider");
    expect_capability("door-two", ASKING_DOOR("\"some.provider\", \"some.other\""), NULL);
    expect_capability("door-none", ASKING_DOOR(""), NULL);
}

/**
 * The interface draws without colour exactly when C does, so the session answers C's decision: NO_COLOR counts only
 * when it is set and not empty (no-color.org), and an answer whose size stops at its first shape is never written past.
 */
static void no_color_follows_a_no_color_that_is_set_and_not_empty(void) {
    static const char *const manifests[1] = {ALPHA};
    session_home home;
    lay_out_session_home(&home, "no-color", LOADER, manifests, 1, NULL);
    open_session_with_no_color(&home, "", (uint32_t)sizeof home.answer);
    CHECK(home.status == SPISOR_OK && home.answer.no_color == 0);
    open_session_with_no_color(&home, "1", (uint32_t)sizeof home.answer);
    CHECK(home.status == SPISOR_OK && home.answer.no_color == 1);
    open_session_with_no_color(&home, "1", (uint32_t)offsetof(runtime_ui_session_answer, no_color));
    CHECK(home.status == SPISOR_OK && home.answer.no_color == 0);
    finish_session_home(&home);
}

/** An environment with a variable named twice is malformed, as every service refuses one. */
static void an_environment_naming_a_variable_twice_is_malformed(void) {
    static const char *const manifests[1] = {ALPHA};
    session_home home;
    runtime_ui_session_argument argument = SPISOR_INIT(runtime_ui_session_argument);
    runtime_variable environment[2] = {{"NO_COLOR", "1"}, {"NO_COLOR", "2"}};
    lay_out_session_home(&home, "environment-twice", LOADER, manifests, 1, NULL);
    argument.places = &home.places;
    argument.loader = LOADER;
    argument.environment = environment;
    argument.environment_count = 2;
    CHECK(ui()->session(NULL, &argument, &home.answer, &home.refusal) == SPISOR_MALFORMED);
    CHECK(home.answer.storage == NULL && home.answer.no_color == 0);
    finish_session_home(&home);
}

static void answers_malformed_for_places_that_are_not_absolute_and_a_loader_that_is_no_host_id(void) {
    static const char *const manifests[1] = {ALPHA};
    session_home home;
    const char *state;
    lay_out_session_home(&home, "malformed", LOADER, manifests, 1, NULL);
    open_session(&home, "no/host");
    CHECK(home.status == SPISOR_MALFORMED);
    state = home.places.state;
    home.places.state = "relative/state";
    open_session(&home, LOADER);
    CHECK(home.status == SPISOR_MALFORMED);
    home.places.state = state;
    finish_session_home(&home);
}

int main(void) {
    a_loader_answers_each_enabled_plugin_with_its_description_and_config();
    no_loader_answers_spisor_hosts_own_layer();
    no_loader_refuses_while_spisor_host_is_not_registered();
    one_broken_plugin_of_two_answers_the_other_and_a_problem_naming_its_manifest();
    an_unreadable_manifest_is_a_problem_saying_it_cannot_be_read();
    a_manifest_its_scope_refuses_is_a_problem_naming_it();
    an_enabled_plugin_with_no_version_installed_is_a_problem_not_available();
    a_front_door_of_another_application_is_said_to_be_left_out();
    sources_that_yield_no_catalog_are_one_problem_and_the_plugins_still_answer();
    the_groups_split_the_catalog_by_what_runs_and_what_is_cached();
    a_loader_requiring_no_plugin_over_two_languages_answers_its_plugins();
    a_loader_whose_first_required_plugin_no_catalog_lists_answers_its_plugins();
    answers_malformed_for_places_that_are_not_absolute_and_a_loader_that_is_no_host_id();
    a_loader_answers_its_application_and_where_its_models_are_mapped();
    the_own_login_is_named_only_where_the_front_door_takes_it();
    settings_of_the_front_door_that_cannot_be_read_are_a_problem();
    a_plugin_switched_off_is_a_detected_row_whatever_a_catalog_lists();
    what_is_ready_to_pick_is_answered_for_a_plugin_that_runs_and_one_that_is_off();
    a_catalog_s_row_says_what_is_ready_to_pick();
    a_loader_that_names_no_capability_answers_the_one_its_front_door_consumes();
    no_color_follows_a_no_color_that_is_set_and_not_empty();
    an_environment_naming_a_variable_twice_is_malformed();
    return check_summary("ui_session_test");
}
