#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#include <windows.h>
#define CURRENT_PROCESS_ID _getpid()
#else
#include <sys/stat.h>
#include <unistd.h>
#define CURRENT_PROCESS_ID getpid()
#endif

#include "allocation.h"
#include "allocation_failure.h"
#include "check.h"
#include "definition_fixture.h"
#include "failure_parts.h"
#include "file_age.h"
#include "file_times.h"
#include "spisor/json_allocation.h"
#include "runtime/cache.h"
#include "runtime/catalog.h"
#include "changes.h"
#include "runtime/changes.h"
#include "runtime/commands.h"
#include "runtime/config.h"
#include "runtime/detect.h"
#include "runtime/fetch.h"
#include "runtime/identity.h"
#include "runtime/install.h"
#include "runtime/lists.h"
#include "runtime/log.h"
#include "runtime/marketplace.h"
#include "runtime/paths.h"
#include "runtime/places.h"
#include "runtime/registry.h"
#include "runtime/secrets.h"
#include "runtime/settings.h"
#include "cache_marker.h"
#include "catalog_hooks.h"
#include "catalog_path.h"
#include "catalog_state.h"
#include "directory_listing.h"
#include "directory_tree.h"
#include "fake_forge.h"
#include "host_references.h"
#include "http_fixture.h"
#include "scratch_directory.h"
#include "registry.h"
#include "spisor/file.h"
#include "naula/repo_file.h"
#include "hooks.h"
#include "recorded_hints.h"

/**
 * @file
 * Fails each allocation of one operation per service in turn, cJSON's among them, and requires every failure to answer
 * OUT_OF_MEMORY with its answer empty and to leave no block of the binary's allocator live.
 */

#if defined(_WIN32)
#define LOCAL_APP_DATA {"LOCALAPPDATA", "C:\\L"}
#else
#define LOCAL_APP_DATA {"UNUSED", ""}
#endif

#define START "2026-10-27T19:00:00.000Z"
#define CHANGED_FILE "{\"a\":{\"b\":1},\"logging\":true}"
#define PACKAGES_FILE "{\"tool\":{\"brew\":{\"name\":\"tool\",\"options\":{\"tap\":\"v/t\"}}}}"
#define TIME "2026-10-27T19:34:53.123Z"
#define WRONG_ANSWER ((spisor_status)99)
#define MARKETPLACE_COPY                                                                                           \
    "{\"format\":2,\"built\":\"2026-11-10T12:00:00Z\",\"entries\":["                                              \
    "{\"id\":\"" FAKE_ID "\",\"at\":[\"forge:5\"],\"name\":\"runtime\",\"fullName\":\"spisor/runtime\"}]}"

typedef struct scratch {
    char base[1024];
    char home[1100];
    char portable[1100];
    char secrets_file[1200];
    char config_directory[1200];
    char programs[1200];
    char state[1200];
    char command_state[1200];
    char entries[1200];
} scratch;

static scratch place;
static spisor_value_tree names = SPISOR_INIT(spisor_value_tree);
static spisor_value_tree config = SPISOR_INIT(spisor_value_tree);
static spisor_value_tree noted_access = SPISOR_INIT(spisor_value_tree);
static spisor_value_tree noted_value = SPISOR_INIT(spisor_value_tree);
static spisor_value_tree value = SPISOR_INIT(spisor_value_tree);
static spisor_value_tree plugin_rows = SPISOR_INIT(spisor_value_tree);
static spisor_value_tree catalog_items = SPISOR_INIT(spisor_value_tree);
static spisor_value_tree whole_catalog = SPISOR_INIT(spisor_value_tree);
static spisor_value_tree manifest_packages = SPISOR_INIT(spisor_value_tree);

static void write_text(const char *directory, const char *name, const char *text) {
    char path[1400];
    CHECK(spisor_make_directories(directory) == SPISOR_OK);
    snprintf(path, sizeof path, "%s/%s", directory, name);
    CHECK(spisor_replace_file(path, (const uint8_t *)text, strlen(text)) == SPISOR_OK);
}

/** Whether the place's Path file stands, on Windows the one PATH entry a command writes outside its profiles. */
static int path_file_present(void) {
#ifdef _WIN32
    char file[1300];
    snprintf(file, sizeof file, "%s/Path", place.entries);
    return runtime_probe_entry(file) != RUNTIME_ENTRY_MISSING;
#else
    return 0;
#endif
}

/** The files every operation reads, written afresh before each attempt so no attempt sees another's writes. */
/** A bundle version installed in the cache place, with a marker that records no files. */
static void installed_bundle(void) {
    char directory[1300];
    cJSON *none = cJSON_CreateObject();
    snprintf(directory, sizeof directory, "%s/cache/bundles/a/1.0.0", place.base);
    write_text(directory, "plugin.json", "{\"importName\":\"a\",\"version\":\"1.0.0\"}");
    CHECK(none != NULL && runtime_cache_write_marker(directory, none, none) == SPISOR_OK);
    cJSON_Delete(none);
}

static void fresh_files(void) {
    start_empty_directory(place.base);
    write_text(place.config_directory, "p.json", CHANGED_FILE);
    write_text(place.config_directory, "settings.json", "{\"logConsole\":true,\"ui\":{\"size\":2}}");
    write_text(place.portable, "settings.json", "{\"ui\":{\"theme\":\"dark\"}}");
    write_text(place.portable, "packages.json", PACKAGES_FILE);
    write_text(place.programs, "probe", "");
    char record[8192];
    char hosts[1300];
    snprintf(hosts, sizeof hosts, "%s/hosts", place.state);
    snprintf(record, sizeof record,
             "{\"id\":\"changer\",\"kind\":\"host\",\"version\":\"1\",\"home\":\"%s\",\"provenance\":"
             "{\"method\":\"npm\",\"version\":\"1\",\"location\":\"%s\",\"os\":\"linux\",\"architecture\":\"x64\","
             "\"installedAt\":\"2026-11-02T10:00:00Z\"},\"requiresCommand\":false,\"commands\":[],\"changes\":[]}",
             place.home, place.home);
    write_text(hosts, "changer.json", record);
    snprintf(record, sizeof record,
             "{\"id\":\"settler\",\"kind\":\"host\",\"version\":\"1\",\"home\":\"%s\",\"provenance\":"
             "{\"method\":\"npm\",\"version\":\"1\",\"location\":\"%s\",\"os\":\"linux\",\"architecture\":\"x64\","
             "\"installedAt\":\"2026-11-02T10:00:00Z\"},\"requiresCommand\":false,\"commands\":[],\"changes\":["
             "{\"sequence\":1,\"kind\":\"json-key\",\"state\":\"pending\",\"reversed\":false,"
             "\"file\":\"%s/p.json\",\"key\":[\"a\",\"b\"],\"value\":1}],\"nextSequence\":2}",
             place.home, place.home, place.config_directory);
    write_text(hosts, "settler.json", record);
    snprintf(record, sizeof record,
             "{\"id\":\"reverser\",\"kind\":\"host\",\"version\":\"1\",\"home\":\"%s\",\"provenance\":"
             "{\"method\":\"npm\",\"version\":\"1\",\"location\":\"%s\",\"os\":\"linux\",\"architecture\":\"x64\","
             "\"installedAt\":\"2026-11-02T10:00:00Z\"},\"requiresCommand\":false,\"commands\":[],\"changes\":["
             "{\"sequence\":1,\"kind\":\"json-key\",\"state\":\"applied\",\"reversed\":false,"
             "\"file\":\"%s/p.json\",\"key\":[\"logging\"],\"value\":true,\"previous\":false}],\"nextSequence\":2}",
             place.home, place.home, place.config_directory);
    write_text(hosts, "reverser.json", record);
    snprintf(record, sizeof record,
             "{\"id\":\"commander\",\"kind\":\"host\",\"version\":\"1\",\"home\":\"%s\","
             "\"application\":{\"id\":\"claude\"},\"provenance\":"
             "{\"method\":\"npm\",\"version\":\"1\",\"location\":\"%s\",\"os\":\"linux\",\"architecture\":\"x64\","
             "\"installedAt\":\"2026-11-02T10:00:00Z\"},\"requiresCommand\":false,\"commands\":[{\"name\":\"cc\","
             "\"requested\":\"cc\",\"owner\":\"host\",\"state\":\"active\"}],\"changes\":[]}",
             place.home, place.home);
    write_text(hosts, "commander.json", record);
    snprintf(hosts, sizeof hosts, "%s/hosts", place.command_state);
    write_text(hosts, "commander.json", record);
    snprintf(record, sizeof record,
             "{\"id\":\"namer\",\"kind\":\"host\",\"version\":\"1\",\"home\":\"%s\",\"provenance\":"
             "{\"method\":\"npm\",\"version\":\"1\",\"location\":\"%s\",\"os\":\"linux\",\"architecture\":\"x64\","
             "\"installedAt\":\"2026-11-02T10:00:00Z\"},\"requiresCommand\":false,\"commands\":[],\"changes\":[]}",
             place.home, place.home);
    write_text(hosts, "namer.json", record);
    installed_bundle();
    CHECK(spisor_make_directories(place.entries) == SPISOR_OK);
#ifndef _WIN32
    char probe[1300];
    snprintf(probe, sizeof probe, "%s/probe", place.programs);
    CHECK(chmod(probe, 0755) == 0);
#endif
}

typedef spisor_status (*operation)(void);

static spisor_status merge_packages(void) {
    const runtime_install_definition *install = runtime_install_definition_of();
    runtime_install_packages_argument argument = SPISOR_INIT(runtime_install_packages_argument);
    runtime_install_packages_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    argument.portable = place.portable;
    argument.item = "tool";
    argument.manifest_packages = &manifest_packages.root;
    status = install->packages(install->context, &argument, &answer, &refusal);
    CHECK(status != SPISOR_OK || (answer.package_count == 2 && answer.packages[1].options != NULL));
    status = empty_unless_answered(status, &answer, sizeof answer);
    install->release_packages_answer(install->context, &answer);
    install->release_refusal(install->context, &refusal);
    return status;
}

/** Whether the user's packages.json still holds what it held. */
static int packages_file_unchanged(void) {
    char file[1300];
    size_t length = 0;
    snprintf(file, sizeof file, "%s/packages.json", place.portable);
    uint8_t *bytes = spisor_read_file_reporting(file, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    int unchanged = bytes != NULL && length == strlen(PACKAGES_FILE) && memcmp(bytes, PACKAGES_FILE, length) == 0;
    spisor_memory_release(bytes);
    return unchanged;
}

static spisor_status resolve_paths(void) {
    const runtime_paths_definition *paths = runtime_paths_definition_of();
    runtime_paths_resolve_argument argument = SPISOR_INIT(runtime_paths_resolve_argument);
    runtime_paths_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    argument.home = place.home;
    argument.names = &names.root;
    status = paths->resolve(paths->context, &argument, &answer, &refusal);
    status = empty_unless_answered(status, &answer, sizeof answer);
    paths->release_answer(paths->context, &answer);
    paths->release_refusal(paths->context, &refusal);
    return status;
}

static spisor_status resolve_places(void) {
    const runtime_places_definition *places = runtime_places_definition_of();
    runtime_variable environment[] = {LOCAL_APP_DATA, {"SPISOR_HOME", ""}};
    runtime_places_resolve_argument argument = SPISOR_INIT(runtime_places_resolve_argument);
    runtime_places_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    argument.home = place.home;
    argument.environment = environment;
    argument.environment_count = 2;
    status = places->resolve(places->context, &argument, &answer, &refusal);
    status = empty_unless_answered(status, &answer, sizeof answer);
    places->release_answer(places->context, &answer);
    places->release_refusal(places->context, &refusal);
    return status;
}

static spisor_status set_secret(void) {
    const runtime_secrets_definition *secrets = runtime_secrets_definition_of();
    runtime_secret_places places = SPISOR_INIT(runtime_secret_places);
    runtime_secrets_set_argument argument = SPISOR_INIT(runtime_secrets_set_argument);
    runtime_secrets_set_answer answer = SPISOR_INIT(runtime_secrets_set_answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    places.secrets_file = place.secrets_file;
    places.force_file_store = 1;
    argument.places = &places;
    argument.plugin = "p";
    argument.name = "token";
    argument.value = "v1";
    status = secrets->set(secrets->context, &argument, &answer, &refusal);
    secrets->release_refusal(secrets->context, &refusal);
    return status;
}

static spisor_status set_config(void) {
    const runtime_config_definition *definition = runtime_config_definition_of();
    runtime_config_plugin plugin = SPISOR_INIT(runtime_config_plugin);
    runtime_settings_change change = SPISOR_INIT(runtime_settings_change);
    runtime_config_set_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    plugin.home = place.home;
    plugin.portable = place.portable;
    plugin.plugin = "p";
    plugin.config = &config.root;
    change.key = "a.c";
    change.value = &value.root;
    status = definition->set(definition->context, &plugin, &change, &answer, &refusal);
    status = empty_unless_answered(status, &answer, sizeof answer);
    definition->release_set_answer(definition->context, &answer);
    definition->release_refusal(definition->context, &refusal);
    return status;
}

#define NOTED_URL "http://192.168.1.5"

/** A set whose value earns a note, then config's note of the same setting. */
static spisor_status set_and_note(void) {
    const runtime_config_definition *definition = runtime_config_definition_of();
    runtime_config_plugin plugin = SPISOR_INIT(runtime_config_plugin);
    runtime_settings_change change = SPISOR_INIT(runtime_settings_change);
    runtime_config_get_argument asked = SPISOR_INIT(runtime_config_get_argument);
    runtime_config_set_answer saved;
    runtime_config_note_answer told;
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    start_empty(&saved, sizeof saved);
    start_empty(&told, sizeof told);
    plugin.home = place.home;
    plugin.portable = place.portable;
    plugin.plugin = "noted";
    plugin.access = &noted_access.root;
    change.key = asked.key = "endpoints";
    change.value = &noted_value.root;
    status = definition->set(definition->context, &plugin, &change, &saved, &refusal);
    status = empty_unless_answered(status, &saved, sizeof saved);
    CHECK(status != SPISOR_OK || (saved.note != NULL && strstr(saved.note, "endpoints[0]") != NULL));
    if (status == SPISOR_OK) {
        status = definition->note(definition->context, &plugin, &asked, &told, &refusal);
        status = empty_unless_answered(status, &told, sizeof told);
        CHECK(status != SPISOR_OK || told.note != NULL);
    }
    definition->release_set_answer(definition->context, &saved);
    definition->release_note_answer(definition->context, &told);
    definition->release_refusal(definition->context, &refusal);
    return status;
}

/** A set of a remembered setting, then one that empties it, each keeping its note. */
static spisor_status set_and_empty_remembered(void) {
    const runtime_config_definition *definition = runtime_config_definition_of();
    const spisor_value nothing = {.kind = SPISOR_VALUE_NULL};
    const spisor_value *const values[2] = {&value.root, &nothing};
    const runtime_setting_declaration remembered = {.key = "map", .type = "structured", .remembered = 1};
    runtime_config_plugin plugin = SPISOR_INIT(runtime_config_plugin);
    runtime_settings_change change = SPISOR_INIT(runtime_settings_change);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status = SPISOR_OK;
    plugin.home = place.home;
    plugin.portable = place.portable;
    plugin.plugin = "door";
    plugin.settings = &remembered;
    plugin.setting_count = 1;
    change.key = "map";
    for (size_t index = 0; status == SPISOR_OK && index < 2; index++) {
        runtime_config_set_answer answer;
        start_empty(&answer, sizeof answer);
        change.value = values[index];
        status = definition->set(definition->context, &plugin, &change, &answer, &refusal);
        status = empty_unless_answered(status, &answer, sizeof answer);
        definition->release_set_answer(definition->context, &answer);
    }
    definition->release_refusal(definition->context, &refusal);
    return status;
}

static spisor_status all_settings(void) {
    const runtime_settings_definition *settings = runtime_settings_definition_of();
    runtime_settings_scope scope = SPISOR_INIT(runtime_settings_scope);
    spisor_value_tree values;
    start_empty(&values, sizeof values);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    scope.home = place.home;
    scope.portable = place.portable;
    status = settings->all(settings->context, &scope, &values, &refusal);
    status = empty_unless_answered(status, &values, sizeof values);
    settings->release_tree(settings->context, &values);
    settings->release_refusal(settings->context, &refusal);
    return status;
}

static spisor_status write_log(void) {
    const runtime_log_definition *log = runtime_log_definition_of();
    runtime_log_entry entry = SPISOR_INIT(runtime_log_entry);
    runtime_log_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    entry.home = place.home;
    entry.portable = place.portable;
    entry.plugin = "p";
    entry.config = &config.root;
    entry.start = START;
    entry.time = TIME;
    entry.level = RUNTIME_LOG_INFO;
    entry.message = "m";
    status = log->write(log->context, &entry, &answer, &refusal);
    status = empty_unless_answered(status, &answer, sizeof answer);
    log->release_answer(log->context, &answer);
    log->release_refusal(log->context, &refusal);
    return status;
}

/** Resolves the fake forge's repo from forge:5, keeping naula's record in the base, and checks the homes it answers. */
static spisor_status resolve_a_repo(void) {
    const runtime_identity_definition *identity = runtime_identity_definition_of();
    static const char *const at[1] = {"forge:5"};
    runtime_identity_resolve_argument argument = SPISOR_INIT(runtime_identity_resolve_argument);
    runtime_identity_resolution answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.id = FAKE_ID;
    argument.at = at;
    argument.at_count = 1;
    argument.cache = place.base;
    spisor_status status = identity->resolve(identity->context, &argument, &answer, &refusal);
    if (status == SPISOR_OK && (answer.home_count != 2 || answer.homes[0] == NULL || strcmp(answer.homes[0], "forge:5") != 0 ||
                                answer.true_tip == NULL || answer.verdict_count != 2)) {
        status = WRONG_ANSWER;
    }
    status = empty_unless_answered(status, &answer, sizeof answer);
    identity->release_resolution(identity->context, &answer);
    identity->release_refusal(identity->context, &refusal);
    return status;
}

#define REPO_FILE "{\"format\":2,\"name\":\"lib\",\"importName\":\"lib\",\"homes\":[{\"provider\":\"forge\",\"account\":\"a\"}]}"

/** naula reads repo.json through cJSON, so a failing allocation inside cJSON must answer out of memory too. */
static spisor_status parse_a_repo_file(void) {
    naula_repo_file file;
    naula_refusal refusal;
    memset(&file, 0, sizeof file);
    file.size = sizeof file;
    memset(&refusal, 0, sizeof refusal);
    refusal.size = sizeof refusal;
    naula_status status = naula_repo_file_parse((const uint8_t *)REPO_FILE, strlen(REPO_FILE), &file, &refusal);
    naula_repo_file_release(&file);
    return status == NAULA_OK ? SPISOR_OK : status == NAULA_OUT_OF_MEMORY ? SPISOR_OUT_OF_MEMORY : WRONG_ANSWER;
}

static uint64_t attempts_of_a_repo_file_parse(void) {
    spisor_memory_fail_at(0);
    CHECK(parse_a_repo_file() == SPISOR_OK);
    return spisor_memory_attempts();
}

/**
 * The library's hooks, which every binary installs, are the ones naula's cJSON allocates through: the two are one
 * cJSON since naula_cjson replaced the library's, so with cJSON's own malloc in their place the parse makes fewer
 * counted attempts.
 */
static void naula_json_allocates_through_the_library_allocator(void) {
    uint64_t hooked = attempts_of_a_repo_file_parse();
    cJSON_InitHooks(NULL);
    uint64_t unhooked = attempts_of_a_repo_file_parse();
    spisor_json_use_library_allocator();
    if (hooked <= unhooked) {
        fprintf(stderr, "a repo file parse made %llu counted attempts with the library's hooks and %llu without\n",
                (unsigned long long)hooked, (unsigned long long)unhooked);
        check_failures++;
    }
}

/** The file: url of a path, every byte but the plain ones percent-encoded. */
static void file_url_of(const char *path, char *url, size_t capacity) {
    size_t length = (size_t)snprintf(url, capacity, path[0] == '/' ? "file://" : "file:///");
    for (const unsigned char *at = (const unsigned char *)path; *at != 0 && length + 4 < capacity; at++) {
        unsigned char character = *at == '\\' ? '/' : *at;
        int plain = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
                    (character >= '0' && character <= '9') || strchr("/-._~:", character) != NULL;
        length += (size_t)(plain ? snprintf(url + length, capacity - length, "%c", character)
                                 : snprintf(url + length, capacity - length, "%%%02X", character));
    }
}

static spisor_status fetch_a_file(void) {
    const runtime_fetch_definition *fetch = runtime_fetch_definition_of();
    runtime_fetch_get_argument argument = SPISOR_INIT(runtime_fetch_get_argument);
    runtime_fetch_get_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    char source[1400];
    char url[4200];
    char destination[1400];
    spisor_status status;
    snprintf(source, sizeof source, "%s/settings.json", place.config_directory);
    snprintf(destination, sizeof destination, "%s/fetched/settings.json", place.base);
    file_url_of(source, url, sizeof url);
    argument.url = url;
    argument.destination = destination;
    status = fetch->get(fetch->context, &argument, &answer, &refusal);
    status = empty_unless_answered(status, &answer, sizeof answer);
    fetch->release_answer(fetch->context, &answer);
    fetch->release_refusal(fetch->context, &refusal);
    return status;
}

/** Whether no file stands anywhere under directory, which need not exist. */
static int holds_no_file(const char *directory) {
    spisor_directory_listing listing;
    if (spisor_list_directory(directory, &listing) != SPISOR_OK) {
        return 1;
    }
    int none = 1;
    for (size_t index = 0; none && index < listing.count; index++) {
        char path[1600];
        snprintf(path, sizeof path, "%s/%s", directory, listing.entries[index].name);
        none = listing.entries[index].is_directory && holds_no_file(path);
    }
    spisor_free_directory_listing(&listing);
    return none;
}

/** Whether a get left nothing in the destination's folder, neither the file nor its partial download. */
static int fetched_nothing(void) {
    char folder[1400];
    snprintf(folder, sizeof folder, "%s/fetched", place.base);
    return holds_no_file(folder);
}

static spisor_status find_on_path(void) {
    const runtime_detect_definition *detect = runtime_detect_definition_of();
    runtime_variable environment[] = {{"PATH", place.programs}, {"PATHEXT", ".EXE"}};
    runtime_detect_on_path_argument argument = SPISOR_INIT(runtime_detect_on_path_argument);
    runtime_detect_on_path_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    argument.binary = "probe";
    argument.environment = environment;
    argument.environment_count = 2;
    status = detect->on_path(detect->context, &argument, &answer, &refusal);
    status = empty_unless_answered(status, &answer, sizeof answer);
    detect->release_answer(detect->context, &answer);
    detect->release_refusal(detect->context, &refusal);
    return status;
}

static spisor_status register_a_host(void) {
    const runtime_registry_definition *registry = runtime_registry_definition_of();
    runtime_registry_provenance provenance = SPISOR_INIT(runtime_registry_provenance);
    runtime_registry_start start = SPISOR_INIT(runtime_registry_start);
    runtime_registration registration = SPISOR_INIT(runtime_registration);
    runtime_registry_register_argument argument = SPISOR_INIT(runtime_registry_register_argument);
    runtime_registry_registration_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    provenance.method = "npm";
    provenance.version = "1.0.0";
    provenance.location = place.home;
    provenance.os = "linux";
    provenance.architecture = "x64";
    provenance.installed_at = "2026-11-02T10:00:00Z";
    provenance.options = &config.root;
    start.runtime = RUNTIME_REGISTRY_START_NATIVE;
    start.entry = "bin/host";
    registration.id = "claude";
    registration.version = "1.0.0";
    registration.home = place.home;
    registration.application = &names.root;
    registration.provenance = &provenance;
    registration.start = &start;
    argument.state = place.state;
    argument.registration = &registration;
    status = registry->register_host(registry->context, &argument, &answer, &refusal);
    status = empty_unless_answered(status, &answer, sizeof answer);
    registry->release_answer(registry->context, &answer);
    registry->release_refusal(registry->context, &refusal);
    return status;
}

static spisor_status apply_a_change_as(const char *host) {
    const runtime_changes_definition *changes = runtime_changes_definition_of();
    const char *const key[] = {"a", "c"};
    char file[1300];
    runtime_change change = SPISOR_INIT(runtime_change);
    runtime_changes_apply_argument argument = SPISOR_INIT(runtime_changes_apply_argument);
    runtime_changes_apply_answer answer = SPISOR_INIT(runtime_changes_apply_answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    snprintf(file, sizeof file, "%s/p.json", place.config_directory);
    change.kind = RUNTIME_CHANGE_KIND_JSON_KEY;
    change.file = file;
    change.key = key;
    change.key_count = 2;
    change.value = &value.root;
    argument.state = place.state;
    argument.host = host;
    argument.change = &change;
    status = changes->apply(changes->context, &argument, &answer, &refusal);
    changes->release_refusal(changes->context, &refusal);
    return status;
}

static spisor_status apply_a_change(void) {
    return apply_a_change_as("changer");
}

/** An apply that first settles a pending record against the file, reading it to find whether its key is there. */
static spisor_status apply_after_settling(void) {
    return apply_a_change_as("settler");
}

/** Reverses reverser's one json-key change, whose record carries the previous value but not its bytes. */
static spisor_status reverse_a_change(void) {
    const runtime_changes_definition *changes = runtime_changes_definition_of();
    runtime_changes_reverse_argument argument = SPISOR_INIT(runtime_changes_reverse_argument);
    runtime_changes_reverse_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    argument.state = place.state;
    argument.host = "reverser";
    status = changes->reverse(changes->context, &argument, &answer, &refusal);
    if (status == SPISOR_OK && answer.reversed != 1) {
        status = SPISOR_REFUSED;
    }
    status = empty_unless_answered(status, &answer, sizeof answer);
    changes->release_reverse_answer(changes->context, &answer);
    changes->release_refusal(changes->context, &refusal);
    return status;
}

#define ENTRY_HOST "changer"

static void entry_path(char *path, size_t capacity, const char *relative) {
    snprintf(path, capacity, "%s/entries/" ENTRY_HOST "/%s", place.state, relative);
}

static void record_an_entry_file(const char *relative) {
    char path[1300];
    entry_path(path, sizeof path, relative);
    cJSON *change = cJSON_CreateObject();
    cJSON_AddStringToObject(change, "kind", "file");
    cJSON_AddStringToObject(change, "path", path);
    cJSON_AddStringToObject(change, "content", "of the version before");
    CHECK(runtime_changes_apply(place.state, ENTRY_HOST, change).answer == RUNTIME_CHANGES_RECORDED);
    cJSON_Delete(change);
}

/** An entry of a version before: a file the next one rewrites, one it no longer has, and one the user changed since. */
static void an_earlier_entry(void) {
    char folder[1300];
    entry_path(folder, sizeof folder, "");
    CHECK(spisor_make_directories(folder) == SPISOR_OK);
    record_an_entry_file("kept.txt");
    record_an_entry_file("gone.txt");
    record_an_entry_file("mine.txt");
    write_text(folder, "mine.txt", "of the user");
}

static spisor_status settle_an_entry(void) {
    const runtime_changes_definition *changes = runtime_changes_definition_of();
    char root[1300];
    char kept[1300];
    char added[1300];
    runtime_change files[2] = {SPISOR_INIT(runtime_change), SPISOR_INIT(runtime_change)};
    const runtime_settled_change settled[2] = {{&files[0]}, {&files[1]}};
    runtime_changes_settle_argument argument = SPISOR_INIT(runtime_changes_settle_argument);
    runtime_changes_settle_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    entry_path(root, sizeof root, "");
    entry_path(kept, sizeof kept, "kept.txt");
    entry_path(added, sizeof added, "added.txt");
    files[0].kind = files[1].kind = RUNTIME_CHANGE_KIND_FILE;
    files[0].path = kept;
    files[1].path = added;
    files[0].content = files[1].content = "of this version";
    argument.state = place.state;
    argument.host = ENTRY_HOST;
    argument.root = root;
    argument.changes = settled;
    argument.change_count = 2;
    spisor_status status = changes->settle(changes->context, &argument, &answer, &refusal);
    if (status == SPISOR_OK && answer.left_count != 1) {
        status = SPISOR_REFUSED;
    }
    status = empty_unless_answered(status, &answer, sizeof answer);
    changes->release_settle_answer(changes->context, &answer);
    changes->release_refusal(changes->context, &refusal);
    return status;
}

static int entry_file_is(const char *relative, const char *content) {
    char path[1300];
    size_t length = 0;
    entry_path(path, sizeof path, relative);
    uint8_t *bytes = spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    int is_same = bytes == NULL ? content == NULL
                                : content != NULL && length == strlen(content) && memcmp(bytes, content, length) == 0;
    spisor_memory_release(bytes);
    return is_same;
}

/** Whether a settle left the entry of the version before whole, or the new one, never a part of each. */
static int settled_whole_or_not_at_all(void) {
    int is_before = entry_file_is("kept.txt", "of the version before") && entry_file_is("added.txt", NULL) &&
                    entry_file_is("gone.txt", "of the version before");
    int is_after = entry_file_is("kept.txt", "of this version") && entry_file_is("added.txt", "of this version");
    return (is_before || is_after) && entry_file_is("mine.txt", "of the user");
}

#define SET_FILE "set.json"

static cJSON *member_change(const char *key) {
    char path[1300];
    entry_path(path, sizeof path, SET_FILE);
    cJSON *change = cJSON_CreateObject();
    cJSON_AddStringToObject(change, "kind", "json-key");
    cJSON_AddStringToObject(change, "file", path);
    cJSON_AddItemToArray(cJSON_AddArrayToObject(change, "key"), cJSON_CreateString(key));
    cJSON_AddStringToObject(change, "value", "of the host");
    return change;
}

/** An entry the user made theirs since: a file with other text, a member taken out, and one set by them alone. */
static void a_changed_entry(void) {
    char folder[1300];
    entry_path(folder, sizeof folder, "");
    CHECK(spisor_make_directories(folder) == SPISOR_OK);
    record_an_entry_file("edited.txt");
    write_text(folder, "edited.txt", "of the user");
    write_text(folder, SET_FILE, "{}");
    cJSON *theme = member_change("theme");
    CHECK(runtime_changes_apply(place.state, ENTRY_HOST, theme).answer == RUNTIME_CHANGES_RECORDED);
    cJSON_Delete(theme);
    write_text(folder, SET_FILE, "{\"editor\":\"of the user\"}");
}

/** Settles an entry that needs each way to keep what the user did: beside the file, set again, and in the record. */
static spisor_status settle_a_changed_entry(void) {
    const runtime_changes_definition *changes = runtime_changes_definition_of();
    static const char *const KEYS[2][1] = {{"theme"}, {"editor"}};
    char root[1300];
    char edited[1300];
    char settings[1300];
    spisor_value set;
    runtime_change wanted[3] = {SPISOR_INIT(runtime_change), SPISOR_INIT(runtime_change), SPISOR_INIT(runtime_change)};
    const runtime_settled_change settled[3] = {{&wanted[0]}, {&wanted[1]}, {&wanted[2]}};
    runtime_changes_settle_argument argument = SPISOR_INIT(runtime_changes_settle_argument);
    runtime_changes_settle_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    entry_path(root, sizeof root, "");
    entry_path(edited, sizeof edited, "edited.txt");
    entry_path(settings, sizeof settings, SET_FILE);
    memset(&set, 0, sizeof set);
    set.kind = SPISOR_VALUE_TEXT;
    set.text = "of the host";
    set.length = strlen(set.text);
    wanted[0].kind = RUNTIME_CHANGE_KIND_FILE;
    wanted[0].path = edited;
    wanted[0].content = "of this version";
    for (size_t index = 0; index < 2; index++) {
        wanted[index + 1].kind = RUNTIME_CHANGE_KIND_JSON_KEY;
        wanted[index + 1].file = settings;
        wanted[index + 1].key = KEYS[index];
        wanted[index + 1].key_count = 1;
        wanted[index + 1].value = &set;
    }
    argument.state = place.state;
    argument.host = ENTRY_HOST;
    argument.root = root;
    argument.changes = settled;
    argument.change_count = 3;
    spisor_status status = changes->settle(changes->context, &argument, &answer, &refusal);
    if (status == SPISOR_OK && answer.left_count != 2) {
        status = SPISOR_REFUSED;
    }
    status = empty_unless_answered(status, &answer, sizeof answer);
    changes->release_settle_answer(changes->context, &answer);
    changes->release_refusal(changes->context, &refusal);
    return status;
}

static void an_entry_over_a_broken_file(void) {
    char folder[1300];
    entry_path(folder, sizeof folder, "");
    CHECK(spisor_make_directories(folder) == SPISOR_OK);
    write_text(folder, SET_FILE, "{\"theme\": ");
}

/** Settles an entry whose one change is refused, or looks at it; OK for a refusal whose fix names the file to repair. */
static spisor_status refused_over_a_broken_file(int is_look) {
    const runtime_changes_definition *changes = runtime_changes_definition_of();
    static const char *const KEY[1] = {"theme"};
    char settings[1300];
    spisor_value set = {.kind = SPISOR_VALUE_BOOLEAN, .boolean = 1};
    runtime_change member = SPISOR_INIT(runtime_change);
    const runtime_settled_change settled = {&member};
    runtime_changes_settle_argument argument = SPISOR_INIT(runtime_changes_settle_argument);
    runtime_changes_settle_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    entry_path(settings, sizeof settings, SET_FILE);
    member.kind = RUNTIME_CHANGE_KIND_JSON_KEY;
    member.file = settings;
    member.key = KEY;
    member.key_count = 1;
    member.value = &set;
    argument.state = place.state;
    argument.host = ENTRY_HOST;
    argument.changes = &settled;
    argument.change_count = 1;
    spisor_status status = is_look ? changes->look(changes->context, &argument, &refusal)
                                   : changes->settle(changes->context, &argument, &answer, &refusal);
    int is_named = status == SPISOR_REFUSED && refusal.fix != NULL && strstr(refusal.fix, SET_FILE) != NULL;
    status = empty_unless_answered(status, &answer, sizeof answer);
    changes->release_settle_answer(changes->context, &answer);
    changes->release_refusal(changes->context, &refusal);
    return is_named ? SPISOR_OK : status;
}

static spisor_status settle_over_a_broken_file(void) {
    return refused_over_a_broken_file(0);
}

static spisor_status look_over_a_broken_file(void) {
    return refused_over_a_broken_file(1);
}

/** Looks at a folder, at two members of a file only the first of them makes, and at a copy of that file. */
static spisor_status look_at_an_entry(void) {
    const runtime_changes_definition *changes = runtime_changes_definition_of();
    static const char *const FIRST[1] = {"theme"};
    static const char *const SECOND[1] = {"editor"};
    char settings[1300];
    char copied[1300];
    char root[1300];
    spisor_value set = {.kind = SPISOR_VALUE_BOOLEAN, .boolean = 1};
    runtime_change folder = SPISOR_INIT(runtime_change);
    runtime_change making = SPISOR_INIT(runtime_change);
    runtime_change made = SPISOR_INIT(runtime_change);
    runtime_change copy = SPISOR_INIT(runtime_change);
    const runtime_settled_change looked[4] = {{&folder}, {&making}, {&made}, {&copy}};
    runtime_changes_settle_argument argument = SPISOR_INIT(runtime_changes_settle_argument);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    entry_path(root, sizeof root, "looked");
    entry_path(settings, sizeof settings, "looked.json");
    folder.kind = RUNTIME_CHANGE_KIND_DIRECTORY;
    folder.path = root;
    making.kind = made.kind = RUNTIME_CHANGE_KIND_JSON_KEY;
    making.file = made.file = settings;
    making.key = FIRST;
    made.key = SECOND;
    making.key_count = made.key_count = 1;
    making.value = made.value = &set;
    making.create = 1;
    entry_path(copied, sizeof copied, "looked-copy.json");
    copy.kind = RUNTIME_CHANGE_KIND_FILE;
    copy.path = copied;
    copy.source = settings;
    argument.state = place.state;
    argument.host = ENTRY_HOST;
    argument.root = root;
    argument.changes = looked;
    argument.change_count = 4;
    spisor_status status = changes->look(changes->context, &argument, &refusal);
    changes->release_refusal(changes->context, &refusal);
    return status;
}

static int looked_and_wrote_nothing(void) {
    return entry_file_is("looked.json", NULL);
}

static int left_the_broken_file(void) {
    return entry_file_is(SET_FILE, "{\"theme\": ");
}

/** Whether a settle left the user's text where it was, or the new entry whole with that text beside it. */
static int kept_what_the_user_wrote(void) {
    int is_before = entry_file_is("edited.txt", "of the user") && entry_file_is("edited.txt.yours", NULL) &&
                    entry_file_is(SET_FILE, "{\"editor\":\"of the user\"}");
    int is_after = entry_file_is("edited.txt", "of this version") && entry_file_is("edited.txt.yours", "of the user");
    return is_before || is_after;
}

/** An entry that set a member the user had a value of, and who then took the member out. */
static void an_entry_over_a_value(void) {
    char folder[1300];
    entry_path(folder, sizeof folder, "");
    CHECK(spisor_make_directories(folder) == SPISOR_OK);
    write_text(folder, SET_FILE, "{\"theme\":\"earlier, of the user\"}");
    cJSON *theme = member_change("theme");
    CHECK(runtime_changes_apply(place.state, ENTRY_HOST, theme).answer == RUNTIME_CHANGES_RECORDED);
    cJSON_Delete(theme);
    write_text(folder, SET_FILE, "{}");
}

/** Settles an entry that wants nothing any more. */
static spisor_status settle_nothing(void) {
    const runtime_changes_definition *changes = runtime_changes_definition_of();
    char root[1300];
    runtime_changes_settle_argument argument = SPISOR_INIT(runtime_changes_settle_argument);
    runtime_changes_settle_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    entry_path(root, sizeof root, "");
    argument.state = place.state;
    argument.host = ENTRY_HOST;
    argument.root = root;
    spisor_status status = changes->settle(changes->context, &argument, &answer, &refusal);
    status = empty_unless_answered(status, &answer, sizeof answer);
    changes->release_settle_answer(changes->context, &answer);
    changes->release_refusal(changes->context, &refusal);
    return status;
}

static int file_holds(const char *path, const char *text) {
    size_t length = 0;
    uint8_t *bytes = spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    size_t wanted = strlen(text);
    int holds = 0;
    for (size_t at = 0; bytes != NULL && !holds && at + wanted <= length; at++) {
        holds = memcmp(bytes + at, text, wanted) == 0;
    }
    spisor_memory_release(bytes);
    return holds;
}

/** Whether the value the user had is in their file again, or still in the record. */
static int kept_the_earlier_value(void) {
    char settings[1300];
    char record[1300];
    entry_path(settings, sizeof settings, SET_FILE);
    snprintf(record, sizeof record, "%s/hosts/" ENTRY_HOST ".json", place.state);
    return file_holds(settings, "earlier, of the user") || file_holds(record, "earlier, of the user");
}

/**
 * Whether host's registration holds at most `count` applied changes.
 *
 * @implNote A pending record may stay: an undo that memory kept from storing its withdrawal leaves one, which the next
 * apply settles against the file.
 */
static int holds_at_most(const char *host, int count) {
    cJSON *registration = NULL;
    CHECK(runtime_registry_load(place.state, host, &registration) == RUNTIME_REGISTRY_OK);
    int applied = 0;
    const cJSON *change;
    cJSON_ArrayForEach(change, cJSON_GetObjectItemCaseSensitive(registration, "changes")) {
        const char *state = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(change, "state"));
        applied += state != NULL && strcmp(state, "applied") == 0;
    }
    cJSON_Delete(registration);
    return applied <= count;
}

/** Whether the file still holds what it held before the apply. */
static int file_unchanged(void) {
    char file[1300];
    size_t length = 0;
    snprintf(file, sizeof file, "%s/p.json", place.config_directory);
    uint8_t *bytes = spisor_read_file_reporting(file, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    int unchanged = bytes != NULL && length == strlen(CHANGED_FILE) && memcmp(bytes, CHANGED_FILE, length) == 0;
    spisor_memory_release(bytes);
    return unchanged;
}

/** Whether an apply after settling recorded no change of its own, the file as it was. */
static int settled_and_changed_nothing(void) {
    return file_unchanged() && holds_at_most("settler", 1);
}

/**
 * Whether an apply changed nothing: the file as it was and no change recorded.
 *
 * @implNote Not the registration's bytes: once the pending record was written, its number is never handed out again,
 * so the counter may have moved.
 */
static int changed_nothing(void) {
    return file_unchanged() && holds_at_most("changer", 0);
}

static spisor_status delete_a_command(void) {
    const runtime_commands_definition *commands = runtime_commands_definition_of();
    runtime_commands_delete_argument argument = SPISOR_INIT(runtime_commands_delete_argument);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    argument.state = place.state;
    argument.host = "commander";
    argument.name = "cc";
    status = commands->remove(commands->context, &argument, &refusal);
    commands->release_refusal(commands->context, &refusal);
    return status;
}

/** Whether a delete left the command active in the stored registration. */
static int deleted_nothing(void) {
    cJSON *registration = NULL;
    CHECK(runtime_registry_load(place.state, "commander", &registration) == RUNTIME_REGISTRY_OK);
    const cJSON *command = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(registration, "commands"), 0);
    const char *state = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(command, "state"));
    int active = state != NULL && strcmp(state, "active") == 0;
    cJSON_Delete(registration);
    return active;
}

static spisor_status list_plugins(void) {
    const runtime_lists_definition *lists = runtime_lists_definition_of();
    runtime_lists_plugins_argument argument = SPISOR_INIT(runtime_lists_plugins_argument);
    runtime_list answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    argument.installed = &plugin_rows.root;
    argument.detected = &plugin_rows.root;
    argument.available = &plugin_rows.root;
    status = lists->plugins(lists->context, &argument, &answer, &refusal);
    status = empty_unless_answered(status, &answer, sizeof answer);
    lists->release_list(lists->context, &answer);
    lists->release_refusal(lists->context, &refusal);
    return status;
}

static spisor_status list_applications(void) {
    const runtime_lists_definition *lists = runtime_lists_definition_of();
    runtime_variable environment[] = {{"PATH", place.programs}, {"PATHEXT", ".EXE"}};
    runtime_list_detection detections[] = {{"opencode-host", 1, NULL}};
    runtime_lists_applications_argument argument = SPISOR_INIT(runtime_lists_applications_argument);
    runtime_list answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    argument.items = &catalog_items.root;
    argument.state = place.state;
    argument.environment = environment;
    argument.environment_count = 2;
    argument.detections = detections;
    argument.detection_count = 1;
    status = lists->applications(lists->context, &argument, &answer, &refusal);
    status = empty_unless_answered(status, &answer, sizeof answer);
    lists->release_list(lists->context, &answer);
    lists->release_refusal(lists->context, &refusal);
    return status;
}

static spisor_status remember_a_name(void) {
    const runtime_marketplace_definition *marketplace = runtime_marketplace_definition_of();
    runtime_marketplace_remember_argument argument = SPISOR_INIT(runtime_marketplace_remember_argument);
    runtime_marketplace_remember_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    argument.state = place.state;
    argument.marketplace = "spisor";
    argument.name = "calendar";
    argument.id = FAKE_ID;
    static const char *const at[1] = {"forge:5"};
    argument.at = at;
    argument.at_count = 1;
    status = marketplace->remember(marketplace->context, &argument, &answer, &refusal);
    status = empty_unless_answered(status, &answer, sizeof answer);
    marketplace->release_remember_answer(marketplace->context, &answer);
    marketplace->release_refusal(marketplace->context, &refusal);
    return status;
}

static void a_copy_to_fetch(void) {
    write_text(place.base, "marketplace.json", MARKETPLACE_COPY);
}

/** Reads the marketplace by fetching its copy into a destination, which the read removes once it has read it. */
static spisor_status read_a_fetched_copy(void) {
    const runtime_marketplace_definition *marketplace = runtime_marketplace_definition_of();
    runtime_marketplace_read_argument argument = SPISOR_INIT(runtime_marketplace_read_argument);
    runtime_marketplace_copy_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    char source[1300];
    char url[4200];
    char destination[1300];
    snprintf(source, sizeof source, "%s/marketplace.json", place.base);
    snprintf(destination, sizeof destination, "%s/downloaded/marketplace.json", place.base);
    file_url_of(source, url, sizeof url);
    argument.id = "spisor";
    argument.url = url;
    argument.destination = destination;
    spisor_status status = marketplace->read(marketplace->context, &argument, &answer, &refusal);
    status = empty_unless_answered(status, &answer, sizeof answer);
    marketplace->release_copy_answer(marketplace->context, &answer);
    marketplace->release_refusal(marketplace->context, &refusal);
    return status;
}

static int left_no_download(void) {
    char folder[1300];
    snprintf(folder, sizeof folder, "%s/downloaded", place.base);
    return holds_no_file(folder);
}

static spisor_status read_a_copy(void) {
    const runtime_marketplace_definition *marketplace = runtime_marketplace_definition_of();
    runtime_marketplace_read_argument argument = SPISOR_INIT(runtime_marketplace_read_argument);
    runtime_marketplace_copy_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    argument.id = "spisor";
    argument.url = "https://example.com/marketplace.json";
    argument.text = MARKETPLACE_COPY;
    status = marketplace->read(marketplace->context, &argument, &answer, &refusal);
    status = empty_unless_answered(status, &answer, sizeof answer);
    marketplace->release_copy_answer(marketplace->context, &answer);
    marketplace->release_refusal(marketplace->context, &refusal);
    return status;
}

/** Whether a remember left no record of names behind. */
static int remembered_nothing(void) {
    char record[1300];
    snprintf(record, sizeof record, "%s/marketplace-names.json", place.state);
    return spisor_probe_file(record) != SPISOR_FILE_PRESENT;
}

static spisor_status list_installed_versions(void) {
    const runtime_cache_definition *cache = runtime_cache_definition_of();
    char cache_place[1100];
    runtime_cache_place_argument argument = SPISOR_INIT(runtime_cache_place_argument);
    runtime_cache_installed_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    snprintf(cache_place, sizeof cache_place, "%s/cache", place.base);
    argument.cache = cache_place;
    status = cache->installed(cache->context, &argument, &answer, &refusal);
    CHECK(status != SPISOR_OK || (answer.bundle_count == 1 && answer.bundles[0].version_count == 1));
    status = empty_unless_answered(status, &answer, sizeof answer);
    cache->release_installed_answer(cache->context, &answer);
    cache->release_refusal(cache->context, &refusal);
    return status;
}

static spisor_status merge_catalogs(void) {
    const runtime_catalog_definition *catalog = runtime_catalog_definition_of();
    runtime_catalog_reading readings[2] = {{{RUNTIME_CATALOG_LOCAL, "/first.json"}, &whole_catalog.root},
                                           {{RUNTIME_CATALOG_HTTPS, "https://example.com/c.json"}, &whole_catalog.root}};
    runtime_catalog_merge_argument argument = SPISOR_INIT(runtime_catalog_merge_argument);
    runtime_catalog_merge_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    argument.catalogs = readings;
    argument.catalog_count = 2;
    status = catalog->merge(catalog->context, &argument, &answer, &refusal);
    CHECK(status != SPISOR_OK || answer.shadowed_count == 2);
    status = empty_unless_answered(status, &answer, sizeof answer);
    catalog->release_merge_answer(catalog->context, &answer);
    catalog->release_refusal(catalog->context, &refusal);
    return status;
}

/** Whether a register left no record behind. */
static int registered_nothing(void) {
    char record[1300];
    snprintf(record, sizeof record, "%s/hosts/claude.json", place.state);
    return spisor_probe_file(record) != SPISOR_FILE_PRESENT;
}

/** Whether log's write left no line behind: no logs folder under the home at all. */
static int appended_nothing(void) {
    char logs[1200];
    snprintf(logs, sizeof logs, "%s/logs", place.home);
    return spisor_probe_file(logs) != SPISOR_FILE_PRESENT;
}

static void command_argument_of(runtime_command_argument *argument, const char *name, char *target, size_t capacity,
                                const runtime_variable *environment) {
    snprintf(target, capacity, "%s/probe", place.programs);
    argument->state = place.command_state;
    argument->host = "namer";
    argument->home = place.home;
    argument->name = name;
    argument->target = target;
    argument->environment = environment;
    argument->environment_count = 3;
}

/** Asks for ccl as namer while commander holds an active cc. */
static spisor_status request_a_command(void) {
    const runtime_commands_definition *commands = runtime_commands_definition_of();
    runtime_variable environment[] = {
        {"PATH", place.programs}, {"PATHEXT", ".EXE"}, {"SPISOR_PATH_ENTRIES", place.entries}};
    runtime_command_argument argument = SPISOR_INIT(runtime_command_argument);
    runtime_command_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    char target[1300];
    spisor_status status;
    command_argument_of(&argument, "ccl", target, sizeof target, environment);
    status = commands->request(commands->context, &argument, &answer, &refusal);
    if (status == SPISOR_OK && (answer.name == NULL || strcmp(answer.name, "ccl") != 0)) {
        status = SPISOR_REFUSED;
    }
    status = empty_unless_answered(status, &answer, sizeof answer);
    commands->release_answer(commands->context, &answer);
    commands->release_refusal(commands->context, &refusal);
    return status;
}

static spisor_status add_a_command(void) {
    const runtime_commands_definition *commands = runtime_commands_definition_of();
    runtime_variable environment[] = {
        {"PATH", place.programs}, {"PATHEXT", ".EXE"}, {"SPISOR_PATH_ENTRIES", place.entries}};
    runtime_command_argument argument = SPISOR_INIT(runtime_command_argument);
    runtime_command_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    char target[1300];
    spisor_status status;
    command_argument_of(&argument, "dd", target, sizeof target, environment);
    status = commands->add(commands->context, &argument, &answer, &refusal);
    status = empty_unless_answered(status, &answer, sizeof answer);
    commands->release_answer(commands->context, &answer);
    commands->release_refusal(commands->context, &refusal);
    return status;
}

/** Gives namer the command zz through add, so its shim and PATH entry carry change records. */
static void add_zz(void) {
    const runtime_commands_definition *commands = runtime_commands_definition_of();
    runtime_variable environment[] = {
        {"PATH", place.programs}, {"PATHEXT", ".EXE"}, {"SPISOR_PATH_ENTRIES", place.entries}};
    runtime_command_argument argument = SPISOR_INIT(runtime_command_argument);
    runtime_command_answer answer = SPISOR_INIT(runtime_command_answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    char target[1300];
    command_argument_of(&argument, "zz", target, sizeof target, environment);
    CHECK(commands->add(commands->context, &argument, &answer, &refusal) == SPISOR_OK);
    commands->release_answer(commands->context, &answer);
    commands->release_refusal(commands->context, &refusal);
}

static spisor_status rename_zz_to(const char *to) {
    const runtime_commands_definition *commands = runtime_commands_definition_of();
    runtime_variable environment[] = {{"PATH", place.programs}, {"PATHEXT", ".EXE"}};
    runtime_commands_rename_argument argument = SPISOR_INIT(runtime_commands_rename_argument);
    runtime_command_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    argument.state = place.command_state;
    argument.host = "namer";
    argument.from = "zz";
    argument.to = to;
    argument.environment = environment;
    argument.environment_count = 2;
    status = commands->rename(commands->context, &argument, &answer, &refusal);
    status = empty_unless_answered(status, &answer, sizeof answer);
    commands->release_answer(commands->context, &answer);
    commands->release_refusal(commands->context, &refusal);
    return status;
}

static spisor_status rename_a_command(void) {
    return rename_zz_to("dd");
}

/** Answers OK when the rename is refused, as it must be while commander holds an active cc. */
static spisor_status rename_onto_a_held_name(void) {
    spisor_status status = rename_zz_to("cc");
    return status == SPISOR_REFUSED ? SPISOR_OK : status == SPISOR_OK ? SPISOR_REFUSED : status;
}

typedef int (*untouched)(void);

/** Whether namer's registration holds exactly one active command, named `name`. */
static int namer_holds_only(const char *name) {
    cJSON *registration = NULL;
    CHECK(runtime_registry_load(place.command_state, "namer", &registration) == RUNTIME_REGISTRY_OK);
    const cJSON *commands = cJSON_GetObjectItemCaseSensitive(registration, "commands");
    const cJSON *command = cJSON_GetArrayItem(commands, 0);
    const char *held = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(command, "name"));
    const char *state = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(command, "state"));
    int only = cJSON_GetArraySize(commands) == 1 && held != NULL && strcmp(held, name) == 0 && state != NULL &&
               strcmp(state, "active") == 0;
    cJSON_Delete(registration);
    return only;
}

static int names_file(const char *path, const char *name) {
    size_t path_length = path == NULL ? 0 : strlen(path);
    size_t name_length = strlen(name);
    return path_length > name_length && strcmp(path + path_length - name_length, name) == 0 &&
           (path[path_length - name_length - 1] == '/' || path[path_length - name_length - 1] == '\\');
}

/**
 * Whether namer holds an unreversed record of `kind` whose `member` names `file`, or any of that kind when `file` is
 * NULL.
 */
static int recorded(const cJSON *registration, const char *kind, const char *member, const char *file) {
    const cJSON *entry;
    cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(registration, "changes")) {
        const char *entry_kind = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "kind"));
        if (entry_kind != NULL && strcmp(entry_kind, kind) == 0 &&
            !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "reversed")) &&
            (file == NULL || names_file(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, member)), file))) {
            return 1;
        }
    }
    return 0;
}

/** Whether each profile in the path entries place that names the shim folder has an unreversed profile-line record. */
static int every_profile_line_is_recorded(const cJSON *registration) {
    static const char *const profiles[] = {".profile", ".bashrc", ".zshrc", ".zprofile"};
    char shims[1300];
    int all = 1;
    snprintf(shims, sizeof shims, "%s/bin", place.command_state);
    for (size_t index = 0; all && index < sizeof profiles / sizeof profiles[0]; index++) {
        char profile[1400];
        size_t length = 0;
        snprintf(profile, sizeof profile, "%s/%s", place.entries, profiles[index]);
        uint8_t *bytes = spisor_read_file_reporting(profile, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
        int names_shims = bytes != NULL && strstr((const char *)bytes, shims) != NULL;
        spisor_memory_release(bytes);
        all = !names_shims || recorded(registration, "profile-line", "file", profiles[index]);
    }
    return all;
}

/** Whether every shim file, the PATH entry and each profile line on disk is one namer's registration records. */
static int every_change_is_recorded(void) {
    char shims[1300];
    spisor_directory_listing listing;
    cJSON *registration = NULL;
    snprintf(shims, sizeof shims, "%s/bin", place.command_state);
    CHECK(runtime_registry_load(place.command_state, "namer", &registration) == RUNTIME_REGISTRY_OK);
    int all = spisor_list_directory(shims, &listing) == SPISOR_OK;
    for (size_t index = 0; all && index < listing.count; index++) {
        all = recorded(registration, "file", "path", listing.entries[index].name);
    }
    spisor_free_directory_listing(&listing);
    all = all && (!path_file_present() || recorded(registration, "path-entry", NULL, NULL)) &&
          every_profile_line_is_recorded(registration);
    cJSON_Delete(registration);
    return all;
}

static int is_shim_of_zz(const char *file_name) {
    return strncmp(file_name, "zz", 2) == 0 && (file_name[2] == '\0' || file_name[2] == '.');
}

/** Whether the shim folder holds zz's shim files and nothing a failed call wrote beside them. */
static int shims_are_only_zz(void) {
    char shims[1300];
    spisor_directory_listing listing;
    snprintf(shims, sizeof shims, "%s/bin", place.command_state);
    int only = spisor_list_directory(shims, &listing) == SPISOR_OK;
    for (size_t index = 0; only && index < listing.count; index++) {
        only = is_shim_of_zz(listing.entries[index].name);
    }
    spisor_free_directory_listing(&listing);
    return only;
}

static int kept_zz_and_recorded_all(void) {
    return namer_holds_only("zz") && every_change_is_recorded() && shims_are_only_zz();
}

/** Whether a rename took effect: namer's one active command is dd. */
static int renamed_to_dd(void) {
    return namer_holds_only("dd");
}


/**
 * One operation to fail allocation by allocation. `prepare` runs after the fresh files and before the first failure;
 * `left_alone` names what a failure must not have changed; `took_effect`, when it holds after a failure, means the
 * call completed and must answer OK; `answer_checked` accepts OK, the operation having already turned a wrong OK
 * answer into another status.
 */
typedef struct failure_case {
    const char *label;
    operation run;
    void (*prepare)(void);
    untouched left_alone;
    untouched took_effect;
    int answer_checked;
} failure_case;

/** Whether one failed attempt answered as the case requires, reporting it when not. */
static int answered_as_required(const failure_case *each, uint64_t attempt, spisor_status status) {
    if (each->took_effect != NULL && each->took_effect()) {
        if (status == SPISOR_OK && every_change_is_recorded()) {
            return 1;
        }
        fprintf(stderr, "%s: failing allocation %llu took effect and answered %d, or left a change unrecorded\n",
                each->label,
                (unsigned long long)attempt, (int)status);
        return 0;
    }
    if (each->answer_checked && status == SPISOR_OK) {
        return 1;
    }
    if (each->left_alone != NULL && !each->left_alone()) {
        fprintf(stderr, "%s: failing allocation %llu answered out of memory after it wrote\n", each->label,
                (unsigned long long)attempt);
        return 0;
    }
    if (status != SPISOR_OUT_OF_MEMORY) {
        fprintf(stderr, "%s: failing allocation %llu answered %d\n", each->label, (unsigned long long)attempt,
                (int)status);
        return 0;
    }
    return 1;
}

/** The failures a run checks, from the third and fourth arguments; a last of 0 checks until the case runs whole. */
static uint64_t first_attempt = 1;
static uint64_t last_attempt = 0;

/** How many allocations the case makes when none fails. */
static uint64_t clean_allocations(const failure_case *each) {
    fresh_files();
    if (each->prepare != NULL) {
        each->prepare();
    }
    spisor_memory_fail_at(0);
    CHECK(each->run() == SPISOR_OK);
    return spisor_memory_attempts();
}

/**
 * Fails the operation's allocations one at a time until it runs whole, checking each failure as the file says and
 * as the case adds.
 */
static void every_failure_of_case(const failure_case *each, allocation_failure_mode mode) {
    const char *label = each->label;
    uint64_t allocations = clean_allocations(each);
    uint64_t attempt = first_attempt;
    for (; attempt < 100000 && (last_attempt == 0 || attempt <= last_attempt); attempt++) {
        fresh_files();
        if (each->prepare != NULL) {
            each->prepare();
        }
        int64_t baseline = spisor_memory_live_blocks();
        fail_allocation(mode, attempt);
        spisor_status status = each->run();
        int ran_whole = ends_failure_loop(label, attempt, allocations, spisor_memory_failed());
        spisor_memory_fail_at(0);
        if (spisor_memory_live_blocks() != baseline) {
            fprintf(stderr, "%s: failing allocation %llu left %lld blocks live\n", label, (unsigned long long)attempt,
                    (long long)(spisor_memory_live_blocks() - baseline));
            check_failures++;
            return;
        }
        if (ran_whole) {
            if (status != SPISOR_OK) {
                fprintf(stderr, "%s: with no failure it answered %d\n", label, (int)status);
                check_failures++;
            }
            printf("%s%s: %llu allocations, each failure answered out of memory\n", label,
                   allocation_failure_mode_name(mode), (unsigned long long)(attempt - 1));
            return;
        }
        if (!answered_as_required(each, attempt, status)) {
            check_failures++;
            return;
        }
    }
    if (last_attempt != 0 && attempt > last_attempt) {
        printf("%s%s: failures %llu to %llu answered out of memory\n", label, allocation_failure_mode_name(mode),
               (unsigned long long)first_attempt, (unsigned long long)last_attempt);
        return;
    }
    fprintf(stderr, "%s: never ran whole\n", label);
    check_failures++;
}

/** A label the commands, cache and catalog cases are narrowed to, from the second argument; empty runs them all. */
static const char *only_label = "";

static void every_failure_of(const failure_case *each) {
    if (strstr(each->label, only_label) == NULL) {
        return;
    }
    for (allocation_failure_mode mode = FAIL_ONE_ALLOCATION; mode < ALLOCATION_FAILURE_MODES; mode++) {
        every_failure_of_case(each, mode);
    }
}

static void every_failure_answers_out_of_memory(const char *label, operation run, untouched left_alone) {
    failure_case each = {label, run, NULL, left_alone, NULL, 0};
    every_failure_of(&each);
}

static void every_command_failure(const char *label, operation run, untouched took_effect) {
    failure_case each = {label, run, add_zz, kept_zz_and_recorded_all, took_effect, 0};
    every_failure_of(&each);
}

static void every_failure_after_preparing(const char *label, operation run, void (*prepare)(void),
                                          untouched left_alone) {
    failure_case each = {label, run, prepare, left_alone, NULL, 0};
    every_failure_of(&each);
}

static void every_service_but_commands(void) {
    every_failure_answers_out_of_memory("paths' resolve", resolve_paths, NULL);
    every_failure_answers_out_of_memory("places' resolve", resolve_places, NULL);
    every_failure_answers_out_of_memory("secrets' set", set_secret, NULL);
    every_failure_answers_out_of_memory("config's set", set_config, NULL);
    every_failure_answers_out_of_memory("config's set and note of a url in clear", set_and_note, NULL);
    every_failure_answers_out_of_memory("config's sets of a remembered setting", set_and_empty_remembered, NULL);
    every_failure_answers_out_of_memory("settings' all", all_settings, NULL);
    every_failure_answers_out_of_memory("log's write", write_log, appended_nothing);
    naula_json_allocates_through_the_library_allocator();
    every_failure_answers_out_of_memory("naula's repo file parse", parse_a_repo_file, NULL);
    every_failure_answers_out_of_memory("identity's resolve", resolve_a_repo, NULL);
    every_failure_answers_out_of_memory("fetch's get", fetch_a_file, fetched_nothing);
    every_failure_answers_out_of_memory("detect's on_path", find_on_path, NULL);
    every_failure_answers_out_of_memory("registry's register_host", register_a_host, registered_nothing);
    every_failure_answers_out_of_memory("changes' apply", apply_a_change, changed_nothing);
    every_failure_answers_out_of_memory("changes' apply after settling", apply_after_settling,
                                        settled_and_changed_nothing);
    every_failure_answers_out_of_memory("changes' reverse", reverse_a_change, NULL);
    every_failure_after_preparing("changes' settle", settle_an_entry, an_earlier_entry, settled_whole_or_not_at_all);
    every_failure_after_preparing("changes' settle over a broken file", settle_over_a_broken_file,
                                  an_entry_over_a_broken_file, left_the_broken_file);
    every_failure_after_preparing("changes' look over a broken file", look_over_a_broken_file,
                                  an_entry_over_a_broken_file, left_the_broken_file);
    every_failure_answers_out_of_memory("changes' look", look_at_an_entry, looked_and_wrote_nothing);
    every_failure_after_preparing("changes' settle of a changed entry", settle_a_changed_entry, a_changed_entry,
                                  kept_what_the_user_wrote);
    every_failure_after_preparing("changes' settle of nothing", settle_nothing, an_entry_over_a_value,
                                  kept_the_earlier_value);
    every_failure_answers_out_of_memory("lists' plugins", list_plugins, NULL);
    every_failure_answers_out_of_memory("lists' applications", list_applications, NULL);
    every_failure_answers_out_of_memory("marketplace's remember", remember_a_name, remembered_nothing);
    every_failure_answers_out_of_memory("marketplace's read", read_a_copy, NULL);
    every_failure_after_preparing("marketplace's read to a destination", read_a_fetched_copy, a_copy_to_fetch,
                                  left_no_download);
    every_failure_answers_out_of_memory("cache's installed", list_installed_versions, NULL);
    every_failure_answers_out_of_memory("catalog's merge", merge_catalogs, NULL);
    every_failure_answers_out_of_memory("install's packages", merge_packages, packages_file_unchanged);
}

#define CATALOG_INDEX                                                                                              \
    "{\"format\":2,\"items\":{\"a\":{\"kind\":\"plugin\",\"language\":\"typescript\",\"latest\":\"1.0.0\",\"versions\":{\"1.0.0\":{\"files\":{" \
    "\"plugin.json\":{\"url\":\"a/1.0.0/plugin.json\",\"sha256\":\""                                              \
    "0000000000000000000000000000000000000000000000000000000000000000\",\"size\":1}}}}}}}"
#define HELLO_SHA256 "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824"


static spisor_value_tree install_item = SPISOR_INIT(spisor_value_tree);
static spisor_value_tree short_item = SPISOR_INIT(spisor_value_tree);
static spisor_value_tree catalog_settings = SPISOR_INIT(spisor_value_tree);
static spisor_value_tree catalog_index = SPISOR_INIT(spisor_value_tree);

static void under_base(char *path, size_t capacity, const char *rest) {
    snprintf(path, capacity, "%s/%s", place.base, rest);
}

/** @implNote Asked without allocating, so a check a case makes inside its run never meets the failing allocation. */
static int exists_at(const char *path) {
#if defined(_WIN32)
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
#else
    struct stat status;
    return stat(path, &status) == 0;
#endif
}

static int exists_under_base(const char *rest) {
    char path[1400];
    under_base(path, sizeof path, rest);
    return exists_at(path);
}

static void marked_version(const char *version) {
    char directory[1300];
    cJSON *none = cJSON_CreateObject();
    snprintf(directory, sizeof directory, "%s/cache/bundles/a/%s", place.base, version);
    write_text(directory, "plugin.json", "{\"importName\":\"a\"}");
    CHECK(none != NULL && runtime_cache_write_marker(directory, none, none) == SPISOR_OK);
    cJSON_Delete(none);
}

/**
 * a@1.0.0, a@1.1.0 and a@2.0.0 installed, and a host's run naming a@1.1.0, so a sweep removes 1.0.0 alone; and two
 * result files, one a day untouched, which the sweep removes, and one fresh, which it keeps.
 */
static void three_versions_one_referenced(void) {
    char bundles[1300];
    char results[1300];
    char old[1400];
    marked_version("1.1.0");
    marked_version("2.0.0");
    under_base(bundles, sizeof bundles, "sweep-state/bundles");
    write_text(bundles, "claude-code.json", "{\"run\":{\"a\":\"1.1.0\"},\"next\":{}}");
    under_base(results, sizeof results, "sweep-state/results");
    write_text(results, "1-1.json", "\"left\"");
    write_text(results, "2-1.json", "\"fresh\"");
    snprintf(old, sizeof old, "%s/1-1.json", results);
    set_modified(old, runtime_now_milliseconds() - 25.0 * 3600000.0);
}

static int kept_the_referenced_and_the_newest(void) {
    return exists_under_base("cache/bundles/a/1.1.0/plugin.json") &&
           exists_under_base("cache/bundles/a/2.0.0/plugin.json") && exists_under_base("sweep-state/results/2-1.json");
}

static spisor_status sweep_the_cache(void) {
    const runtime_cache_definition *cache = runtime_cache_definition_of();
    char cache_place[1100];
    char state_place[1100];
    runtime_cache_sweep_argument argument = SPISOR_INIT(runtime_cache_sweep_argument);
    runtime_cache_sweep_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    under_base(cache_place, sizeof cache_place, "cache");
    under_base(state_place, sizeof state_place, "sweep-state");
    argument.cache = cache_place;
    argument.state = state_place;
    spisor_status status = cache->sweep(cache->context, &argument, &answer, &refusal);
    if (status == SPISOR_OK && (answer.removed_count != 1 || exists_under_base("cache/bundles/a/1.0.0/plugin.json") ||
                                exists_under_base("sweep-state/results/1-1.json") ||
                                !kept_the_referenced_and_the_newest())) {
        status = WRONG_ANSWER;
    }
    status = empty_unless_answered(status, &answer, sizeof answer);
    cache->release_sweep_answer(cache->context, &answer);
    cache->release_refusal(cache->context, &refusal);
    return status;
}

static spisor_status check_a_version(void) {
    const runtime_cache_definition *cache = runtime_cache_definition_of();
    char directory[1300];
    runtime_cache_check_argument argument = SPISOR_INIT(runtime_cache_check_argument);
    runtime_cache_check_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    under_base(directory, sizeof directory, "cache/bundles/a/1.0.0");
    argument.directory = directory;
    spisor_status status = cache->check(cache->context, &argument, &answer, &refusal);
    if (status == SPISOR_OK && answer.verdict != RUNTIME_CACHE_INTACT) {
        status = WRONG_ANSWER;
    }
    status = empty_unless_answered(status, &answer, sizeof answer);
    cache->release_check_answer(cache->context, &answer);
    cache->release_refusal(cache->context, &refusal);
    return status;
}

static spisor_status list_damaged_versions(void) {
    const runtime_cache_definition *cache = runtime_cache_definition_of();
    char cache_place[1100];
    runtime_cache_place_argument argument = SPISOR_INIT(runtime_cache_place_argument);
    runtime_cache_damaged_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    under_base(cache_place, sizeof cache_place, "cache");
    argument.cache = cache_place;
    spisor_status status = cache->damaged(cache->context, &argument, &answer, &refusal);
    if (status == SPISOR_OK && answer.damaged_count != 0) {
        status = WRONG_ANSWER;
    }
    status = empty_unless_answered(status, &answer, sizeof answer);
    cache->release_damaged_answer(cache->context, &answer);
    cache->release_refusal(cache->context, &refusal);
    return status;
}

static spisor_status locate_a_plugin(void) {
    const runtime_cache_definition *cache = runtime_cache_definition_of();
    char cache_place[1100];
    runtime_item_version plugins[1] = {{"a", "1.0.0"}};
    runtime_cache_locate_argument argument = SPISOR_INIT(runtime_cache_locate_argument);
    runtime_cache_locate_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    under_base(cache_place, sizeof cache_place, "cache");
    argument.cache = cache_place;
    argument.plugins = plugins;
    argument.plugin_count = 1;
    spisor_status status = cache->locate(cache->context, &argument, &answer, &refusal);
    if (status == SPISOR_OK && (answer.located_count != 1 || answer.problem_count != 0)) {
        status = WRONG_ANSWER;
    }
    status = empty_unless_answered(status, &answer, sizeof answer);
    cache->release_locate_answer(cache->context, &answer);
    cache->release_refusal(cache->context, &refusal);
    return status;
}

static spisor_status name_the_platform(void) {
    const runtime_cache_definition *cache = runtime_cache_definition_of();
    runtime_cache_platform_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status = cache->platform(cache->context, &answer, &refusal);
    if (status == SPISOR_OK && (answer.platform == NULL || answer.platform[0] == 0)) {
        status = WRONG_ANSWER;
    }
    status = empty_unless_answered(status, &answer, sizeof answer);
    cache->release_platform_answer(cache->context, &answer);
    cache->release_refusal(cache->context, &refusal);
    return status;
}

static void a_bundle_to_deploy(void) {
    char bundle[1300];
    under_base(bundle, sizeof bundle, "bundle");
    write_text(bundle, "plugin.json", "{\"importName\":\"greeter\",\"entry\":\"index.js\"}");
    write_text(bundle, "index.js", "export default {};");
}

static int deployed_nothing(void) {
    return !exists_under_base("deep/plugins/greeter.json") && !exists_under_base("deep/plugins/greeter.js") &&
           !exists_under_base("deep/plugins/greeter_identity.json");
}

/** Whether a deploy that failed left neither its files nor the folders it made for pluginDir. */
static int deployed_nothing_and_made_no_folder(void) {
    return deployed_nothing() && !exists_under_base("deep");
}

static spisor_status deploy_a_bundle(void) {
    const runtime_cache_definition *cache = runtime_cache_definition_of();
    char bundle[1300];
    char plugins[1300];
    runtime_cache_deploy_argument argument = SPISOR_INIT(runtime_cache_deploy_argument);
    runtime_cache_deploy_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    under_base(bundle, sizeof bundle, "bundle");
    under_base(plugins, sizeof plugins, "deep/plugins");
    argument.directory = bundle;
    argument.plugin_directory = plugins;
    argument.id = FAKE_ID;
    argument.name = "greeter";
    spisor_status status = cache->deploy(cache->context, &argument, &answer, &refusal);
    if (status == SPISOR_OK && (deployed_nothing() || answer.import_name == NULL ||
                                strcmp(answer.import_name, "greeter") != 0)) {
        status = WRONG_ANSWER;
    }
    status = empty_unless_answered(status, &answer, sizeof answer);
    cache->release_deploy_answer(cache->context, &answer);
    cache->release_refusal(cache->context, &refusal);
    return status;
}

#define OTHER_IDENTITY "{\"id\":\"git:9000000000000000000000000000000000000009\",\"name\":\"greeter\"}"

/**
 * A bundle to deploy where another plugin, of another root, left its identity under the same name and no code, so the
 * identity's probe alone tells deploy the name is taken.
 */
static void another_plugin_deployed(void) {
    char plugins[1300];
    a_bundle_to_deploy();
    under_base(plugins, sizeof plugins, "deep/plugins");
    write_text(plugins, "greeter_identity.json", OTHER_IDENTITY);
}

/** Whether the other plugin's identity is still there as it was. */
static int kept_the_other_plugin(void) {
    char path[1400];
    size_t length = 0;
    under_base(path, sizeof path, "deep/plugins/greeter_identity.json");
    char *text = (char *)spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    int kept = text != NULL && length == strlen(OTHER_IDENTITY) && memcmp(text, OTHER_IDENTITY, length) == 0;
    spisor_memory_release(text);
    return kept;
}

/**
 * Deploys the fake forge's plugin over another root's plugin of the same name, which deploy refuses, answering OK for that refusal and
 * WRONG_ANSWER for a deploy that went over it; the case checks the other plugin is kept once failures are off.
 */
static spisor_status deploy_over_another_plugin(void) {
    const runtime_cache_definition *cache = runtime_cache_definition_of();
    char bundle[1300];
    char plugins[1300];
    runtime_cache_deploy_argument argument = SPISOR_INIT(runtime_cache_deploy_argument);
    runtime_cache_deploy_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    under_base(bundle, sizeof bundle, "bundle");
    under_base(plugins, sizeof plugins, "deep/plugins");
    argument.directory = bundle;
    argument.plugin_directory = plugins;
    argument.id = FAKE_ID;
    argument.name = "greeter";
    spisor_status status = cache->deploy(cache->context, &argument, &answer, &refusal);
    if (status == SPISOR_REFUSED) {
        status = SPISOR_OK;
    } else if (status == SPISOR_OK) {
        status = WRONG_ANSWER;
    }
    status = empty_unless_answered(status, &answer, sizeof answer);
    cache->release_deploy_answer(cache->context, &answer);
    cache->release_refusal(cache->context, &refusal);
    return status;
}

static void a_file_to_install(void) {
    write_text(place.base, "source.txt", "hello");
}

static int installed_no_marker(void) {
    return !exists_under_base("cache/bundles/b/1.0.0/.stored.json");
}

static spisor_status install_a_version(void) {
    const runtime_cache_definition *cache = runtime_cache_definition_of();
    char cache_place[1100];
    runtime_cache_install_argument argument = SPISOR_INIT(runtime_cache_install_argument);
    runtime_cache_install_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    under_base(cache_place, sizeof cache_place, "cache");
    argument.cache = cache_place;
    argument.id = "b";
    argument.item = &install_item.root;
    argument.version = "1.0.0";
    argument.platform = "linux-x64";
    spisor_status status = cache->install(cache->context, &argument, &answer, &refusal);
    if (status == SPISOR_OK && (installed_no_marker() || answer.fetched_count != 1)) {
        status = WRONG_ANSWER;
    }
    status = empty_unless_answered(status, &answer, sizeof answer);
    cache->release_install_answer(cache->context, &answer);
    cache->release_refusal(cache->context, &refusal);
    return status;
}

/** Installs an item whose one file serves fewer bytes than the catalog says: OK when that is refused. */
static spisor_status install_a_short_file(void) {
    const runtime_cache_definition *cache = runtime_cache_definition_of();
    char cache_place[1100];
    runtime_cache_install_argument argument = SPISOR_INIT(runtime_cache_install_argument);
    runtime_cache_install_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    under_base(cache_place, sizeof cache_place, "cache");
    argument.cache = cache_place;
    argument.id = "b";
    argument.item = &short_item.root;
    argument.version = "1.0.0";
    argument.platform = "linux-x64";
    spisor_status status = cache->install(cache->context, &argument, &answer, &refusal);
    status = empty_unless_answered(status, &answer, sizeof answer);
    cache->release_install_answer(cache->context, &answer);
    cache->release_refusal(cache->context, &refusal);
    return status == SPISOR_REFUSED ? SPISOR_OK : status == SPISOR_OK ? WRONG_ANSWER : status;
}

static int stored_no_short_file(void) {
    return !exists_under_base("cache/bundles/b/1.0.0/p.js");
}

static int holds_one_item(const spisor_value *catalog) {
    const spisor_value *items = spisor_value_member(catalog, "items", 5);
    return items != NULL && items->count == 1;
}

static spisor_status read_a_catalog(void) {
    const runtime_catalog_definition *catalog = runtime_catalog_definition_of();
    runtime_catalog_read_argument argument = SPISOR_INIT(runtime_catalog_read_argument);
    runtime_catalog_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.text = CATALOG_INDEX;
    argument.origin = "https://catalog.test/index.json";
    spisor_status status = catalog->read(catalog->context, &argument, &answer, &refusal);
    if (status == SPISOR_OK && !holds_one_item(answer.catalog)) {
        status = WRONG_ANSWER;
    }
    status = empty_unless_answered(status, &answer, sizeof answer);
    catalog->release_answer(catalog->context, &answer);
    catalog->release_refusal(catalog->context, &refusal);
    return status;
}

static spisor_status list_catalog_sources(void) {
    const runtime_catalog_definition *catalog = runtime_catalog_definition_of();
    runtime_catalog_sources_argument argument = SPISOR_INIT(runtime_catalog_sources_argument);
    runtime_catalog_sources_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.settings = &catalog_settings.root;
    spisor_status status = catalog->sources(catalog->context, &argument, &answer, &refusal);
    if (status == SPISOR_OK && (answer.source_count != 2 || answer.skipped_count != 1)) {
        status = WRONG_ANSWER;
    }
    status = empty_unless_answered(status, &answer, sizeof answer);
    catalog->release_sources_answer(catalog->context, &answer);
    catalog->release_refusal(catalog->context, &refusal);
    return status;
}

static char catalog_state_place[1400];

/** The local index, and where its check keeps state, found here so a run's own check never allocates. */
static void a_local_index(void) {
    char index[1300];
    char cache_place[1100];
    write_text(place.base, "index.json", CATALOG_INDEX);
    under_base(index, sizeof index, "index.json");
    under_base(cache_place, sizeof cache_place, "cache");
    char *location = runtime_catalog_resolve_path(index);
    char *state = location == NULL ? NULL : runtime_catalog_state_path(cache_place, location);
    CHECK(state != NULL);
    snprintf(catalog_state_place, sizeof catalog_state_place, "%s", state == NULL ? "" : state);
    spisor_memory_release(state);
    spisor_memory_release(location);
}

static void local_index_source(runtime_catalog_source *source, char *path, size_t capacity) {
    under_base(path, capacity, "index.json");
    source->kind = RUNTIME_CATALOG_LOCAL;
    source->location = path;
}

static int kept_no_catalog_state(void) {
    return !exists_at(catalog_state_place);
}

static spisor_status check_a_catalog(void) {
    const runtime_catalog_definition *catalog = runtime_catalog_definition_of();
    char index[1300];
    char cache_place[1100];
    runtime_catalog_source source;
    runtime_catalog_check_argument argument = SPISOR_INIT(runtime_catalog_check_argument);
    runtime_catalog_check_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    local_index_source(&source, index, sizeof index);
    under_base(cache_place, sizeof cache_place, "cache");
    argument.source = &source;
    argument.cache = cache_place;
    argument.now = "2026-11-03T08:00:00.000Z";
    argument.interval_hours = 24;
    spisor_status status = catalog->check(catalog->context, &argument, &answer, &refusal);
    if (status == SPISOR_OK && (answer.kind != RUNTIME_CATALOG_CHANGED || !holds_one_item(answer.catalog) ||
                                kept_no_catalog_state())) {
        status = WRONG_ANSWER;
    }
    status = empty_unless_answered(status, &answer, sizeof answer);
    catalog->release_check_answer(catalog->context, &answer);
    catalog->release_refusal(catalog->context, &refusal);
    return status;
}

/** A local index that was deleted after a check, which leaves what the check kept. */
static void a_gone_local_index(void) {
    char index[1300];
    a_local_index();
    CHECK(check_a_catalog() == SPISOR_OK);
    under_base(index, sizeof index, "index.json");
    CHECK(runtime_remove_file_entry(index) == RUNTIME_ENTRY_DONE);
}

#define REMOTE_ORIGIN "https://catalog.test"
#define REMOTE_INDEX_URL REMOTE_ORIGIN "/index.json"

static char remote_redirect[4200];

/** A remote index whose requests the catalog redirects to the local index, and where its check keeps state. */
static void a_remote_shaped_index(void) {
    char cache_place[1100];
    write_text(place.base, "index.json", CATALOG_INDEX);
    under_base(cache_place, sizeof cache_place, "cache");
    file_url_of(place.base, remote_redirect, sizeof remote_redirect);
    runtime_catalog_redirect_requests(REMOTE_ORIGIN, remote_redirect);
    char *state = runtime_catalog_state_path(cache_place, REMOTE_INDEX_URL);
    CHECK(state != NULL);
    snprintf(catalog_state_place, sizeof catalog_state_place, "%s", state == NULL ? "" : state);
    spisor_memory_release(state);
}

/** Whether a check left nothing where it keeps state, neither the state nor its download. */
static int kept_nothing_beside_catalog_state(void) {
    char folder[1400];
    snprintf(folder, sizeof folder, "%s", catalog_state_place);
    char *separator = strrchr(folder, '/');
    char *backslash = strrchr(folder, '\\');
    if (backslash != NULL && (separator == NULL || backslash > separator)) {
        separator = backslash;
    }
    if (separator != NULL) {
        *separator = '\0';
    }
    return holds_no_file(folder);
}

static spisor_status check_a_remote_shaped_catalog(void) {
    const runtime_catalog_definition *catalog = runtime_catalog_definition_of();
    char cache_place[1100];
    runtime_catalog_source source;
    runtime_catalog_check_argument argument = SPISOR_INIT(runtime_catalog_check_argument);
    runtime_catalog_check_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    memset(&source, 0, sizeof source);
    source.kind = RUNTIME_CATALOG_HTTPS;
    source.location = REMOTE_INDEX_URL;
    under_base(cache_place, sizeof cache_place, "cache");
    argument.source = &source;
    argument.cache = cache_place;
    argument.now = "2026-11-03T08:00:00.000Z";
    argument.interval_hours = 24;
    spisor_status status = catalog->check(catalog->context, &argument, &answer, &refusal);
    if (status == SPISOR_OK && (answer.kind != RUNTIME_CATALOG_CHANGED || !holds_one_item(answer.catalog))) {
        status = WRONG_ANSWER;
    }
    status = empty_unless_answered(status, &answer, sizeof answer);
    catalog->release_check_answer(catalog->context, &answer);
    catalog->release_refusal(catalog->context, &refusal);
    return status;
}

static spisor_status read_the_current_catalog(void) {
    const runtime_catalog_definition *catalog = runtime_catalog_definition_of();
    char index[1300];
    char cache_place[1100];
    runtime_catalog_source source;
    runtime_catalog_current_argument argument = SPISOR_INIT(runtime_catalog_current_argument);
    runtime_catalog_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    local_index_source(&source, index, sizeof index);
    under_base(cache_place, sizeof cache_place, "cache");
    argument.sources = &source;
    argument.source_count = 1;
    argument.cache = cache_place;
    spisor_status status = catalog->current(catalog->context, &argument, &answer, &refusal);
    if (status == SPISOR_OK && !holds_one_item(answer.catalog)) {
        status = WRONG_ANSWER;
    }
    status = empty_unless_answered(status, &answer, sizeof answer);
    catalog->release_answer(catalog->context, &answer);
    catalog->release_refusal(catalog->context, &refusal);
    return status;
}

static spisor_status resolve_versions(void) {
    const runtime_catalog_definition *catalog = runtime_catalog_definition_of();
    const char *versions[1] = {"1.0.0"};
    runtime_catalog_enabled enabled[1] = {{"a", NULL}};
    runtime_catalog_installed installed[1] = {{"a", versions, 1}};
    runtime_catalog_resolve_argument argument = SPISOR_INIT(runtime_catalog_resolve_argument);
    runtime_catalog_resolve_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.catalog = &catalog_index.root;
    argument.enabled = enabled;
    argument.enabled_count = 1;
    argument.installed = installed;
    argument.installed_count = 1;
    argument.kind = RUNTIME_CATALOG_PLUGIN;
    spisor_status status = catalog->resolve(catalog->context, &argument, &answer, &refusal);
    if (status == SPISOR_OK && (answer.run_count != 1 || answer.fetch_count != 0)) {
        status = WRONG_ANSWER;
    }
    status = empty_unless_answered(status, &answer, sizeof answer);
    catalog->release_resolve_answer(catalog->context, &answer);
    catalog->release_refusal(catalog->context, &refusal);
    return status;
}

static void every_checked_failure(const char *label, operation run, void (*prepare)(void), untouched left_alone) {
    failure_case each = {label, run, prepare, left_alone, NULL, 1};
    every_failure_of(&each);
}

static void every_cache_and_catalog_operation(void) {
    every_checked_failure("cache's sweep", sweep_the_cache, three_versions_one_referenced,
                          kept_the_referenced_and_the_newest);
    every_checked_failure("cache's check", check_a_version, NULL, NULL);
    every_checked_failure("cache's damaged", list_damaged_versions, NULL, NULL);
    every_checked_failure("cache's locate", locate_a_plugin, NULL, NULL);
    every_checked_failure("cache's platform", name_the_platform, NULL, NULL);
    every_checked_failure("cache's deploy", deploy_a_bundle, a_bundle_to_deploy, deployed_nothing_and_made_no_folder);
    every_checked_failure("cache's deploy over another plugin", deploy_over_another_plugin, another_plugin_deployed,
                          kept_the_other_plugin);
    every_checked_failure("cache's install", install_a_version, a_file_to_install, installed_no_marker);
    every_checked_failure("cache's install of the wrong length", install_a_short_file, a_file_to_install,
                          stored_no_short_file);
    every_checked_failure("catalog's read", read_a_catalog, NULL, NULL);
    every_checked_failure("catalog's sources", list_catalog_sources, NULL, NULL);
    every_checked_failure("catalog's check", check_a_catalog, a_local_index, kept_no_catalog_state);
    every_checked_failure("catalog's check of a remote-shaped index", check_a_remote_shaped_catalog,
                          a_remote_shaped_index, kept_nothing_beside_catalog_state);
    runtime_catalog_redirect_requests(NULL, NULL);
    every_checked_failure("catalog's current", read_the_current_catalog, a_local_index, NULL);
    every_checked_failure("catalog's current of a gone index", read_the_current_catalog, a_gone_local_index, NULL);
    every_checked_failure("catalog's resolve", resolve_versions, NULL, NULL);
}

#define PLUGIN_MANIFEST "{\"importName\":\"greeter\",\"version\":\"1.0.0\",\"entry\":\"dist/index.js\"}"
#define PLUGIN_ENTRY "export default {};"
#define RELEASE_INDEX                                                                                              \
    "{\"kind\":\"plugin\",\"language\":\"typescript\",\"latest\":\"1.0.0\",\"versions\":{\"1.0.0\":{\"commit\":\"" \
    FAKE_TIP_MARK "\",\"files\":{"                                                                                 \
    "\"plugin.json\":{\"url\":\"plugin.json\",\"sha256\":"                                                         \
    "\"fbcac8308f798e7dd686fc1abbef9cc677d2af614a4c689ed0596477c49fd96b\",\"size\":66},"                         \
    "\"dist/index.js\":{\"url\":\"index.js\",\"sha256\":"                                                          \
    "\"9f085b1079ab38f776bbb3930dfd067a838ca3e0483aff8625f88837e8ed964c\",\"size\":18}}}}}"

static void a_release_to_install(void) {
    char release[1300];
    under_base(release, sizeof release, "release");
    write_text(release, "plugin.json", PLUGIN_MANIFEST);
    write_text(release, "index.js", PLUGIN_ENTRY);
    write_text(release, "weivel-index.json", RELEASE_INDEX);
}

static int installed_by_id(void) {
    return exists_under_base("plugins/greeter.json") && exists_under_base("plugins/greeter_identity.json");
}

static spisor_status install_by_id(void) {
    const runtime_install_definition *install = runtime_install_definition_of();
    char cache_place[1100];
    char plugins[1100];
    runtime_install_by_id_argument argument = SPISOR_INIT(runtime_install_by_id_argument);
    runtime_install_by_id_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    under_base(cache_place, sizeof cache_place, "cache");
    under_base(plugins, sizeof plugins, "plugins");
    static const char *const at[1] = {"forge:5"};
    argument.id = FAKE_ID;
    argument.at = at;
    argument.at_count = 1;
    argument.cache = cache_place;
    argument.plugin_directory = plugins;
    spisor_status status = install->by_id(install->context, &argument, &answer, &refusal);
    if (status == SPISOR_OK && (!installed_by_id() || answer.version == NULL || strcmp(answer.version, "1.0.0") != 0)) {
        status = WRONG_ANSWER;
    }
    status = empty_unless_answered(status, &answer, sizeof answer);
    install->release_by_id_answer(install->context, &answer);
    install->release_refusal(install->context, &refusal);
    return status;
}

/** Gives the fake forge's repos a latest release offering RELEASE_INDEX at its file under the base. */
static void release_the_forge_repos(void) {
    static char url[4200];
    char index[1300];
    under_base(index, sizeof index, "release/weivel-index.json");
    file_url_of(index, url, sizeof url);
    fake_forge_release_everything(RELEASE_INDEX, url);
    fake_forge_reset();
    const char *forge_file = fake_forge_file("greeter", FAKE_HOME("alpha") "," FAKE_HOME("bee"));
    fake_forge_add(5, "alpha", "greeter", forge_file);
    fake_forge_add(6, "bee", "greeter", forge_file);
}

/**
 * A catalog listing the plugin p, written in the fixture language, and that language's native host item, the one file
 * of each source.txt, and the file itself.
 */
static void a_catalog_with_one_plugin(void) {
    char bundles[1300];
    char source[1300];
    char url[4200];
    char text[18400];
    a_file_to_install();
    snprintf(bundles, sizeof bundles, "%s/bundles", place.state);
    under_base(source, sizeof source, "source.txt");
    file_url_of(source, url, sizeof url);
    snprintf(text, sizeof text,
             "{\"format\":2,\"items\":{\"p\":{\"kind\":\"plugin\",\"language\":\"fixture-one\",\"latest\":\"1.0.0\",\"versions\":{\"1.0.0\":{"
             "\"files\":{\"p.js\":{\"url\":\"%s\",\"sha256\":\"" HELLO_SHA256 "\",\"size\":5}}}}},"
             "\"fixture-one-host\":{\"kind\":\"language-host\",\"language\":\"fixture-one\",\"runtime\":\"native\","
             "\"latest\":\"1.0.0\",\"versions\":{\"1.0.0\":{\"libraryForm\":1,\"files\":{\"program\":{\"url\":\"%s\",\"sha256\":\"" HELLO_SHA256 "\","
             "\"size\":5}}}}},"
             "\"spisor-host\":{\"kind\":\"host\",\"runtime\":\"native\",\"latest\":\"1.0.0\",\"versions\":{\"1.0.0\":{\"files\":{"
             "\"host.json\":{\"url\":\"%s\",\"sha256\":\"" HELLO_SHA256 "\",\"size\":5}}}}},"
             "\"runtime\":{\"kind\":\"library\",\"latest\":\"1.0.0\",\"versions\":{\"1.0.0\":{\"libraryForm\":1,\"platforms\":{\"linux-x64\":{\"files\":{"
             "\"library.bin\":{\"url\":\"%s\",\"sha256\":\"" HELLO_SHA256 "\",\"size\":5}}}}}}}}}",
             url, url, url, url);
    write_text(place.base, "index.json", text);
    write_text(bundles, "spisor-host.json", "{\"run\":{\"old\":\"0.1.0\"},\"next\":{}}\n");
}

/** Whether a set is in use that keeps nothing unfinished, which the install writes last. */
static int finished_the_set(void) {
    char cache_place[1100];
    under_base(cache_place, sizeof cache_place, "cache");
    cJSON *set = recorded_set(cache_place);
    int finished = cJSON_HasObjectItem(set, "host") && !cJSON_HasObjectItem(set, "unfinished");
    cJSON_Delete(set);
    return finished;
}

static int is_only_text(const char *const *texts, size_t count, const char *expected) {
    return count == 1 && strcmp(texts[0], expected) == 0;
}

/** Whether the run record no longer names the old version, read with the failing allocations suspended. */
static int replaced_the_old_run(void) {
    char path[1400];
    size_t length = 0;
    snprintf(path, sizeof path, "%s/bundles/spisor-host.json", place.state);
    spisor_memory_suspend_failures(1);
    uint8_t *bytes = spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    spisor_memory_suspend_failures(0);
    int replaced = bytes != NULL && strstr((const char *)bytes, "\"old\"") == NULL;
    spisor_memory_release(bytes);
    return replaced;
}

/**
 * Whether spisor-host, the runtime, p and its language's host installed and p was enabled, forebay-library being
 * unavailable from a catalog that does not list it.
 */
static int installed_the_plugin(const runtime_install_ecosystem_answer *answer) {
    return answer->installed_count == 4 && strcmp(answer->installed[2].id, "p") == 0 &&
           strcmp(answer->installed[3].id, "fixture-one-host") == 0 &&
           is_only_text(answer->enabled, answer->enabled_count, "p") && answer->unavailable_count == 1 &&
           answer->application_count == 0 && answer->javascript == NULL && replaced_the_old_run();
}

static spisor_status install_the_ecosystem(void) {
    const runtime_install_definition *install = runtime_install_definition_of();
    static const char *const defaults[1] = {"p"};
    char cache_place[1100];
    char index[1300];
    runtime_catalog_source source;
    runtime_install_ecosystem_argument argument = SPISOR_INIT(runtime_install_ecosystem_argument);
    runtime_install_ecosystem_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    local_index_source(&source, index, sizeof index);
    under_base(cache_place, sizeof cache_place, "cache");
    argument.sources = &source;
    argument.source_count = 1;
    argument.portable = place.portable;
    argument.state = place.state;
    argument.cache = cache_place;
    argument.defaults = defaults;
    argument.default_count = 1;
    argument.platform = "linux-x64";
    spisor_status status = install->ecosystem(install->context, &argument, &answer, &refusal);
    if (status == SPISOR_OK && !installed_the_plugin(&answer)) {
        status = WRONG_ANSWER;
    }
    status = empty_unless_answered(status, &answer, sizeof answer);
    install->release_ecosystem_answer(install->context, &answer);
    install->release_refusal(install->context, &refusal);
    return status;
}

static void every_install_operation(void) {
    release_the_forge_repos();
    download_allow_plain_http(1);
    failure_case by_id = {"install's by_id", install_by_id, a_release_to_install, NULL, installed_by_id, 0};
    every_failure_of(&by_id);
    download_allow_plain_http(0);
    failure_case ecosystem = {"install's ecosystem", install_the_ecosystem, a_catalog_with_one_plugin, NULL,
                              finished_the_set, 1};
    every_failure_of(&ecosystem);
}

static void build_cache_and_catalog_values(void) {
    char source[1300];
    char url[4200];
    char text[5000];
    under_base(source, sizeof source, "source.txt");
    file_url_of(source, url, sizeof url);
    snprintf(text, sizeof text,
             "{\"kind\":\"plugin\",\"language\":\"typescript\",\"latest\":\"1.0.0\",\"versions\":{\"1.0.0\":{\"files\":{\"p.js\":{\"url\":\"%s\","
             "\"sha256\":\"" HELLO_SHA256 "\",\"size\":5}}}}}",
             url);
    CHECK(value_of_text(text, &install_item));
    snprintf(text, sizeof text,
             "{\"kind\":\"plugin\",\"language\":\"typescript\",\"latest\":\"1.0.0\",\"versions\":{\"1.0.0\":{\"files\":{\"p.js\":{\"url\":\"%s\","
             "\"sha256\":\"" HELLO_SHA256 "\",\"size\":6}}}}}",
             url);
    CHECK(value_of_text(text, &short_item));
    CHECK(value_of_text(CATALOG_INDEX, &catalog_index));
    CHECK(value_of_text("{\"catalog\":{\"sources\":[{\"kind\":\"local\",\"path\":\"/x.json\"},"
                        "{\"kind\":\"https\",\"url\":\"https://e.test/c.json\"},{\"kind\":\"nope\"}]}}",
                        &catalog_settings));
}

static void release_cache_and_catalog_values(void) {
    spisor_value_release(&install_item);
    spisor_value_release(&short_item);
    spisor_value_release(&catalog_index);
    spisor_value_release(&catalog_settings);
}

/** The check must see a profile line nothing records, or it passes whatever a command leaves in a profile. */
static void an_unrecorded_profile_line_is_seen(void) {
    char line[1400];
    fresh_files();
    snprintf(line, sizeof line, "export PATH=\"%s/bin:$PATH\"\n", place.command_state);
    write_text(place.entries, ".profile", line);
    CHECK(!every_change_is_recorded());
}

static void every_command(void) {
    an_unrecorded_profile_line_is_seen();
    every_failure_answers_out_of_memory("commands' remove", delete_a_command, deleted_nothing);
    every_command_failure("commands' request", request_a_command, NULL);
    every_command_failure("commands' add", add_a_command, NULL);
    every_command_failure("commands' rename", rename_a_command, renamed_to_dd);
    every_command_failure("commands' rename onto a held name", rename_onto_a_held_name, NULL);
}

/**
 * With the argument `commands` runs only the commands service, with `cache` only the cache and catalog services, and
 * with `install` only install's by_id and ecosystem, whose cases take most of the time, each as a test of its own. Any
 * other first argument runs the remaining services; a second narrows the cases to labels holding it, and a third and
 * fourth to the failures from first to last.
 */
int main(int argc, char **argv) {
    spisor_json_use_library_allocator();
    snprintf(place.base, sizeof place.base, RUNTIME_SCRATCH_PATH "/out-of-memory-%d", (int)CURRENT_PROCESS_ID);
    snprintf(place.home, sizeof place.home, "%s/home", place.base);
    snprintf(place.portable, sizeof place.portable, "%s/portable", place.base);
    snprintf(place.secrets_file, sizeof place.secrets_file, "%s/state/secrets.json", place.base);
    snprintf(place.config_directory, sizeof place.config_directory, "%s/config", place.home);
    snprintf(place.programs, sizeof place.programs, "%s/programs", place.base);
    snprintf(place.state, sizeof place.state, "%s/state", place.base);
    snprintf(place.command_state, sizeof place.command_state, "%s/command-state", place.base);
    snprintf(place.entries, sizeof place.entries, "%s/path-entries", place.base);
    CHECK(value_of_text("{\"cache\":\"c\"}", &names));
    CHECK(value_of_text("{\"defaults\":{\"a\":{\"d\":[1,\"two\"]}}}", &config));
    CHECK(value_of_text("[{\"kind\":\"network\",\"mode\":\"connect\",\"target\":\"setting:endpoints\"}]", &noted_access));
    CHECK(value_of_text("[\"" NOTED_URL "\"]", &noted_value));
    CHECK(value_of_text("{\"x\":[true,null,3]}", &value));
    fake_forge_install();
    const char *forge_file = fake_forge_file("greeter", FAKE_HOME("alpha") "," FAKE_HOME("bee"));
    fake_forge_add(5, "alpha", "greeter", forge_file);
    fake_forge_add(6, "bee", "greeter", forge_file);
    CHECK(value_of_text("[{\"id\":\"b\",\"label\":\"x\"},{\"id\":\"a\",\"n\":[1,2]}]", &plugin_rows));
    CHECK(value_of_text("{\"claude-host\":{\"kind\":\"host\",\"application\":{\"id\":\"claude\",\"label\":\"C\","
                        "\"binary\":\"probe\"}},\"opencode-host\":{\"kind\":\"host\",\"application\":{\"id\":"
                        "\"opencode\",\"binary\":\"absent\"}}}",
                        &catalog_items));
    CHECK(value_of_text("{\"format\":2,\"items\":{\"a\":{\"kind\":\"plugin\",\"language\":\"typescript\"},\"b\":{\"kind\":\"host\"}}}",
                        &whole_catalog));
    CHECK(value_of_text("{\"npm\":\"@vendor/tool\"}", &manifest_packages));
    build_cache_and_catalog_values();
    only_label = argc > 2 ? argv[2] : "";
    first_attempt = argc > 3 ? strtoull(argv[3], NULL, 10) : 1;
    last_attempt = argc > 4 ? strtoull(argv[4], NULL, 10) : 0;
    if (first_attempt == 0) {
        first_attempt = 1;
    }
    if (argc > 1 && strcmp(argv[1], "commands") == 0) {
        every_command();
    } else if (argc > 1 && strcmp(argv[1], "install") == 0) {
        every_install_operation();
    } else if (argc > 1 && strcmp(argv[1], "cache") == 0) {
        every_cache_and_catalog_operation();
    } else {
        every_service_but_commands();
    }
    spisor_value_release(&names);
    spisor_value_release(&config);
    spisor_value_release(&noted_access);
    spisor_value_release(&noted_value);
    spisor_value_release(&value);
    spisor_value_release(&plugin_rows);
    spisor_value_release(&catalog_items);
    spisor_value_release(&whole_catalog);
    spisor_value_release(&manifest_packages);
    release_cache_and_catalog_values();
    CHECK(runtime_remove_tree(place.base) == SPISOR_OK);
    return check_summary("out_of_memory_test");
}
