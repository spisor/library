#include "install_fixture.h"
#include "recorded_hints.h"
#include "active_set.h"
#include "boot.h"

#include <math.h>
#include <stdint.h>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

#include "allocation.h"
#include "allocation_failure.h"
#include "cache_marker.h"
#include "text_builder.h"
#include "child_process.h"
#include "known_process.h"
#include "definition_fixture.h"
#include "directory_tree.h"
#include "hosts.h"
#include "hosts_call.h"
#include "install_hooks.h"
#include "spisor/json_allocation.h"
#include "file_times.h"
#include "thread.h"
#include "platform_key.h"
#include "process_run.h"
#include "runtime/boot.h"
#include "runtime/changes.h"
#include "runtime/install.h"
#include "runtime/loader.h"
#include "runtime/processes.h"
#include "runtime/updates.h"
#include "sha256_file.h"
#include "timestamp_text.h"
#include "tree_snapshot.h"
#include "pause.h"
#include "hooks.h"

#define ENTRY_LOADER "entry-loader"
#define CLAUDE_LOADER "claude-loader"
#define BINARY "claude-binary"
#define UNREACHABLE_VERSION "99.0.0"
#define UNREACHABLE_SHA256 "0000000000000000000000000000000000000000000000000000000000000000"
#define WRONG_RUN ((spisor_status)99)
#define CARRIED_STARTER "y"
#if defined(_WIN32)
#define PLACED_STARTER "boot/spisor-boot.exe"
#else
#define PLACED_STARTER "boot/spisor-boot"
#endif

/**
 * One install operation to fail allocation by allocation. `prepare` builds its base afresh with no failure, `run`
 * calls it, and `untouched`, when given, names what no answer may have done.
 */
typedef struct operation_case {
    const char *label;
    void (*prepare)(void);
    spisor_status (*run)(void);
    int (*untouched)(void);
} operation_case;

/** What a clean run answered and left, which an answer under failure other than OUT_OF_MEMORY must equal. */
typedef struct clean_run {
    spisor_status status;
    char refusal[600];
    char *snapshot;
    size_t snapshot_length;
    uint64_t allocations;
} clean_run;

static const runtime_install_definition *install;
static install_base base;
static spisor_value_tree application = SPISOR_INIT(spisor_value_tree);
static char *path_directory = NULL;
static char refusal_detail[600];
static spisor_value_tree updates_settings = SPISOR_INIT(spisor_value_tree);
static spisor_status last_status;
static const char *snapshot_left_out = NULL;
static char *tree_before_entry = NULL;
static size_t tree_before_entry_length = 0;
static const char *clean_tree = NULL;
static size_t clean_tree_length = 0;

static char *base_snapshot(size_t *length);

static void keep_refusal(spisor_refusal *refusal) {
    snprintf(refusal_detail, sizeof refusal_detail, "%s", refusal->detail == NULL ? "" : refusal->detail);
    install->release_refusal(install->context, refusal);
}

static void finish(void) {
    spisor_value_release(&application);
    spisor_value_release(&updates_settings);
    snapshot_left_out = NULL;
    spisor_memory_release(tree_before_entry);
    tree_before_entry = NULL;
    spisor_memory_release(path_directory);
    path_directory = NULL;
    finish_install_base(&base);
}

static char *place_binary(const char *directory) {
#if defined(_WIN32)
    write_in(directory, BINARY ".cmd", "@echo off\r\n");
#else
    char *path = runtime_joined(directory, BINARY);
    write_file(path, "#!/bin/sh\n");
    CHECK(chmod(path, 0755) == 0);
    spisor_memory_release(path);
#endif
    return spisor_copy_text(directory);
}

static cJSON *loader_identity(const char *home) {
    cJSON *identity = cJSON_CreateObject();
    cJSON_AddStringToObject(identity, "id", ENTRY_LOADER);
    cJSON_AddStringToObject(identity, "version", "1.0.0");
    cJSON_AddStringToObject(identity, "home", home);
    cJSON_AddStringToObject(cJSON_AddObjectToObject(identity, "application"), "id", "sample");
    cJSON_AddFalseToObject(identity, "requiresCommand");
    cJSON_AddArrayToObject(identity, "commands");
    return identity;
}

static cJSON *catalog_provenance(void) {
    cJSON *provenance = cJSON_CreateObject();
    cJSON_AddStringToObject(provenance, "method", "catalog");
    cJSON_AddStringToObject(provenance, "version", "1.0.0");
    cJSON_AddStringToObject(provenance, "location", base.cache);
    cJSON_AddStringToObject(provenance, "os", "linux");
    cJSON_AddStringToObject(provenance, "architecture", "x64");
    cJSON_AddStringToObject(provenance, "installedAt", "2026-11-03T00:00:00.000Z");
    return provenance;
}

/** The entry loader registered with its home, as install registers it before writing its entry. */
static void register_entry_loader(void) {
    char *home = runtime_joined(base.user, "homes/sample");
    cJSON *argument = cJSON_CreateObject();
    cJSON_AddItemToObject(argument, "places", places_of(&base));
    cJSON_AddItemToObject(argument, "identity", loader_identity(home));
    cJSON_AddItemToObject(argument, "provenance", catalog_provenance());
    cJSON_AddItemToObject(argument, "environment", environment_of(&base));
    catalog_answer answer = hosts_call(HOSTS_REGISTER, argument);
    CHECK(answer.status == SPISOR_OK);
    cJSON_Delete(answer.tree);
    spisor_memory_release(home);
}

static void declare_hook_entry(void) {
    cJSON *declared = application_with_hook_entry("sample", "sample-binary", "{}");
    char *text = cJSON_PrintUnformatted(declared);
    CHECK(value_of_text(text, &application));
    cJSON_free(text);
    cJSON_Delete(declared);
}

static char run_path[1200];

/** Joins the path a run passes before any allocation is failed, since the run itself must allocate only in the call. */
static void keep_run_path(const char *directory, const char *rest) {
    char *path = runtime_joined(directory, rest);
    snprintf(run_path, sizeof run_path, "%s", path);
    spisor_memory_release(path);
}

/** A registered loader whose application declares the hook entry, a settings member among its changes. */
static void prepare_entry(void) {
    start_install_base(&base, "operations", "entry");
    keep_run_path(base.user, "homes/sample");
    char *homes = runtime_joined(base.user, "homes");
    CHECK(spisor_make_directories(homes) == SPISOR_OK);
    spisor_memory_release(homes);
    register_entry_loader();
    declare_hook_entry();
    tree_before_entry = base_snapshot(&tree_before_entry_length);
}

/** As prepare_entry with the home's parent missing, so the disk refuses the home after the entry recorded changes. */
static void prepare_refused_entry(void) {
    start_install_base(&base, "operations", "entry-refused");
    keep_run_path(base.user, "homes/sample");
    register_entry_loader();
    declare_hook_entry();
    tree_before_entry = base_snapshot(&tree_before_entry_length);
}

static spisor_status run_entry(void) {
    runtime_install_entry_argument argument = SPISOR_INIT(runtime_install_entry_argument);
    runtime_install_entry_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.state = base.state;
    argument.cache = base.cache;
    argument.loader = ENTRY_LOADER;
    argument.home = run_path;
    argument.application = &application.root;
    argument.language = "typescript";
    last_status = install->entry(install->context, &argument, &answer, &refusal);
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    install->release_entry_answer(install->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

/** The loader's entry written with a command, which the entry declared from now on no longer holds. */
static void prepare_shrunk_entry(void) {
    prepare_entry();
    cJSON *before = application_with_hook_entry("sample", "sample-binary", "{}");
    cJSON *entry = cJSON_GetObjectItemCaseSensitive(before, "entry");
    cJSON_AddItemToArray(cJSON_GetObjectItemCaseSensitive(entry, "directories"),
                         cJSON_CreateString("{{entryRoot}}/commands"));
    cJSON_AddItemToArray(cJSON_GetObjectItemCaseSensitive(entry, "files"),
                         parsed("{\"path\": \"{{entryRoot}}/commands/show.md\", \"text\": \"Show it\"}"));
    char *text = cJSON_PrintUnformatted(before);
    spisor_value_release(&application);
    CHECK(value_of_text(text, &application));
    cJSON_free(text);
    cJSON_Delete(before);
    CHECK(run_entry() == SPISOR_OK);
    CHECK(exists_in(base.state, "entries/" ENTRY_LOADER "/commands/show.md"));
    spisor_value_release(&application);
    declare_hook_entry();
}

static int is_tree(const char *tree, size_t length, const char *expected, size_t expected_length) {
    return tree != NULL && expected != NULL && length == expected_length && memcmp(tree, expected, length) == 0;
}

/**
 * Whether an entry that did not answer OK left every byte under the base as it found them, or, failing only once the
 * entry stood written, as a clean run leaves them.
 */
static int entry_left_nothing_unless_written(void) {
    if (last_status == SPISOR_OK) {
        return 1;
    }
    size_t length = 0;
    char *tree = base_snapshot(&length);
    int kept = is_tree(tree, length, tree_before_entry, tree_before_entry_length) ||
               is_tree(tree, length, clean_tree, clean_tree_length);
    spisor_memory_release(tree);
    if (!kept) {
        fprintf(stderr, "entry: an answer of %d left something it wrote\n", (int)last_status);
    }
    return kept;
}

/** Whether the next entry written finishes what one that did not answer OK left, so nothing stays for good. */
static int next_entry_leaves_what_a_clean_run_does(void) {
    if (last_status == SPISOR_OK) {
        return 1;
    }
    spisor_status stopped = last_status;
    spisor_status next = run_entry();
    size_t length = 0;
    char *tree = base_snapshot(&length);
    int finished = next == SPISOR_OK && is_tree(tree, length, clean_tree, clean_tree_length);
    spisor_memory_release(tree);
    if (!finished) {
        fprintf(stderr, "entry shrunk: the entry after an answer of %d answered %d and left another tree\n", (int)stopped,
                (int)next);
    }
    return finished;
}

/** The catalog's claude loader installed through the ecosystem, claude found on PATH or installed through fake. */
static void install_claude(const char *packages_json, const char *choices_json) {
    list_foundation(&base);
    list_loader(&base, CLAUDE_LOADER, "1.0.0", application_json("claude", BINARY, packages_json), "[]", 0, "[]");
    write_catalog(&base);
    char *homes = runtime_joined(base.user, "homes/claude");
    CHECK(spisor_make_directories(homes) == SPISOR_OK);
    spisor_memory_release(homes);
    char extra[256];
    snprintf(extra, sizeof extra, "{\"choices\": %s}", choices_json);
    cJSON_Delete(expect_report(install_with(&base, extra, environment_with_path(&base, path_directory)), "install"));
}

static void prepare_path_application(void) {
    start_install_base(&base, "operations", "path-application");
    char *directory = runtime_joined(base.root, "bin");
    path_directory = place_binary(directory);
    spisor_memory_release(directory);
    install_claude("{}", "{}");
}

static void prepare_fake_application(void) {
    start_install_base(&base, "operations", "fake-application");
    path_directory = spisor_copy_text(base.path);
    install_claude("{\"fake\": \"claude-pkg\"}", "{\"claude\": \"fake\"}");
}

static spisor_status run_update(void) {
    runtime_install_application_argument argument = SPISOR_INIT(runtime_install_application_argument);
    runtime_install_application_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.portable = base.portable;
    argument.state = base.state;
    argument.cache = base.cache;
    argument.loader = CLAUDE_LOADER;
    argument.operation = RUNTIME_INSTALL_UPDATE;
    spisor_status status = install->application(install->context, &argument, &answer, &refusal);
    status = empty_unless_answered(status, &answer, sizeof answer);
    install->release_application_answer(install->context, &answer);
    keep_refusal(&refusal);
    return status;
}

/** PATH as path_directory and the user's home under both names, so either platform's rule finds it. */
#define PATH_ENVIRONMENT_COUNT 4

static void environment_of_path(runtime_variable environment[PATH_ENVIRONMENT_COUNT]) {
    environment[0].name = "PATH";
    environment[0].value = path_directory;
    environment[1].name = "HOME";
    environment[1].value = base.user;
    environment[2].name = "USERPROFILE";
    environment[2].value = base.user;
    environment[3].name = "SPISOR_PATH_ENTRIES";
    environment[3].value = base.entries;
}

static spisor_status run_register_loader(void) {
    runtime_install_register_loader_argument argument = SPISOR_INIT(runtime_install_register_loader_argument);
    runtime_install_register_loader_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    runtime_variable environment[PATH_ENVIRONMENT_COUNT];
    environment_of_path(environment);
    argument.portable = base.portable;
    argument.state = base.state;
    argument.cache = base.cache;
    argument.environment = environment;
    argument.environment_count = PATH_ENVIRONMENT_COUNT;
    argument.id = CLAUDE_LOADER;
    argument.version = "1.0.0";
    spisor_status status = install->register_loader(install->context, &argument, &answer, &refusal);
    status = empty_unless_answered(status, &answer, sizeof answer);
    install->release_register_loader_answer(install->context, &answer);
    keep_refusal(&refusal);
    return status;
}

/** typescript-host 1.0.0 installed and hinted, its host.json pinning Node version at url with sha256. */
static void install_node_pin(const char *version, const char *url, const char *sha256) {
    record_hint(base.cache, "typescript-host", "{\"libraries\":{},\"host\":\"1.0.0\"}");
    char *manifest = typescript_host_json(version, "22.18.0", url, sha256);
    write_in(base.cache, "bundles/typescript-host/1.0.0/host.json", manifest);
    spisor_memory_release(manifest);
}

/** A node of the pinned minimum on a PATH of its own, the pinned build pointed at an archive that is not there. */
static void prepare_runtime(void) {
    start_install_base(&base, "operations", "runtime");
    path_directory = runtime_joined(base.root, "path-node");
    write_in(path_directory, "version.txt", "22.18.0");
    size_t length = 0;
    uint8_t *probe = spisor_read_file_reporting(RUNTIME_NODE_PROBE_PATH, &length,
                                                &(spisor_read_outcome){SPISOR_READ_FAILED});
#if defined(_WIN32)
    char *node = runtime_joined(path_directory, "node.exe");
#else
    char *node = runtime_joined(path_directory, "node");
#endif
    CHECK(probe != NULL && spisor_replace_file(node, probe, length) == SPISOR_OK);
#if !defined(_WIN32)
    CHECK(chmod(node, 0755) == 0);
#endif
    spisor_memory_release(node);
    spisor_memory_release(probe);
    char *missing = runtime_joined(base.root, "unreachable/node.zip");
    char *url = NULL;
    runtime_catalog_file_url_of_path(RUNTIME_HOST_IS_WINDOWS, missing, &url);
    install_node_pin(UNREACHABLE_VERSION, url, UNREACHABLE_SHA256);
    spisor_memory_release(url);
    spisor_memory_release(missing);
}

static spisor_status run_runtime(void) {
    runtime_install_runtime_argument argument = SPISOR_INIT(runtime_install_runtime_argument);
    runtime_install_runtime_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    runtime_variable environment[PATH_ENVIRONMENT_COUNT];
    environment_of_path(environment);
    argument.cache = base.cache;
    argument.environment = environment;
    argument.environment_count = PATH_ENVIRONMENT_COUNT;
    spisor_status status = install->runtime(install->context, &argument, &answer, &refusal);
    status = empty_unless_answered(status, &answer, sizeof answer);
    install->release_runtime_answer(install->context, &answer);
    keep_refusal(&refusal);
    return status;
}

/** Whether nothing reached acquisition, which lays out the pinned runtime under cache/runtimes/node. */
static int acquired_nothing(void) {
    if (exists_in(base.cache, "runtimes/node")) {
        fprintf(stderr, "runtime: an answer reached acquisition with a node on the PATH\n");
        return 0;
    }
    return 1;
}

#define STAGED_VERSION "1.2.3"
#if defined(_WIN32)
#define STAGED_ENDING ".zip"
#define STAGED_EXECUTABLE "node.exe"
#else
#define STAGED_ENDING ".tar.gz"
#define STAGED_EXECUTABLE "bin/node"
#endif

/** The folder STAGED_VERSION's archive unpacks into and the archive's name, as Node names them. */
static char STAGED_STEM[64];
static char STAGED_ARCHIVE[80];

static install_base archive_base;
static char *staged_archive_url = NULL;
static char staged_archive_sha256[DOWNLOAD_SHA256_HEX_SIZE];

static char *system_tar(void) {
#if defined(_WIN32)
    wchar_t folder[MAX_PATH];
    UINT length = GetSystemDirectoryW(folder, MAX_PATH);
    char narrow[4 * MAX_PATH];
    int written = WideCharToMultiByte(CP_UTF8, 0, folder, (int)length, narrow, (int)sizeof narrow - 1, NULL, NULL);
    narrow[written > 0 ? written : 0] = 0;
    return runtime_joined(narrow, "tar.exe");
#else
    return spisor_copy_text(spisor_probe_file("/usr/bin/tar") == SPISOR_FILE_PRESENT ? "/usr/bin/tar" : "/bin/tar");
#endif
}

static cJSON *packing_arguments(const char *archive, const char *packing) {
    cJSON *arguments = cJSON_CreateArray();
#if defined(_WIN32)
    cJSON_AddItemToArray(arguments, cJSON_CreateString("-a"));
    cJSON_AddItemToArray(arguments, cJSON_CreateString("-cf"));
#else
    cJSON_AddItemToArray(arguments, cJSON_CreateString("-czf"));
#endif
    cJSON_AddItemToArray(arguments, cJSON_CreateString(archive));
    cJSON_AddItemToArray(arguments, cJSON_CreateString("-C"));
    cJSON_AddItemToArray(arguments, cJSON_CreateString(packing));
    cJSON_AddItemToArray(arguments, cJSON_CreateString(STAGED_STEM));
    return arguments;
}

/** Packs, once for every attempt, a runtime archive the staging case fetches and unpacks. */
static void pack_staged_archive(void) {
    start_install_base(&archive_base, "operations", "runtime-archive");
    node_archive_stem(STAGED_VERSION, STAGED_STEM, sizeof STAGED_STEM);
    snprintf(STAGED_ARCHIVE, sizeof STAGED_ARCHIVE, "%s" STAGED_ENDING, STAGED_STEM);
    char member[128];
    snprintf(member, sizeof member, "%s/" STAGED_EXECUTABLE, STAGED_STEM);
    char *packing = runtime_joined(archive_base.root, "packing");
    write_in(packing, member, "the node executable");
    char *archive = runtime_joined(archive_base.root, STAGED_ARCHIVE);
    cJSON *arguments = packing_arguments(archive, packing);
    char *tar = system_tar();
    int exit_code = -1;
    char *problem = NULL;
    CHECK(runtime_run_to_exit(tar, arguments, 120000, &exit_code, NULL, &problem) && exit_code == 0);
    CHECK(spisor_sha256_file(archive, staged_archive_sha256) == SPISOR_OK);
    runtime_catalog_file_url_of_path(RUNTIME_HOST_IS_WINDOWS, archive, &staged_archive_url);
    spisor_memory_release(problem);
    spisor_memory_release(tar);
    cJSON_Delete(arguments);
    spisor_memory_release(archive);
    spisor_memory_release(packing);
}

static void release_staged_archive(void) {
    spisor_memory_release(staged_archive_url);
    staged_archive_url = NULL;
    finish_install_base(&archive_base);
}

/** No node on the PATH, so the runtime is fetched, unpacked and moved into place through a staging folder. */
static void prepare_staged_runtime(void) {
    start_install_base(&base, "operations", "runtime-staged");
    path_directory = runtime_joined(base.root, "path-without-node");
    CHECK(spisor_make_directories(path_directory) == SPISOR_OK);
    install_node_pin(STAGED_VERSION, staged_archive_url, staged_archive_sha256);
}

static int holds_archive(const char *versions, const char *staging) {
    char *folder = runtime_joined(versions, staging);
    char *archive = runtime_joined(folder, STAGED_ARCHIVE);
    int held = spisor_probe_file(archive) == SPISOR_FILE_PRESENT;
    spisor_memory_release(archive);
    spisor_memory_release(folder);
    return held;
}

/** Whether no staging folder still holds the archive, which is removed once it is unpacked. */
static int staged_no_archive(void) {
    char *versions = runtime_joined(base.cache, "runtimes/node/" STAGED_VERSION);
    runtime_directory_listing listing = {NULL, 0};
    int none = 1;
    if (runtime_list_directory(versions, &listing) == SPISOR_OK) {
        for (size_t index = 0; none && index < listing.count; index++) {
            const char *name = listing.entries[index].name;
            none = name[0] != '.' || !holds_archive(versions, name);
        }
        runtime_free_directory_listing(&listing);
    }
    spisor_memory_release(versions);
    if (!none) {
        fprintf(stderr, "runtime staged: the archive was left in its staging folder\n");
    }
    return none;
}

static void mark_version(const char *rest) {
    write_in(base.cache, rest, "{\"files\":{}}");
}

static void mark_library(const char *id, const char *version) {
    char rest[512];
    snprintf(rest, sizeof rest, "libraries/%s/%s/%s/.stored.json", id, version, runtime_platform_key());
    mark_version(rest);
}

/** Settings reading the catalog and enabling viewer. */
static void settings_reading_the_catalog(void) {
    cJSON *settings = cJSON_Parse("{\"plugins\":{\"viewer\":{\"enabled\":true}}}");
    cJSON_AddItemToObject(cJSON_AddObjectToObject(settings, "catalog"), "sources", local_sources(&base));
    char *text = cJSON_PrintUnformatted(settings);
    CHECK(value_of_text(text, &updates_settings));
    cJSON_free(text);
    cJSON_Delete(settings);
}

/** Has the active set hold viewer at version. */
static void hold_viewer(const char *version) {
    int out_of_memory = 0;
    cJSON *set = recorded_set(base.cache);
    CHECK(runtime_put_active_bundle(set, base.cache, "viewer", version, &out_of_memory));
    write_recorded_set(base.cache, set);
    cJSON_Delete(set);
}

/** Viewer in use at 1.0.0 with a newer 2.0.0 installed, so a start moves it, records it and writes its run record. */
static void prepare_apply(void) {
    start_install_base(&base, "operations", "apply");
    list_plugin(&base, "viewer", "1.0.0", "fixture-one");
    list_plugin(&base, "viewer", "2.0.0", "fixture-one");
    write_catalog(&base);
    mark_version("bundles/viewer/1.0.0/.stored.json");
    mark_version("bundles/viewer/2.0.0/.stored.json");
    hold_viewer("1.0.0");
    write_in(base.state, "hosts/spisor-host.json", "{\"id\":\"spisor-host\"}");
    write_in(base.state, "bundles/spisor-host.json", "{\"run\":{\"viewer\":\"1.0.0\"},\"next\":{}}");
    settings_reading_the_catalog();
    snapshot_left_out = "/state/bundles/runs";
}

static spisor_status run_apply(void) {
    static const runtime_item_version running[2] = {{"spisor-host", "1.0.0"}, {"runtime", "0.1.0"}};
    const runtime_updates_definition *updates = runtime_updates_definition_of();
    runtime_updates_apply_argument argument = SPISOR_INIT(runtime_updates_apply_argument);
    runtime_updates_apply_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.state = base.state;
    argument.cache = base.cache;
    argument.host_id = "spisor-host";
    argument.settings = &updates_settings.root;
    argument.running = running;
    argument.running_count = 2;
    last_status = updates->apply(updates->context, &argument, &answer, &refusal);
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    updates->release_apply_answer(updates->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

/** Whether an apply that did not answer OK left no run record, as its header promises. */
static int recorded_no_run_unless_applied(void) {
    runtime_directory_listing listing = {NULL, 0};
    char *runs = runtime_joined(base.state, "bundles/runs/spisor-host");
    CHECK(runtime_list_directory(runs, &listing) == SPISOR_OK);
    spisor_memory_release(runs);
    int kept = last_status == SPISOR_OK || listing.count == 0;
    runtime_free_directory_listing(&listing);
    if (!kept) {
        fprintf(stderr, "updates' apply: an answer of %d left a run record\n", (int)last_status);
    }
    return kept;
}

/** A plugin that moved from 1.0.0 to 2.0.0, both installed, which the active set holds at 2.0.0. */
static void prepare_rollback(void) {
    start_install_base(&base, "operations", "rollback");
    mark_version("bundles/viewer/1.0.0/.stored.json");
    mark_version("bundles/viewer/2.0.0/.stored.json");
    hold_viewer("2.0.0");
    write_in(base.state, "hosts/spisor-host.json", "{\"id\":\"spisor-host\"}");
    write_in(base.state, "bundles/spisor-host.json",
             "{\"run\":{\"viewer\":\"2.0.0\"},\"next\":{},\"rollback\":{\"viewer\":\"1.0.0\"}}");
}

static spisor_status run_rollback(void) {
    const runtime_updates_definition *updates = runtime_updates_definition_of();
    runtime_updates_rollback_argument argument = SPISOR_INIT(runtime_updates_rollback_argument);
    runtime_updates_rollback_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.state = base.state;
    argument.cache = base.cache;
    argument.host_id = "spisor-host";
    argument.item = "viewer";
    last_status = updates->rollback(updates->context, &argument, &answer, &refusal);
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    updates->release_rollback_answer(updates->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

/** Reads what the rollback base recorded running, answering WRONG_RUN for an OK that names anything else. */
static spisor_status run_recorded(void) {
    const runtime_updates_definition *updates = runtime_updates_definition_of();
    runtime_updates_recorded_argument argument = SPISOR_INIT(runtime_updates_recorded_argument);
    runtime_updates_recorded_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.state = base.state;
    argument.cache = base.cache;
    argument.host_id = "spisor-host";
    last_status = updates->recorded(updates->context, &argument, &answer, &refusal);
    if (last_status == SPISOR_OK && (answer.run_count != 1 || strcmp(answer.run[0].version, "2.0.0") != 0)) {
        last_status = WRONG_RUN;
    }
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    updates->release_recorded_answer(updates->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

static const char *version_in(const char *place, const char *rest, const char *outer, const char *inner) {
    static char version[64];
    char *text = text_in(place, rest);
    cJSON *tree = text == NULL ? NULL : cJSON_Parse(text);
    const cJSON *map = inner == NULL ? tree : cJSON_GetObjectItemCaseSensitive(tree, outer);
    const char *found = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(map, inner == NULL ? outer : inner));
    snprintf(version, sizeof version, "%s", found == NULL ? "" : found);
    cJSON_Delete(tree);
    spisor_memory_release(text);
    return version;
}

/** Whether an OK rollback rolled the references and the active set back, and any other answer left both as prepared. */
static int rolled_back_whole_or_not_at_all(void) {
    const char *expected = last_status == SPISOR_OK ? "1.0.0" : "2.0.0";
    int references = strcmp(version_in(base.state, "bundles/spisor-host.json", "run", "viewer"), expected) == 0;
    cJSON *recorded = recorded_set(base.cache);
    const char *held = runtime_active_version(recorded, "viewer");
    int set = held != NULL && strcmp(held, expected) == 0;
    cJSON_Delete(recorded);
    if (!references || !set) {
        fprintf(stderr, "updates' rollback: an answer of %d left the references %s and the active set %s\n",
                (int)last_status, references ? "as expected" : "otherwise", set ? "as expected" : "otherwise");
    }
    return references && set;
}

/** Viewer in use at 1.0.0 while the local catalog lists 2.0.0, so a check fetches it, schedules it and sweeps. */
static void prepare_check(void) {
    start_install_base(&base, "operations", "check");
    list_plugin(&base, "viewer", "1.0.0", "fixture-one");
    list_plugin(&base, "viewer", "2.0.0", "fixture-one");
    write_catalog(&base);
    mark_version("bundles/viewer/1.0.0/.stored.json");
    hold_viewer("1.0.0");
    write_in(base.state, "hosts/spisor-host.json", "{\"id\":\"spisor-host\"}");
    write_in(base.state, "bundles/spisor-host.json", "{\"run\":{\"viewer\":\"1.0.0\"},\"next\":{}}");
    settings_reading_the_catalog();
}

/** The check base with spisor-host registered at a home of its own, as a run reads every registration's settings. */
static void prepare_run(void) {
    prepare_check();
    char *home = runtime_joined(base.user, "homes/spisor-host");
    CHECK(spisor_make_directories(home) == SPISOR_OK);
    cJSON *registration = cJSON_CreateObject();
    cJSON_AddStringToObject(registration, "id", "spisor-host");
    cJSON_AddStringToObject(registration, "home", home);
    char *text = cJSON_PrintUnformatted(registration);
    write_in(base.state, "hosts/spisor-host.json", text);
    cJSON_free(text);
    cJSON_Delete(registration);
    spisor_memory_release(home);
}

static spisor_status run_run(void) {
    const runtime_updates_definition *updates = runtime_updates_definition_of();
    runtime_updates_run_argument argument = SPISOR_INIT(runtime_updates_run_argument);
    runtime_updates_run_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.portable = base.portable;
    argument.state = base.state;
    argument.cache = base.cache;
    argument.now = "2026-11-04T12:00:00.000Z";
    last_status = updates->run(updates->context, &argument, &answer, &refusal);
    if (last_status == SPISOR_OK && answer.check_count != 1) {
        last_status = WRONG_RUN;
    }
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    updates->release_run_answer(updates->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

static spisor_status run_check(void) {
    const runtime_updates_definition *updates = runtime_updates_definition_of();
    runtime_updates_check_argument argument = SPISOR_INIT(runtime_updates_check_argument);
    runtime_updates_check_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.state = base.state;
    argument.cache = base.cache;
    argument.host_id = "spisor-host";
    argument.now = "2026-11-04T12:00:00.000Z";
    argument.settings = &updates_settings.root;
    last_status = updates->check(updates->context, &argument, &answer, &refusal);
    if (last_status == SPISOR_OK && (answer.fetched_count != 1 || answer.refused_count != 0)) {
        last_status = WRONG_RUN;
    }
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    updates->release_check_answer(updates->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

/** The file key of `name` inside a host version's folder for this machine, with .exe on Windows. */
static void host_file_key(char *key, size_t capacity, const char *name) {
#if defined(_WIN32)
    snprintf(key, capacity, "%s/%s.exe", runtime_platform_key(), name);
#else
    snprintf(key, capacity, "%s/%s", runtime_platform_key(), name);
#endif
}

/**
 * spisor-host 1.0.0 installed with its executable and a spisor-boot recorded at their sizes, a library installed, and
 * a hint naming 1.0.0.
 */
static void prepare_boot(void) {
    char executable[64];
    char stub[64];
    char rest[512];
    char marker[1024];
    start_install_base(&base, "operations", "boot");
    host_file_key(executable, sizeof executable, "spisor-host");
    host_file_key(stub, sizeof stub, "spisor-boot");
    snprintf(rest, sizeof rest, "bundles/spisor-host/1.0.0/%s", executable);
    write_in(base.cache, rest, "x");
    snprintf(rest, sizeof rest, "bundles/spisor-host/1.0.0/%s", stub);
    write_in(base.cache, rest, CARRIED_STARTER);
    snprintf(marker, sizeof marker,
             "{\"files\":{\"%s\":\"%s\",\"%s\":\"%s\"},\"sizes\":{\"%s\":1,\"%s\":1}}", executable,
             UNREACHABLE_SHA256, stub, UNREACHABLE_SHA256, executable, stub);
    write_in(base.cache, "bundles/spisor-host/1.0.0/.stored.json", marker);
    mark_library("runtime", "0.1.0");
    record_hint(base.cache, "spisor-host", "{\"libraries\":{},\"host\":\"1.0.0\"}");
}

static spisor_status run_boot_read(void) {
    const runtime_boot_definition *boot = runtime_boot_definition_of();
    runtime_boot_host_argument argument = SPISOR_INIT(runtime_boot_host_argument);
    runtime_boot_hint_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.cache = base.cache;
    argument.host_id = "spisor-host";
    last_status = boot->read(boot->context, &argument, &answer, &refusal);
    if (last_status == SPISOR_OK && (!answer.hinted || answer.host == NULL || strcmp(answer.host, "1.0.0") != 0)) {
        last_status = WRONG_RUN;
    }
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    boot->release_hint_answer(boot->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

static spisor_status run_boot_write(void) {
    static const runtime_item_version libraries[1] = {{"runtime", "0.1.0"}};
    const runtime_boot_definition *boot = runtime_boot_definition_of();
    runtime_boot_write_argument argument = SPISOR_INIT(runtime_boot_write_argument);
    runtime_boot_hint_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.cache = base.cache;
    argument.host_id = "spisor-host";
    argument.libraries = libraries;
    argument.library_count = 1;
    argument.state = base.state;
    last_status = boot->write(boot->context, &argument, &answer, &refusal);
    if (last_status == SPISOR_OK && (answer.library_count != 1 || answer.host == NULL)) {
        last_status = WRONG_RUN;
    }
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    boot->release_hint_answer(boot->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

static spisor_status run_boot_resolve(void) {
    static const char *const arguments[1] = {"--version"};
    const runtime_boot_definition *boot = runtime_boot_definition_of();
    runtime_boot_resolve_argument argument = SPISOR_INIT(runtime_boot_resolve_argument);
    runtime_boot_resolve_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.cache = base.cache;
    argument.host_id = "spisor-host";
    argument.arguments = arguments;
    argument.argument_count = 1;
    last_status = boot->resolve(boot->context, &argument, &answer, &refusal);
    if (last_status == SPISOR_OK && (answer.argument_count != 1 || answer.executable == NULL)) {
        last_status = WRONG_RUN;
    }
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    boot->release_resolve_answer(boot->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

/** prepare_boot with another spisor-boot in place than the one 1.0.0 carries. */
static void prepare_boot_place(void) {
    char sha256[DOWNLOAD_SHA256_HEX_SIZE];
    char stub[64];
    prepare_boot();
    cJSON *marker = json_in(base.cache, "bundles/spisor-host/1.0.0/.stored.json");
    host_file_key(stub, sizeof stub, "spisor-boot");
    sha256_of_text(CARRIED_STARTER, sha256);
    cJSON_ReplaceItemInObjectCaseSensitive(cJSON_GetObjectItemCaseSensitive(marker, "files"), stub,
                                           cJSON_CreateString(sha256));
    char *text = cJSON_PrintUnformatted(marker);
    write_in(base.cache, "bundles/spisor-host/1.0.0/.stored.json", text);
    write_in(base.cache, PLACED_STARTER, "the starter before");
    cJSON_free(text);
    cJSON_Delete(marker);
}

static spisor_status run_boot_place(void) {
    cJSON *refusal = NULL;
    int placed = runtime_boot_place(base.cache, "1.0.0", &refusal);
    last_status = placed ? SPISOR_OK : refusal == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_REFUSED;
    snprintf(refusal_detail, sizeof refusal_detail, "%s", refusal == NULL ? "" : text_at(refusal, "message"));
    cJSON_Delete(refusal);
    return last_status;
}

/** Whether the one file in cache/boot is the starter before or, once a call answered OK, the one carried. */
static int holds_one_whole_starter(void) {
    runtime_directory_listing listing = {NULL, 0};
    char *folder = runtime_joined(base.cache, "boot");
    char *starter = text_in(base.cache, PLACED_STARTER);
    CHECK(runtime_list_directory(folder, &listing) == SPISOR_OK);
    int is_carried = starter != NULL && strcmp(starter, CARRIED_STARTER) == 0;
    int is_before = starter != NULL && strcmp(starter, "the starter before") == 0;
    int whole = listing.count == 1 && (is_carried || (is_before && last_status != SPISOR_OK));
    if (!whole) {
        fprintf(stderr, "boot's place: an answer of %d left %d files and \"%s\"\n", (int)last_status,
                (int)listing.count, starter == NULL ? "(none)" : starter);
    }
    runtime_free_directory_listing(&listing);
    spisor_memory_release(starter);
    spisor_memory_release(folder);
    return whole;
}

#define BACKGROUND_HOST "background-host"
#define GONE_PID 2147480000.0
#define STAMPED_AT 1800000000000.0

static char prepared_holders[512];
static char live_record[1024];
static double live_stamp;

/** The holders file of BACKGROUND_HOST naming this process as the host and as a holder, and one holder long gone. */
static void prepare_processes(void) {
    start_install_base(&base, "operations", "processes");
    keep_run_path(base.state, "bundles/runs/" BACKGROUND_HOST "/gone.json");
    live_stamp = runtime_now_milliseconds();
    snprintf(prepared_holders, sizeof prepared_holders,
             "{\"pid\":%d,\"aliveAt\":%.0f,\"aliveAwake\":%.0f,\"checkMilliseconds\":600000,\"holders\":[%d,%.0f],\"holderStarts\":[0,0]}\n",
             (int)fixture_process_id(), live_stamp, floor(runtime_clock_milliseconds()), (int)fixture_process_id(), GONE_PID);
    write_in(base.state, "processes/" BACKGROUND_HOST ".json", prepared_holders);
    snprintf(live_record, sizeof live_record, "bundles/runs/%s/%d.1-1.json", BACKGROUND_HOST,
             (int)fixture_process_id());
    char text[512];
    snprintf(text, sizeof text,
             "{\"pid\":%d,\"aliveAt\":%.0f,\"checkMilliseconds\":600000,\"run\":{\"a\":\"1.0.0\"}}\n",
             (int)fixture_process_id(), STAMPED_AT);
    write_in(base.state, live_record, text);
    snprintf(text, sizeof text,
             "{\"pid\":%.0f,\"aliveAt\":%.0f,\"checkMilliseconds\":5000,\"run\":{\"a\":\"0.9.0\"}}\n", GONE_PID,
             STAMPED_AT);
    write_in(base.state, "bundles/runs/" BACKGROUND_HOST "/gone.json", text);
    snprintf(text, sizeof text, "{\"pid\":%d,\"environment\":{\"PORT\":\"1\"}}\n", (int)fixture_process_id());
    write_in(base.state, "processes/" BACKGROUND_HOST ".ready.json", text);
    snapshot_left_out = "/state/processes";
}

/** As prepare_processes, leaving out the state, whose holders and new run records carry the time. */
static void prepare_record(void) {
    prepare_processes();
    snapshot_left_out = "/state";
}

/** Whether a call that did not answer OK left the holders file as prepared. */
static int holders_unchanged_unless_ok(void) {
    char *text = text_in(base.state, "processes/" BACKGROUND_HOST ".json");
    int kept = last_status == SPISOR_OK || (text != NULL && strcmp(text, prepared_holders) == 0);
    spisor_memory_release(text);
    if (!kept) {
        fprintf(stderr, "processes: an answer of %d changed the holders file\n", (int)last_status);
    }
    if (kept && exists_in(base.state, "processes/" BACKGROUND_HOST ".lock")) {
        fprintf(stderr, "processes: an answer of %d left the holders locked\n", (int)last_status);
        kept = 0;
    }
    return kept;
}

/** Whether the run record of this live process is still there, whatever was answered. */
static int kept_the_live_record(void) {
    if (!exists_in(base.state, live_record)) {
        fprintf(stderr, "processes: an answer of %d deleted a live run record\n", (int)last_status);
        return 0;
    }
    return 1;
}

static const runtime_processes_definition *processes_service(void) {
    return runtime_processes_definition_of();
}

static spisor_status run_hold(void) {
    static const char *const arguments[1] = {"--background"};
    const runtime_processes_definition *processes = processes_service();
    runtime_processes_hold_argument argument = SPISOR_INIT(runtime_processes_hold_argument);
    runtime_processes_hold_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.state = base.state;
    argument.host_id = BACKGROUND_HOST;
    argument.holder = (int64_t)fixture_process_id();
    argument.executable = base.cache;
    argument.arguments = arguments;
    argument.argument_count = 1;
    last_status = processes->hold(processes->context, &argument, &answer, &refusal);
    if (last_status == SPISOR_OK && (answer.started || answer.pid != (int64_t)fixture_process_id())) {
        last_status = WRONG_RUN;
    }
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    processes->release_hold_answer(processes->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

static spisor_status run_release(void) {
    const runtime_processes_definition *processes = processes_service();
    runtime_processes_holder_argument argument = SPISOR_INIT(runtime_processes_holder_argument);
    runtime_processes_release_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.state = base.state;
    argument.host_id = BACKGROUND_HOST;
    argument.holder = (int64_t)fixture_process_id();
    last_status = processes->release(processes->context, &argument, &answer, &refusal);
    if (last_status == SPISOR_OK && answer.holder_count != 0) {
        last_status = WRONG_RUN;
    }
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    processes->release_release_answer(processes->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

static spisor_status run_prune(void) {
    const runtime_processes_definition *processes = processes_service();
    runtime_processes_prune_argument argument = SPISOR_INIT(runtime_processes_prune_argument);
    runtime_processes_prune_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.state = base.state;
    argument.host_id = BACKGROUND_HOST;
    argument.self = (int64_t)fixture_process_id();
    argument.now = live_stamp + 1;
    last_status = processes->prune(processes->context, &argument, &answer, &refusal);
    if (last_status == SPISOR_OK && answer.exit) {
        last_status = WRONG_RUN;
    }
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    processes->release_prune_answer(processes->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

static spisor_status run_ready(void) {
    static const runtime_variable environment[1] = {{"PORT", "2"}};
    const runtime_processes_definition *processes = processes_service();
    runtime_processes_ready_argument argument = SPISOR_INIT(runtime_processes_ready_argument);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.state = base.state;
    argument.host_id = BACKGROUND_HOST;
    argument.pid = (int64_t)fixture_process_id();
    argument.environment = environment;
    argument.environment_count = 1;
    last_status = processes->ready(processes->context, &argument, &refusal);
    keep_refusal(&refusal);
    return last_status;
}

static spisor_status run_await_ready(void) {
    const runtime_processes_definition *processes = processes_service();
    runtime_processes_await_argument argument = SPISOR_INIT(runtime_processes_await_argument);
    runtime_processes_await_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.state = base.state;
    argument.host_id = BACKGROUND_HOST;
    argument.pid = (int64_t)fixture_process_id();
    argument.timeout_milliseconds = 200;
    last_status = processes->await_ready(processes->context, &argument, &answer, &refusal);
    if (last_status == SPISOR_OK && answer.environment_count != 1) {
        last_status = WRONG_RUN;
    }
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    processes->release_await_answer(processes->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

static spisor_status run_record_run(void) {
    static const runtime_item_version run[1] = {{"a", "2.0.0"}};
    const runtime_processes_definition *processes = processes_service();
    runtime_processes_record_argument argument = SPISOR_INIT(runtime_processes_record_argument);
    runtime_processes_record_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.state = base.state;
    argument.host_id = BACKGROUND_HOST;
    argument.run = run;
    argument.run_count = 1;
    last_status = processes->record_run(processes->context, &argument, &answer, &refusal);
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    processes->release_record_answer(processes->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

/** Whether a record_run that did not answer OK left only the two prepared run records. */
static int recorded_no_new_run_unless_ok(void) {
    runtime_directory_listing listing = {NULL, 0};
    char *runs = runtime_joined(base.state, "bundles/runs/" BACKGROUND_HOST);
    CHECK(runtime_list_directory(runs, &listing) == SPISOR_OK);
    spisor_memory_release(runs);
    int kept = last_status == SPISOR_OK || listing.count == 2;
    runtime_free_directory_listing(&listing);
    if (!kept) {
        fprintf(stderr, "processes' record_run: an answer of %d left a new run record\n", (int)last_status);
    }
    return kept;
}

static spisor_status run_live_runs(void) {
    const runtime_processes_definition *processes = processes_service();
    runtime_processes_live_argument argument = SPISOR_INIT(runtime_processes_live_argument);
    runtime_processes_live_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.state = base.state;
    argument.now = STAMPED_AT + 1;
    last_status = processes->live_runs(processes->context, &argument, &answer, &refusal);
    if (last_status == SPISOR_OK && answer.run_count != 1) {
        last_status = WRONG_RUN;
    }
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    processes->release_live_answer(processes->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

static spisor_status run_remove_runs(void) {
    const runtime_processes_definition *processes = processes_service();
    runtime_processes_remove_argument argument = SPISOR_INIT(runtime_processes_remove_argument);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.state = base.state;
    argument.host_id = BACKGROUND_HOST;
    argument.record = run_path;
    last_status = processes->remove_runs(processes->context, &argument, &refusal);
    keep_refusal(&refusal);
    return last_status;
}

/** Whether a remove_runs that did not answer OK left the record it was asked to delete. */
static int removed_nothing_unless_ok(void) {
    int kept = last_status == SPISOR_OK || exists_in(base.state, "bundles/runs/" BACKGROUND_HOST "/gone.json");
    if (!kept) {
        fprintf(stderr, "processes' remove_runs: an answer of %d deleted the record\n", (int)last_status);
    }
    return kept && kept_the_live_record();
}

#define STARTED_HOST "started-host"
/** How long a host a failed hold might still have started is given to write its marker, which no host may write. */
#define UNSTARTED_WAIT_MILLISECONDS 1000

static char start_marker[1024];
static unsigned start_marker_number;
static int64_t started_pid;
static int started_host_ran;

/** A state holding nothing for STARTED_HOST, and a marker path no earlier run used, which the started host writes. */
static void prepare_hold_start(void) {
    remove(start_marker);
    start_install_base(&base, "operations", "hold-start");
    snprintf(start_marker, sizeof start_marker, "%s/hold-start-marker-%d-%u.json", RUNTIME_SCRATCH_PATH,
             (int)fixture_process_id(), ++start_marker_number);
    started_pid = 0;
    started_host_ran = 0;
    snapshot_left_out = "/state";
}

/** @implNote Asked without allocating, since it runs inside a run whose allocations fail. */
static int marker_exists(void) {
#if defined(_WIN32)
    return GetFileAttributesA(start_marker) != INVALID_FILE_ATTRIBUTES;
#else
    struct stat status;
    return stat(start_marker, &status) == 0;
#endif
}

static int marker_written(void) {
    for (int waited = 0; waited < 10000 && !marker_exists(); waited += 50) {
        runtime_pause_milliseconds(50);
    }
    return marker_exists();
}

static spisor_status run_hold_start(void) {
    const char *const arguments[3] = {"environment", start_marker, "SPISOR_FIXTURE_VALUE"};
    const runtime_processes_definition *processes = runtime_processes_definition_of();
    runtime_processes_hold_argument argument = SPISOR_INIT(runtime_processes_hold_argument);
    runtime_processes_hold_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.state = base.state;
    argument.host_id = STARTED_HOST;
    argument.holder = (int64_t)fixture_process_id();
    argument.executable = RUNTIME_BACKGROUND_FIXTURE_PATH;
    argument.arguments = arguments;
    argument.argument_count = 3;
    argument.directory = RUNTIME_SCRATCH_PATH;
    last_status = processes->hold(processes->context, &argument, &answer, &refusal);
    if (last_status == SPISOR_OK) {
        started_pid = answer.pid;
        meet_process((long)started_pid);
        started_host_ran = marker_written();
        kill_pid((long)started_pid);
        last_status = answer.started ? SPISOR_OK : WRONG_RUN;
    }
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    processes->release_hold_answer(processes->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

static int holders_name_started_host(void) {
    char *text = text_in(base.state, "processes/" STARTED_HOST ".json");
    char host[64];
    snprintf(host, sizeof host, "\"pid\":%lld,", (long long)started_pid);
    int named = text != NULL && strstr(text, host) != NULL;
    spisor_memory_release(text);
    return named;
}

/** Whether an OK hold recorded the host it started, and any other answer started no host and recorded no holder. */
static int started_and_recorded_or_nothing(void) {
    int kept;
    if (last_status == SPISOR_OK) {
        kept = holders_name_started_host() && started_host_ran;
    } else {
        runtime_pause_milliseconds(UNSTARTED_WAIT_MILLISECONDS);
        kept = spisor_probe_file(start_marker) != SPISOR_FILE_PRESENT &&
            !exists_in(base.state, "processes/" STARTED_HOST ".json");
    }
    if (!kept) {
        fprintf(stderr, "processes' hold: an answer of %d %s\n", (int)last_status,
                last_status == SPISOR_OK ? "did not record the host it started" : "started a host or recorded holders");
    }
    return kept;
}

#define OOM_HOST "oom-host"
#define PROVENANCE_NOW 1762128000000.0

static char register_home[1024];
static char register_target[1024];

static const runtime_hosts_definition *hosts_service(void) {
    return runtime_hosts_definition_of();
}

/** A binary on a PATH of its own for a command's shim to run. */
static void prepare_register(void) {
    start_install_base(&base, "operations", "hosts-register");
    path_directory = place_binary(base.path);
    snprintf(register_home, sizeof register_home, "%s/homes/oom", base.user);
#if defined(_WIN32)
    snprintf(register_target, sizeof register_target, "%s/" BINARY ".cmd", path_directory);
#else
    snprintf(register_target, sizeof register_target, "%s/" BINARY, path_directory);
#endif
}

static spisor_status run_register(void) {
    static const char *const command_arguments[1] = {"--serve"};
    const runtime_hosts_definition *hosts = hosts_service();
    runtime_registry_provenance provenance = SPISOR_INIT(runtime_registry_provenance);
    runtime_registration registration = SPISOR_INIT(runtime_registration);
    runtime_hosts_command command = {"oomhost", register_target, command_arguments, 1};
    runtime_hosts_register_argument argument = SPISOR_INIT(runtime_hosts_register_argument);
    runtime_install_register_loader_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    runtime_variable environment[PATH_ENVIRONMENT_COUNT];
    environment_of_path(environment);
    provenance.method = "catalog";
    provenance.version = "1.0.0";
    provenance.location = base.cache;
    provenance.os = "linux";
    provenance.architecture = "x64";
    provenance.installed_at = "2026-11-03T00:00:00.000Z";
    registration.id = OOM_HOST;
    registration.version = "1.0.0";
    registration.home = register_home;
    registration.provenance = &provenance;
    argument.state = base.state;
    argument.registration = &registration;
    argument.commands = &command;
    argument.command_count = 1;
    argument.environment = environment;
    argument.environment_count = PATH_ENVIRONMENT_COUNT;
    last_status = hosts->register_host(hosts->context, &argument, &answer, &refusal);
    if (last_status == SPISOR_OK && (answer.command_count != 1 || answer.provenance == NULL)) {
        last_status = WRONG_RUN;
    }
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    hosts->release_register_answer(hosts->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

static void prepare_list(void) {
    start_install_base(&base, "operations", "hosts-list");
    register_entry_loader();
}

static spisor_status run_list(void) {
    const runtime_hosts_definition *hosts = hosts_service();
    runtime_registry_list_argument argument = SPISOR_INIT(runtime_registry_list_argument);
    runtime_registry_listing answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.state = base.state;
    last_status = hosts->list(hosts->context, &argument, &answer, &refusal);
    if (last_status == SPISOR_OK && answer.host_count != 1) {
        last_status = WRONG_RUN;
    }
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    hosts->release_listing(hosts->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

/** The entry loader registered with its entry written, so a removal has recorded changes to reverse. */
static void prepare_remove(void) {
    prepare_entry();
    CHECK(run_entry() == SPISOR_OK);
}

static spisor_status run_remove(void) {
    const runtime_hosts_definition *hosts = hosts_service();
    runtime_registry_forget_argument argument = SPISOR_INIT(runtime_registry_forget_argument);
    runtime_hosts_remove_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.state = base.state;
    argument.cache = base.cache;
    argument.id = ENTRY_LOADER;
    last_status = hosts->remove(hosts->context, &argument, &answer, &refusal);
    if (last_status == SPISOR_OK && (answer.reversed == 0 || !answer.forgotten)) {
        last_status = WRONG_RUN;
    }
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    hosts->release_remove_answer(hosts->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

/** Whether a removal that did not answer OK kept the registration, and with it what is left to undo. */
static int kept_the_registration_unless_removed(void) {
    int kept = last_status == SPISOR_OK || exists_in(base.state, "hosts/" ENTRY_LOADER ".json");
    if (!kept) {
        fprintf(stderr, "hosts' remove: an answer of %d forgot the registration\n", (int)last_status);
    }
    return kept;
}

static void prepare_provenance(void) {
    start_install_base(&base, "operations", "hosts-provenance");
    path_directory = place_binary(base.path);
}

static spisor_status run_provenance(void) {
    const runtime_hosts_definition *hosts = hosts_service();
    runtime_install_origin origin = {{"npm", "oom-package", NULL}, "1.0.0"};
    runtime_hosts_provenance_argument argument = SPISOR_INIT(runtime_hosts_provenance_argument);
    runtime_hosts_provenance_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    runtime_variable environment[PATH_ENVIRONMENT_COUNT];
    environment_of_path(environment);
    argument.origin = &origin;
    argument.binary = BINARY;
    argument.home = base.user;
    argument.environment = environment;
    argument.environment_count = PATH_ENVIRONMENT_COUNT;
    argument.now = PROVENANCE_NOW;
    last_status = hosts->provenance(hosts->context, &argument, &answer, &refusal);
    if (last_status == SPISOR_OK && (answer.provenance == NULL || answer.provenance->location == NULL)) {
        last_status = WRONG_RUN;
    }
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    hosts->release_provenance_answer(hosts->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

/** updates' apply world, spisor-host registered with a version and a home, so a start plans and records a run. */
static void prepare_start(void) {
    cJSON *registration = cJSON_CreateObject();
    char *home;
    char *text;
    prepare_apply();
    home = runtime_joined(base.user, "application");
    cJSON_AddStringToObject(registration, "id", "spisor-host");
    cJSON_AddStringToObject(registration, "kind", "host");
    cJSON_AddStringToObject(registration, "version", "1.0.0");
    cJSON_AddStringToObject(registration, "home", home);
    text = cJSON_PrintUnformatted(registration);
    write_in(base.state, "hosts/spisor-host.json", text);
    cJSON_free(text);
    cJSON_Delete(registration);
    list_language_host(&base, "typescript", "javascript", "2.0.0", "{}");
    list_plugin(&base, "p", "1.0.0", "typescript");
    write_catalog(&base);
    cJSON *settings = cJSON_CreateObject();
    cJSON_AddItemToObject(cJSON_AddObjectToObject(settings, "catalog"), "sources", local_sources(&base));
    text = cJSON_PrintUnformatted(settings);
    write_in(home, "config/settings.json", text);
    cJSON_free(text);
    cJSON_Delete(settings);
    spisor_memory_release(home);
}

/**
 * hosts' start world, whose spisor-host settings read the catalog listing TypeScript's host and plugin p, with a live
 * run of spisor-host 1.0.0 recorded by this process, so a start that is not the session
 * start reuses that run rather than switching to the scheduled 2.0.0 under it.
 */
static void prepare_start_beside_session(void) {
    char path[1024];
    char text[512];
    prepare_start();
    snprintf(path, sizeof path, "bundles/runs/spisor-host/%d.1-1.json", (int)fixture_process_id());
    snprintf(text, sizeof text,
             "{\"pid\":%d,\"aliveAt\":%.0f,\"checkMilliseconds\":600000,\"run\":{\"spisor-host\":\"1.0.0\"}}\n",
             (int)fixture_process_id(), runtime_now_milliseconds());
    write_in(base.state, path, text);
}

/** A start of spisor-host, as its session host when session is nonzero; WRONG_RUN for an OK missing what it owes. */
static spisor_status start_spisor_host(int session) {
    static const runtime_item_version layer = {"typescript-host", "2.0.0"};
    static const runtime_item_version libraries[1] = {{"runtime", "0.1.0"}};
    const runtime_hosts_definition *hosts = hosts_service();
    runtime_hosts_start_argument argument = SPISOR_INIT(runtime_hosts_start_argument);
    runtime_hosts_start_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    runtime_variable environment[5] = {{"HOME", base.user},
                                       {"USERPROFILE", base.user},
                                       {"SPISOR_HOME", base.portable},
                                       {"SPISOR_STATE", base.state},
                                       {"SPISOR_CACHE", base.cache}};
    argument.environment = environment;
    argument.environment_count = 5;
    argument.host_id = "spisor-host";
    argument.layer = &layer;
    argument.libraries = libraries;
    argument.library_count = 1;
    argument.session = session;
    argument.layer_language = "typescript";
    last_status = hosts->start(hosts->context, &argument, &answer, &refusal);
    int owed = answer.plan != NULL && answer.plan->run_record != NULL && (!session || answer.timers != NULL);
    if (last_status == SPISOR_OK && !owed) {
        last_status = WRONG_RUN;
    }
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    hosts->release_start_answer(hosts->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

static spisor_status run_start(void) {
    return start_spisor_host(1);
}

static spisor_status run_start_beside_session(void) {
    return start_spisor_host(0);
}

/** Whether a start beside the session that did not answer OK left the session's run record alone and added none. */
static int kept_the_session_run_unless_applied(void) {
    runtime_directory_listing listing = {NULL, 0};
    char *runs = runtime_joined(base.state, "bundles/runs/spisor-host");
    CHECK(runtime_list_directory(runs, &listing) == SPISOR_OK);
    spisor_memory_release(runs);
    int kept = last_status == SPISOR_OK || listing.count == 1;
    runtime_free_directory_listing(&listing);
    if (!kept) {
        fprintf(stderr, "hosts' start beside a session: an answer of %d changed the run records\n", (int)last_status);
    }
    return kept;
}

/** Installs layer item id at 1.0.0 with entry, hinted with the runtime binary the fake node stands in for. */
static void install_layer_item(const char *id, const char *entry) {
    char rest[256];
    char host_json[256];
    snprintf(rest, sizeof rest, "bundles/%s/1.0.0", id);
    char *bundle = runtime_joined(base.cache, rest);
    char *node = runtime_joined(base.user, "node");
    cJSON *hashes = cJSON_CreateObject();
    cJSON *sizes = cJSON_CreateObject();
    snprintf(host_json, sizeof host_json, "{\"entry\":\"%s\"}", entry);
    write_in(bundle, "host.json", host_json);
    write_in(bundle, entry, "layer");
    const char *names[2] = {"host.json", entry};
    for (size_t index = 0; index < 2; index++) {
        char *path = runtime_joined(bundle, names[index]);
        char sha256[DOWNLOAD_SHA256_HEX_SIZE];
        uint64_t size = 0;
        CHECK(runtime_sha256_file_sized(path, sha256, &size) == SPISOR_OK);
        cJSON_AddStringToObject(hashes, names[index], sha256);
        cJSON_AddNumberToObject(sizes, names[index], (double)size);
        spisor_memory_release(path);
    }
    CHECK(runtime_cache_write_marker(bundle, hashes, sizes) == SPISOR_OK);
    cJSON *hint = cJSON_CreateObject();
    cJSON *runtime = cJSON_AddObjectToObject(cJSON_AddObjectToObject(hint, "libraries"), "runtime");
    cJSON_AddStringToObject(runtime, "version", "0.1.0");
    cJSON_AddStringToObject(runtime, "directory", base.user);
    cJSON_AddStringToObject(runtime, "binary", node);
    cJSON_AddStringToObject(hint, "host", "1.0.0");
    char *hint_text = cJSON_PrintUnformatted(hint);
    record_hint(base.cache, id, hint_text);
    cJSON_free(hint_text);
    cJSON_Delete(hint);
    cJSON_Delete(sizes);
    cJSON_Delete(hashes);
    spisor_memory_release(node);
    spisor_memory_release(bundle);
}

/**
 * The loader the layer start case starts, and the language of the one layer its action answers and how many arguments
 * that layer's start takes: TypeScript's leads with its entry, which a native layer's start runs itself.
 */
static const char *layer_start_loader = "spisor-host";
static const char *layer_start_language = "typescript";
static size_t layer_start_arguments = 8;

/**
 * hosts' start world with typescript-host installed and hinted with the runtime binary, and a JavaScript runtime
 * recorded, so an action's layer start of spisor-host reads its layers, its hint and bundle, and finds its runtime.
 */
static void prepare_layer_start(void) {
    char *node;
    prepare_start();
    node = runtime_joined(base.user, "node");
    write_in(base.user, "node", "node");
    install_layer_item("typescript-host", "weivel-host.mjs");
    cJSON *record = cJSON_CreateObject();
    cJSON_AddStringToObject(record, "executable", node);
    char *record_text = cJSON_PrintUnformatted(record);
    write_in(base.cache, "runtimes/javascript.json", record_text);
    cJSON_free(record_text);
    cJSON_Delete(record);
    spisor_memory_release(node);
    layer_start_loader = "spisor-host";
    layer_start_language = "typescript";
    layer_start_arguments = 8;
}

/**
 * The layer start world with a loader beside spisor-host, whose settings alone name the catalog listing the action's
 * plugin in the fixture language, so memory running out while reading them must never read as the loader's own empty
 * catalog and a plugin listed in no language.
 */
static void prepare_loader_layer_start(void) {
    char *home;
    char *text;
    cJSON *registration = cJSON_CreateObject();
    cJSON *settings = cJSON_CreateObject();
    prepare_layer_start();
    install_layer_item("fixture-one-host", "fixture-one-program");
    list_language_host(&base, "fixture-one", "native", "1.0.0", "{}");
    cJSON_DeleteItemFromObjectCaseSensitive(base.items, "p");
    list_plugin(&base, "p", "1.0.0", "fixture-one");
    write_catalog(&base);
    cJSON_AddItemToObject(cJSON_AddObjectToObject(settings, "catalog"), "sources", local_sources(&base));
    text = cJSON_PrintUnformatted(settings);
    home = runtime_joined(base.user, "application");
    write_in(home, "config/settings.json", text);
    cJSON_free(text);
    cJSON_Delete(settings);
    spisor_memory_release(home);
    home = runtime_joined(base.user, "loader-home");
    cJSON_AddStringToObject(registration, "id", "fixture-loader");
    cJSON_AddStringToObject(registration, "kind", "host");
    cJSON_AddStringToObject(registration, "version", "1.0.0");
    cJSON_AddStringToObject(registration, "home", home);
    text = cJSON_PrintUnformatted(registration);
    write_in(base.state, "hosts/fixture-loader.json", text);
    cJSON_free(text);
    cJSON_Delete(registration);
    spisor_memory_release(home);
    layer_start_loader = "fixture-loader";
    layer_start_language = "fixture-one";
    layer_start_arguments = 7;
}

/** An action's layer start for layer_start_loader; WRONG_RUN for an OK answering other than its one layer of layer_start_language. */
static spisor_status run_layer_start(void) {
    const runtime_hosts_definition *hosts = hosts_service();
    runtime_hosts_layer_start_argument argument = SPISOR_INIT(runtime_hosts_layer_start_argument);
    runtime_hosts_layer_start_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    runtime_variable environment[5] = {{"HOME", base.user},
                                       {"USERPROFILE", base.user},
                                       {"SPISOR_HOME", base.portable},
                                       {"SPISOR_STATE", base.state},
                                       {"SPISOR_CACHE", base.cache}};
    argument.environment = environment;
    argument.environment_count = 5;
    argument.loader_id = layer_start_loader;
    argument.mode = RUNTIME_HOSTS_LAYER_ACTION;
    argument.plugin = "p";
    argument.action = "a";
    argument.input = "{}";
    last_status = hosts->layer_start(hosts->context, &argument, &answer, &refusal);
    if (last_status == SPISOR_OK &&
        (answer.layer_count != 1 || answer.layers[0].argument_count != layer_start_arguments ||
         strcmp(answer.layers[0].language, layer_start_language) != 0)) {
        last_status = WRONG_RUN;
    }
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    hosts->release_layer_start_answer(hosts->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

#define LOADER_STANDARD_JSON                                                                                   \
    "{\"application\": {\"id\": \"sample\", \"label\": \"Sample\", \"binary\": \"sample\", \"home\": "        \
    "{\"envOverride\": \"SAMPLE_HOME\", \"candidates\": [\"~/.sample\"]}, \"packages\": {\"npm\": \"sample\"}}, " \
    "\"pathCommands\": {\"requested\": [\"sample\"], \"minimum\": 0}, \"background\": [\"spisor-host\"], "     \
    "\"plugins\": [\"proxy\"]}"

static const runtime_loader_definition *loader_service(void) {
    return runtime_loader_definition_of();
}

/** A loader standard held as the value tree a check takes. */
static void prepare_loader_check(void) {
    start_install_base(&base, "operations", "loader-check");
    CHECK(value_of_text(LOADER_STANDARD_JSON, &application));
}

static spisor_status run_loader_check(void) {
    const runtime_loader_definition *loader = loader_service();
    runtime_loader_check_argument argument = SPISOR_INIT(runtime_loader_check_argument);
    runtime_loader_check_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.standard = &application.root;
    last_status = loader->check(loader->context, &argument, &answer, &refusal);
    if (last_status == SPISOR_OK && answer.issue_count != 0) {
        last_status = WRONG_RUN;
    }
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    loader->release_check_answer(loader->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

/** A user home holding the second candidate, so the search passes over the first. */
static void prepare_loader_home(void) {
    start_install_base(&base, "operations", "loader-home");
    char *home = runtime_joined(base.user, "homes/sample");
    CHECK(spisor_make_directories(home) == SPISOR_OK);
    spisor_memory_release(home);
}

static spisor_status run_loader_home(void) {
    static const char *const candidates[2] = {"~/homes/absent", "~/homes/sample"};
    const runtime_loader_definition *loader = loader_service();
    runtime_loader_home_argument argument = SPISOR_INIT(runtime_loader_home_argument);
    runtime_loader_home_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    runtime_variable environment[2] = {{"HOME", base.user}, {"USERPROFILE", base.user}};
    argument.env_override = "SAMPLE_HOME";
    argument.candidates = candidates;
    argument.candidate_count = 2;
    argument.environment = environment;
    argument.environment_count = 2;
    last_status = loader->home(loader->context, &argument, &answer, &refusal);
    if (last_status == SPISOR_OK && answer.source != RUNTIME_LOADER_HOME_CANDIDATE) {
        last_status = WRONG_RUN;
    }
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    loader->release_home_answer(loader->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

static spisor_status run_loader_installed(void) {
    static const runtime_item_version installed = {CLAUDE_LOADER, "1.0.0"};
    const runtime_loader_definition *loader = loader_service();
    runtime_loader_installed_argument argument = SPISOR_INIT(runtime_loader_installed_argument);
    runtime_loader_installed_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.cache = base.cache;
    argument.loader = &installed;
    last_status = loader->installed(loader->context, &argument, &answer, &refusal);
    if (last_status == SPISOR_OK && answer.standard == NULL) {
        last_status = WRONG_RUN;
    }
    last_status = empty_unless_answered(last_status, &answer, sizeof answer);
    loader->release_installed_answer(loader->context, &answer);
    keep_refusal(&refusal);
    return last_status;
}

/** The entry loader registered and its value tree true, for a json-key change that creates its file. */
static void prepare_created_key(void) {
    start_install_base(&base, "operations", "created-key");
    keep_run_path(base.user, "created.json");
    register_entry_loader();
    CHECK(value_of_text("true", &application));
}

static spisor_status run_created_key(void) {
    static const char *const key[2] = {"enabledPlugins", "spisor@spisor"};
    const runtime_changes_definition *changes = runtime_changes_definition_of();
    runtime_change change = SPISOR_INIT(runtime_change);
    runtime_changes_apply_argument argument = SPISOR_INIT(runtime_changes_apply_argument);
    runtime_changes_apply_answer answer = SPISOR_INIT(runtime_changes_apply_answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    change.kind = RUNTIME_CHANGE_KIND_JSON_KEY;
    change.file = run_path;
    change.key = key;
    change.key_count = 2;
    change.value = &application.root;
    change.create = 1;
    argument.state = base.state;
    argument.host = ENTRY_LOADER;
    argument.change = &change;
    last_status = changes->apply(changes->context, &argument, &answer, &refusal);
    if (last_status == SPISOR_OK && !answer.recorded) {
        last_status = WRONG_RUN;
    }
    keep_refusal(&refusal);
    return last_status;
}

/** Whether a create that did not answer OK left no file, since its record was withdrawn. */
static int created_no_file_unless_ok(void) {
    int kept = last_status == SPISOR_OK || !exists_in(base.user, "created.json");
    if (!kept) {
        fprintf(stderr, "changes' json-key create: an answer of %d left the file created\n", (int)last_status);
    }
    return kept;
}

/** Everything under the base, its timestamps replaced; freed. */
static char *base_snapshot(size_t *length) {
    size_t raw_length = 0;
    char *raw = tree_snapshot_sized(base.root, snapshot_left_out, &raw_length);
    char *normalized = without_timestamps((const uint8_t *)raw, raw_length, length);
    spisor_memory_release(raw);
    return normalized;
}

static void run_clean(const operation_case *each, clean_run *clean) {
    each->prepare();
    spisor_memory_fail_at(0);
    clean->status = each->run();
    clean->allocations = spisor_memory_attempts();
    snprintf(clean->refusal, sizeof clean->refusal, "%s", refusal_detail);
    clean->snapshot = base_snapshot(&clean->snapshot_length);
    finish();
}

/** Whether an answer other than OUT_OF_MEMORY is the clean run's, its refusal and every byte it left alike. */
static int matches_clean(const clean_run *clean, spisor_status status, const char *label, uint64_t attempt) {
    size_t length = 0;
    char *snapshot = base_snapshot(&length);
    int same_tree = snapshot != NULL && length == clean->snapshot_length &&
                    memcmp(snapshot, clean->snapshot, length) == 0;
    spisor_memory_release(snapshot);
    if (status == clean->status && strcmp(refusal_detail, clean->refusal) == 0 && same_tree) {
        return 1;
    }
    fprintf(stderr, "%s: failing allocation %llu answered %d \"%s\"%s; a clean run answers %d \"%s\"\n", label,
            (unsigned long long)attempt, (int)status, refusal_detail, same_tree ? "" : " leaving another tree",
            (int)clean->status, clean->refusal);
    return 0;
}

static allocation_failure_mode failure_mode = FAIL_ONE_ALLOCATION;
static int every_failure_answered = 0;

/** Fails allocation attempt; 1 to go on, 0 after a failure the case does not allow, and *ran_whole when none failed. */
static int fail_once(const operation_case *each, const clean_run *clean, uint64_t attempt, int *ran_whole) {
    each->prepare();
    int64_t baseline = spisor_memory_live_blocks();
    refusal_detail[0] = 0;
    fail_allocation(failure_mode, attempt);
    spisor_status status = each->run();
    *ran_whole = !spisor_memory_failed();
    spisor_memory_fail_at(0);
    int kept = spisor_memory_live_blocks() == baseline;
    if (!kept) {
        fprintf(stderr, "%s: failing allocation %llu left %lld blocks live\n", each->label,
                (unsigned long long)attempt, (long long)(spisor_memory_live_blocks() - baseline));
    }
    kept = kept && (each->untouched == NULL || each->untouched());
    if (kept && every_failure_answered && !*ran_whole && status != SPISOR_OUT_OF_MEMORY) {
        fprintf(stderr, "%s: failing allocation %llu answered %d \"%s\"\n", each->label, (unsigned long long)attempt,
                (int)status, refusal_detail);
        kept = 0;
    }
    if (kept && (status != SPISOR_OUT_OF_MEMORY || *ran_whole)) {
        kept = matches_clean(clean, status, each->label, attempt);
    }
    finish();
    return kept;
}

/** Fails the operation's allocations one at a time, between first and last when given, until it runs whole. */
static void every_failure_in_mode(const operation_case *each, spisor_status expected, uint64_t first,
                                  uint64_t last) {
    int failures_before = check_failures;
    clean_run clean;
    run_clean(each, &clean);
    clean_tree = clean.snapshot;
    clean_tree_length = clean.snapshot_length;
    if (clean.status != expected) {
        fprintf(stderr, "%s: a clean run answered %d \"%s\"\n", each->label, (int)clean.status, clean.refusal);
        check_failures++;
    }
    uint64_t attempt = first;
    int ran_whole = 0;
    for (; check_failures == failures_before && !ran_whole && (last == 0 || attempt <= last); attempt++) {
        if (!fail_once(each, &clean, attempt, &ran_whole)) {
            check_failures++;
        }
    }
    printf("%s%s: %llu allocations, failures %llu to %llu checked\n", each->label,
           allocation_failure_mode_name(failure_mode), (unsigned long long)clean.allocations,
           (unsigned long long)first, (unsigned long long)(attempt - 1));
    clean_tree = NULL;
    spisor_memory_release(clean.snapshot);
}

static void every_failure_of(const operation_case *each, spisor_status expected, uint64_t first, uint64_t last) {
    for (failure_mode = FAIL_ONE_ALLOCATION; failure_mode < ALLOCATION_FAILURE_MODES; failure_mode++) {
        every_failure_in_mode(each, expected, first, last);
    }
}

static int is_selected(const char *only, const char *label) {
    return strncmp(label, only, strlen(only)) == 0;
}

/** With a label's start as the first argument runs only the cases it starts, failing allocations first to last. */
int main(int argc, char **argv) {
    static const operation_case entry = {"entry", prepare_entry, run_entry,
                                         entry_left_nothing_unless_written};
    static const operation_case refused_entry = {"entry refused", prepare_refused_entry, run_entry,
                                                 entry_left_nothing_unless_written};
    static const operation_case shrunk_entry = {"entry shrunk", prepare_shrunk_entry, run_entry,
                                                next_entry_leaves_what_a_clean_run_does};
    static const operation_case update = {"application", prepare_fake_application, run_update, NULL};
    static const operation_case path_update = {"application on path", prepare_path_application, run_update, NULL};
    static const operation_case found = {"runtime", prepare_runtime, run_runtime, acquired_nothing};
    static const operation_case staged = {"runtime staged", prepare_staged_runtime, run_runtime, staged_no_archive};
    static const operation_case registered = {"register_loader", prepare_path_application, run_register_loader, NULL};
    static const operation_case applied = {"updates' apply", prepare_apply, run_apply, recorded_no_run_unless_applied};
    static const operation_case rolled = {"updates' rollback", prepare_rollback, run_rollback,
                                          rolled_back_whole_or_not_at_all};
    static const operation_case ran = {"updates' run", prepare_run, run_run, NULL};
    static const operation_case read = {"updates' recorded", prepare_rollback, run_recorded, NULL};
    static const operation_case checked = {"updates' check", prepare_check, run_check, NULL};
    static const operation_case boot_cases[4] = {{"boot's read", prepare_boot, run_boot_read, NULL},
                                                 {"boot's write", prepare_boot, run_boot_write, NULL},
                                                 {"boot's resolve", prepare_boot, run_boot_resolve, NULL},
                                                 {"boot's place", prepare_boot_place, run_boot_place,
                                                  holds_one_whole_starter}};
    static const operation_case processes_cases[8] = {
        {"processes' hold", prepare_processes, run_hold, holders_unchanged_unless_ok},
        {"processes' release", prepare_processes, run_release, NULL},
        {"processes' prune", prepare_processes, run_prune, holders_unchanged_unless_ok},
        {"processes' ready", prepare_processes, run_ready, NULL},
        {"processes' await_ready", prepare_processes, run_await_ready, NULL},
        {"processes' record_run", prepare_record, run_record_run, recorded_no_new_run_unless_ok},
        {"processes' live_runs", prepare_processes, run_live_runs, kept_the_live_record},
        {"processes' remove_runs", prepare_processes, run_remove_runs, removed_nothing_unless_ok}};
    static const operation_case created_key = {"changes' json-key create", prepare_created_key, run_created_key,
                                               created_no_file_unless_ok};
    static const operation_case loader_cases[3] = {
        {"loader's check", prepare_loader_check, run_loader_check, NULL},
        {"loader's home", prepare_loader_home, run_loader_home, NULL},
        {"loader's installed", prepare_path_application, run_loader_installed, NULL}};
    static const operation_case hosts_cases[8] = {
        {"hosts' register_host", prepare_register, run_register, NULL},
        {"hosts' list", prepare_list, run_list, NULL},
        {"hosts' remove", prepare_remove, run_remove, kept_the_registration_unless_removed},
        {"hosts' provenance", prepare_provenance, run_provenance, NULL},
        {"hosts' start", prepare_start, run_start, recorded_no_run_unless_applied},
        {"hosts' start beside a session", prepare_start_beside_session, run_start_beside_session,
         kept_the_session_run_unless_applied},
        {"hosts' layer_start", prepare_layer_start, run_layer_start, NULL},
        {"hosts' layer_start of a loader", prepare_loader_layer_start, run_layer_start, NULL}};
    static const operation_case hold_start = {"processes' hold starting", prepare_hold_start, run_hold_start,
                                              started_and_recorded_or_nothing};
    const char *only = argc > 1 ? argv[1] : "";
    uint64_t first = argc > 2 ? strtoull(argv[2], NULL, 10) : 1;
    uint64_t last = argc > 3 ? strtoull(argv[3], NULL, 10) : 0;
    spisor_json_use_library_allocator();
    download_allow_plain_http(1);
    install = runtime_install_definition_of();
    if (is_selected(only, entry.label) && strcmp(only, refused_entry.label) != 0 &&
        strcmp(only, shrunk_entry.label) != 0) {
        every_failure_of(&entry, SPISOR_OK, first == 0 ? 1 : first, last);
    }
    if (is_selected(only, refused_entry.label)) {
        every_failure_of(&refused_entry, SPISOR_REFUSED, first == 0 ? 1 : first, last);
    }
    if (is_selected(only, shrunk_entry.label)) {
        every_failure_of(&shrunk_entry, SPISOR_OK, first == 0 ? 1 : first, last);
    }
    if (is_selected(only, update.label) && strcmp(only, path_update.label) != 0) {
        every_failure_of(&update, SPISOR_OK, first == 0 ? 1 : first, last);
    }
    if (is_selected(only, path_update.label)) {
        every_failure_of(&path_update, SPISOR_REFUSED, first == 0 ? 1 : first, last);
    }
    if (is_selected(only, found.label)) {
        every_failure_of(&found, SPISOR_OK, first == 0 ? 1 : first, last);
    }
    if (is_selected(only, staged.label)) {
        pack_staged_archive();
        every_failure_of(&staged, SPISOR_OK, first == 0 ? 1 : first, last);
        release_staged_archive();
    }
    if (is_selected(only, registered.label)) {
        every_failure_of(&registered, SPISOR_OK, first == 0 ? 1 : first, last);
    }
    if (is_selected(only, applied.label)) {
        every_failure_of(&applied, SPISOR_OK, first == 0 ? 1 : first, last);
    }
    if (is_selected(only, rolled.label)) {
        every_failure_answered = 1;
        every_failure_of(&rolled, SPISOR_OK, first == 0 ? 1 : first, last);
        every_failure_answered = 0;
    }
    if (is_selected(only, read.label)) {
        every_failure_of(&read, SPISOR_OK, first == 0 ? 1 : first, last);
    }
    for (size_t index = 0; index < 2; index++) {
        const operation_case *each = index == 0 ? &checked : &ran;
        if (is_selected(only, each->label)) {
            every_failure_answered = 1;
            every_failure_of(each, SPISOR_OK, first == 0 ? 1 : first, last);
            every_failure_answered = 0;
        }
    }
    for (size_t index = 0; index < 4; index++) {
        if (is_selected(only, boot_cases[index].label)) {
            every_failure_of(&boot_cases[index], SPISOR_OK, first == 0 ? 1 : first, last);
        }
    }
    for (size_t index = 0; index < 8; index++) {
        if (is_selected(only, processes_cases[index].label)) {
            every_failure_of(&processes_cases[index], SPISOR_OK, first == 0 ? 1 : first, last);
        }
    }
    if (is_selected(only, hold_start.label)) {
        every_failure_of(&hold_start, SPISOR_OK, first == 0 ? 1 : first, last);
    }
    for (size_t index = 0; index < sizeof hosts_cases / sizeof hosts_cases[0]; index++) {
        if (is_selected(only, hosts_cases[index].label)) {
            every_failure_of(&hosts_cases[index], SPISOR_OK, first == 0 ? 1 : first, last);
        }
    }
    for (size_t index = 0; index < 3; index++) {
        if (is_selected(only, loader_cases[index].label)) {
            every_failure_of(&loader_cases[index], SPISOR_OK, first == 0 ? 1 : first, last);
        }
    }
    if (is_selected(only, created_key.label)) {
        every_failure_of(&created_key, SPISOR_OK, first == 0 ? 1 : first, last);
    }
    return check_summary("out_of_memory_install_operations_test");
}
