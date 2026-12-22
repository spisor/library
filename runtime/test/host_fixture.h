#ifndef RUNTIME_TEST_HOST_FIXTURE_H
#define RUNTIME_TEST_HOST_FIXTURE_H

#include <weivel/host.h>
#include <weivel/scope.h>

#include "directory_tree.h"
#include "holders.h"
#include "host_run.h"
#include "home_layout.h"
#include "home_prepare.h"
#include "home_write.h"
#include "hosts_start.h"
#include "process_environment.h"
#include "processes_ready.h"
#include "places.h"
#include "runtime/standard.h"
#include "runtime_testing/home.h"
#include "spisor/json_value.h"
#include "updates_fixture.h"
#include "user_home.h"

#define LOADER "test-host"
#define LAYER_LANGUAGE "typescript"
#define PLUGIN_MANIFEST                                                                                            \
    "{\"id\": \"a\", \"version\": \"1.0.0\", \"language\": \"typescript\", \"entry\": \"index.js\", \"config\": {\"name\": \"a\"}, "              \
    "\"actions\": {\"greet\": {\"call\": {\"service\": \"a.greeter\", \"method\": \"greet\", "                      \
    "\"argument\": {\"name\": \"world\", \"loud\": false}}}, "                                                     \
    "\"unlock\": {\"call\": {\"service\": \"a.greeter\", \"method\": \"greet\"}, "                                 \
    "\"inputs\": {\"at\": {\"type\": \"text\"}, \"key\": {\"type\": \"secret\"}}}}}"

/** The places a host test runs in beside the updates fixture's cache and state, each absolute. */
static char user_home[1400];
static char application_home[1400];
static char portable[1400];
static char secrets[1400];
static char forebay_directory[1400];

static inline void set_variable(const char *name, const char *value) {
#if defined(_WIN32)
    CHECK(_putenv_s(name, value) == 0);
#else
    CHECK(setenv(name, value, 1) == 0);
#endif
}

static inline const runtime_testing_definition *testing_definition(void) {
    return (const runtime_testing_definition *)runtime_testing_definition_of();
}

/** An empty entry module beside the scratch folder, so a home laid out in it starts empty; removed by the caller. */
static inline void write_entry_source(char *entry, size_t capacity) {
    snprintf(entry, capacity, "%s.index.js", scratch);
    write_file(entry, "export default {};\n");
}

/** Lists `<language>-host` as a language-host item started under `runtime` in the updates fixture's catalog. */
static inline void list_language_host_item(const char *language, const char *runtime) {
    char id[128];
    snprintf(id, sizeof id, "%s-host", language);
    cJSON_DeleteItemFromObjectCaseSensitive(catalog_items, id);
    cJSON *item = cJSON_AddObjectToObject(catalog_items, id);
    cJSON_AddStringToObject(item, "kind", "language-host");
    cJSON_AddStringToObject(item, "language", language);
    cJSON_AddStringToObject(item, "runtime", runtime);
    cJSON_AddStringToObject(item, "latest", "2.0.0");
    cJSON_AddObjectToObject(cJSON_AddObjectToObject(cJSON_AddObjectToObject(item, "versions"), "2.0.0"), "files");
    write_catalog();
}

/** Lists plugin `id` at 1.0.0 written in `language` in the updates fixture's catalog. */
static inline void list_plugin_in(const char *id, const char *language) {
    list_plugin(id, "1.0.0", "1.0.0");
    cJSON_ReplaceItemInObjectCaseSensitive(cJSON_GetObjectItemCaseSensitive(catalog_items, id), "language",
                                           cJSON_CreateString(language));
    write_catalog();
}

/**
 * Lists plugin `id` at `version` in the home's catalog in the language `manifest` names, as the catalog an install read
 * lists every plugin it installed, so the layers read its language; and, unless it lists the plugin already, in the
 * updates fixture's catalog, which a test writing settings_with reads instead.
 *
 * @implNote Listing a plugin the updates catalog holds again would grow that catalog on every install, which an out of
 * memory case installing before each attempt reads as blocks its attempt left.
 */
static inline void list_in_home_catalog(const runtime_testing_layout *layout, const cJSON *manifest) {
    cJSON *catalog = read_json_file(layout->catalog);
    cJSON *items = cJSON_GetObjectItemCaseSensitive(catalog, "items");
    const char *id = text_at(manifest, "id");
    const char *version = text_at(manifest, "version");
    cJSON_DeleteItemFromObjectCaseSensitive(items, id);
    cJSON *item = cJSON_AddObjectToObject(items, id);
    cJSON_AddStringToObject(item, "kind", "plugin");
    cJSON_AddStringToObject(item, "language", text_at(manifest, "language"));
    cJSON_AddStringToObject(item, "latest", version);
    cJSON_AddObjectToObject(cJSON_AddObjectToObject(cJSON_AddObjectToObject(item, "versions"), version), "files");
    char *text = cJSON_PrintUnformatted(catalog);
    write_file(layout->catalog, text);
    cJSON_free(text);
    cJSON_Delete(catalog);
    if (!cJSON_HasObjectItem(catalog_items, id)) {
        list_plugin_in(id, text_at(manifest, "language"));
    }
}

/**
 * Installs plugin `id` with `manifest` again, as a plugin's next install would leave it: through runtime-testing's own
 * placing of one install, an empty module at the entry the manifest names, if it names one, and listed in the home's
 * catalog in the language its manifest names.
 */
static inline void install_plugin(const char *id, const char *manifest) {
    char entry[1200];
    cJSON *manifest_json = parsed(manifest);
    spisor_value_tree tree = SPISOR_INIT(spisor_value_tree);
    runtime_testing_install install = {&tree.root, NULL, NULL};
    runtime_testing_prepared_install prepared;
    runtime_testing_layout layout;
    CHECK(strcmp(text_at(manifest_json, "id"), id) == 0);
    CHECK(spisor_value_of_json(manifest_json, &tree) == SPISOR_OK);
    if (text_at(manifest_json, "entry") != NULL) {
        write_entry_source(entry, sizeof entry);
        install.entry_source = entry;
    }
    CHECK(runtime_testing_layout_of(scratch, &layout));
    CHECK(runtime_testing_prepare_install(&install, &layout, 0, &prepared, NULL) == SPISOR_OK);
    CHECK(runtime_testing_place_install(&layout, &prepared, NULL) == SPISOR_OK);
    list_in_home_catalog(&layout, manifest_json);
    runtime_testing_free_prepared_install(&prepared);
    runtime_testing_free_layout(&layout);
    if (install.entry_source != NULL) {
        CHECK(runtime_remove_tree(entry) == SPISOR_OK);
    }
    spisor_value_release(&tree);
    cJSON_Delete(manifest_json);
}

static inline void keep_variable(const runtime_variable *variable) {
    set_variable(variable->name, variable->value);
    if (strcmp(variable->name, RUNTIME_STATE_VARIABLE) == 0) {
        snprintf(state, sizeof state, "%s", variable->value);
    } else if (strcmp(variable->name, RUNTIME_CACHE_VARIABLE) == 0) {
        snprintf(cache, sizeof cache, "%s", variable->value);
    } else if (strcmp(variable->name, RUNTIME_PORTABLE_VARIABLE) == 0) {
        snprintf(portable, sizeof portable, "%s", variable->value);
    } else if (strcmp(variable->name, RUNTIME_SECRETS_VARIABLE) == 0) {
        snprintf(secrets, sizeof secrets, "%s", variable->value);
    } else if (strcmp(variable->name, RUNTIME_HOME_VARIABLE) == 0) {
        snprintf(user_home, sizeof user_home, "%s", variable->value);
    }
}

/** Lays the world out at scratch through runtime-testing, plugin `a` installed with PLUGIN_MANIFEST. */
static inline void lay_out_host_world(int64_t holder) {
    char entry[1200];
    char runtime_directory[1200];
    char runtime_binary[1200];
    char forebay_binary[1500];
    runtime_boot_library libraries[2] = {{"runtime", "0.2.0", runtime_directory, runtime_binary},
                                         {"forebay-library", "0.3.0", forebay_directory, forebay_binary}};
    runtime_testing_layer layers[1] = {{LAYER_LANGUAGE, "javascript"}};
    cJSON *manifest_json = parsed(PLUGIN_MANIFEST);
    spisor_value_tree manifest = SPISOR_INIT(spisor_value_tree);
    runtime_testing_install install = {&manifest.root, entry, NULL};
    runtime_testing_home_argument argument = SPISOR_INIT(runtime_testing_home_argument);
    runtime_testing_home_answer answer = SPISOR_INIT(runtime_testing_home_answer);
    write_entry_source(entry, sizeof entry);
    snprintf(runtime_directory, sizeof runtime_directory, "%s/rt", scratch);
    snprintf(runtime_binary, sizeof runtime_binary, "%s/rt/runtime.dll", scratch);
    snprintf(forebay_directory, sizeof forebay_directory, "%s/forebay", scratch);
    snprintf(forebay_binary, sizeof forebay_binary, "%s/forebay.dll", forebay_directory);
    CHECK(spisor_value_of_json(manifest_json, &manifest) == SPISOR_OK);
    argument.base = scratch;
    argument.host_id = LOADER;
    argument.installs = &install;
    argument.install_count = 1;
    argument.libraries = libraries;
    argument.library_count = 2;
    argument.holder = holder;
    argument.layers = layers;
    argument.layer_count = 1;
    CHECK(testing_definition()->lay_out_home(NULL, &argument, &answer, NULL) == SPISOR_OK);
    for (size_t index = 0; index < answer.variable_count; index++) {
        keep_variable(&answer.variables[index]);
    }
    snprintf(application_home, sizeof application_home, "%s", answer.home == NULL ? "" : answer.home);
    testing_definition()->release_home_answer(NULL, &answer);
    list_language_host_item(LAYER_LANGUAGE, "javascript");
    list_plugin_in("a", LAYER_LANGUAGE);
    spisor_value_release(&manifest);
    cJSON_Delete(manifest_json);
    CHECK(runtime_remove_tree(entry) == SPISOR_OK);
}

/**
 * A registered loader whose settings enable plugin `a`, installed with PLUGIN_MANIFEST, the typescript-host's hint
 * naming runtime and forebay-library, and this process's environment pointed at it all.
 */
static inline void start_host_world(const char *label) {
    start_base(label);
    lay_out_host_world(0);
}

/** start_host_world with this process recorded as the loader's one holder, so a prune finds it held. */
static inline void start_held_host_world(const char *label) {
    start_base(label);
    lay_out_host_world((int64_t)current_process_id());
}

static inline const weivel_standard_host *host_definition(void) {
    return runtime_standard_host_definition_of();
}

/** A start's answer: its status, its plan and its refusal, released with release_run. */
typedef struct started_run {
    weivel_status status;
    weivel_standard_host_plan plan;
    weivel_standard_service_refusal refusal;
} started_run;

static inline started_run start_with(const char *const *arguments, size_t count) {
    const weivel_standard_host *host = host_definition();
    started_run run;
    memset(&run, 0, sizeof run);
    run.plan.size = sizeof run.plan;
    run.refusal.size = sizeof run.refusal;
    run.status = host->start(host->context, arguments, count, &run.plan, &run.refusal);
    return run;
}

static inline void release_run(started_run *run) {
    const weivel_standard_host *host = host_definition();
    host->release_plan(host->context, &run->plan);
    host->release_refusal(host->context, &run->refusal);
}

/** Stops the run, requiring the stop to answer OK with `expected` as the exit code. */
static inline void stop_expecting(uint32_t expected, const char *label) {
    const weivel_standard_host *host = host_definition();
    uint32_t exit_code = 999;
    weivel_status status = host->stop(host->context, &exit_code, NULL);
    if (status != WEIVEL_STATUS_OK || exit_code != expected) {
        fprintf(stderr, "%s: expected a stop with exit code %u, got status %d and exit code %u\n", label,
                (unsigned)expected, (int)status, (unsigned)exit_code);
        check_failures++;
    }
}

/** The path of the loader's `extension` file in the processes folder, as its holders and ready record are named. */
static inline char *processes_file(const char *extension) {
    char *problem = NULL;
    char *path = runtime_holders_path(state, LOADER, extension, &problem);
    spisor_memory_release(problem);
    return path;
}

/** Makes this process the loader's one holder, so a prune finds it held. */
static inline void hold_the_loader(void) {
    runtime_holders_record record = runtime_no_holders();
    char *path = processes_file(".json");
    CHECK(runtime_add_holder(&record, (double)current_process_id()));
    CHECK(runtime_write_holders(path, &record) == SPISOR_OK);
    runtime_free_holders(&record);
    spisor_memory_release(path);
}

/** How many run records the loader has, which a start writes and its stop removes. */
static inline size_t run_record_count(void) {
    runtime_directory_listing listing = {NULL, 0};
    char *directory = runtime_joined(state, "bundles/runs/" LOADER);
    size_t count;
    CHECK(runtime_list_directory(directory, &listing) == SPISOR_OK);
    count = listing.count;
    runtime_free_directory_listing(&listing);
    spisor_memory_release(directory);
    return count;
}

#define CROSSING_CAPABILITY "x"
#define PROVIDER_MANIFEST                                                                                          \
    "{\"id\": \"provider\", \"version\": \"1.0.0\", \"language\": \"fixture-one\", \"entry\": \"index.js\", "      \
    "\"capabilities\": {\"provides\": [\"" CROSSING_CAPABILITY "\"], \"consumes\": []}}"
#define CONSUMER_MANIFEST                                                                                          \
    "{\"id\": \"a\", \"version\": \"1.0.0\", \"language\": \"typescript\", \"entry\": \"index.js\", "              \
    "\"capabilities\": {\"provides\": [], \"consumes\": [\"" CROSSING_CAPABILITY "\"]}}"

/** Adds to `<language>-host`'s hint, made at 2.0.0 when it has none, a library declaring the crossing's contract. */
static inline void hint_contract_library(const char *language) {
    char rest[256];
    char directory[1600];
    snprintf(rest, sizeof rest, "hosts/%s-host.json", language);
    char *path = runtime_joined(cache, rest);
    cJSON *hint = spisor_probe_file(path) == SPISOR_FILE_PRESENT ? read_json_file(path) : NULL;
    if (hint == NULL) {
        hint = parsed("{\"host\": \"2.0.0\", \"libraries\": {}}");
    }
    snprintf(directory, sizeof directory, "%s/contract-library", scratch);
    write_in(directory, "library.json",
             "{\"id\": \"contract-library\", \"version\": \"1.0.0\", \"contracts\": [{\"capability\": \""
             CROSSING_CAPABILITY "\", \"description\": \"x_description\"}]}");
    cJSON *library = cJSON_AddObjectToObject(cJSON_GetObjectItemCaseSensitive(hint, "libraries"), "contract-library");
    cJSON_AddStringToObject(library, "version", "1.0.0");
    cJSON_AddStringToObject(library, "directory", directory);
    cJSON_AddStringToObject(library, "binary", "no-such-library");
    char *text = cJSON_PrintUnformatted(hint);
    write_in(cache, rest, text);
    cJSON_free(text);
    cJSON_Delete(hint);
    spisor_memory_release(path);
}

/** A loader whose fixture-one front door provides x, which its TypeScript plugin `a` consumes, the contract in both. */
static inline void lay_out_exporting_front_door(const char *label) {
    start_host_world(label);
    list_language_host_item("fixture-one", "native");
    install_plugin("provider", PROVIDER_MANIFEST);
    install_plugin("a", CONSUMER_MANIFEST);
    hint_contract_library(LAYER_LANGUAGE);
    hint_contract_library("fixture-one");
    write_in(cache, "bundles/" LOADER "/1.0.0/host.json", "{\"plugins\": [\"provider\"]}");
    cJSON *settings = settings_with("{\"plugins\": {\"a\": {\"enabled\": true}, \"provider\": {\"enabled\": true}}}");
    char *text = cJSON_PrintUnformatted(settings);
    write_in(application_home, "config/settings.json", text);
    cJSON_free(text);
    cJSON_Delete(settings);
}

/** The fixture-one front door's session start, run directly so its run record and the session's crossings stay. */
static inline cJSON *front_door_started(void) {
    cJSON *environment = runtime_process_environment();
    cJSON *libraries = parsed("{\"runtime\": \"0.2.0\"}");
    runtime_hosts_start_request request = {environment, LOADER, "fixture-one-host", "2.0.0", libraries, 1, 0,
                                           "fixture-one", NULL, 0};
    cJSON *refusal = NULL;
    cJSON *started = runtime_hosts_start(&request, &refusal);
    CHECK(started != NULL && refusal == NULL);
    cJSON_Delete(refusal);
    cJSON_Delete(libraries);
    cJSON_Delete(environment);
    return started;
}

/**
 * Publishes the ready record of the front door front planned as the process pid, refused with refused unless it is
 * NULL.
 */
static inline void publish_front_door(const cJSON *front, double pid, const char *refused) {
    cJSON *environment = cJSON_CreateObject();
    runtime_processes_publication publication = {state, LOADER, pid, refused == NULL ? environment : NULL, refused,
                                                 refused == NULL ? NULL : "mend it", 0,
                                                 value_at(front, "plan/crossings/session"), NULL, 0};
    cJSON *refusal = NULL;
    CHECK(runtime_processes_ready(&publication, &refusal));
    cJSON_Delete(refusal);
    cJSON_Delete(environment);
}

#endif
