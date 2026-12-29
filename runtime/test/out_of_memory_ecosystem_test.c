#include "install_fixture.h"
#include "directory_listing.h"

#include <stdint.h>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

#include "allocation.h"
#include "allocation_failure.h"
#include "failure_parts.h"
#include "spisor/json_allocation.h"
#include "hosts_native.h"
#include "install_definition.h"
#include "install_finish.h"
#include "kept_tree.h"
#include "recorded_hints.h"
#include "runtime/changes.h"
#include "runtime/install.h"
#include "timestamp_text.h"

#define BINARY "claude-binary"

/**
 * @implNote A repeat is a second install, so only every REPEAT_EVERY-th OUT_OF_MEMORY answer is repeated, while an OK
 * answer is compared with a clean install at every point. A step that writes before it finishes spans a stretch of
 * failing allocations, each far longer than this spacing.
 */
#define REPEAT_EVERY 50

static const char *const DEFAULT_PLUGINS[2] = {"announcer", "viewer"};
static const char *const REQUESTED_PLUGINS[1] = {"wanted"};

static void place_binary(const install_base *base) {
#if defined(_WIN32)
    write_in(base->path, BINARY ".cmd", "@echo off\r\n");
#else
    char *path = runtime_joined(base->path, BINARY);
    write_file(path, "#!/bin/sh\n");
    CHECK(chmod(path, 0755) == 0);
    spisor_memory_release(path);
#endif
}

/** The foundation, two default plugins, one requested plugin and a loader whose application is on PATH. */
static void prepare_ecosystem(install_base *base) {
    start_install_base(base, "out-of-memory", "ecosystem");
    list_foundation(base);
    list_plugin(base, "announcer", "1.0.0", "fixture-one");
    list_plugin(base, "viewer", "1.0.0", "fixture-one");
    list_plugin(base, "wanted", "1.0.0", "fixture-one");
    list_loader(base, "claude-loader", "1.0.0", application_with_hook_entry("claude", BINARY, "{}"), "[]", 0, "[]");
    write_catalog(base);
    place_binary(base);
}

/**
 * The foundation and two native hosts of invented loaders: Quill's, which names one of everything a manifest can, and
 * one that nobody chooses.
 */
static void prepare_native_hosts(install_base *base) {
    start_install_base(base, "out-of-memory", "native-hosts");
    list_foundation(base);
    list_plugin(base, "quill-proxy", "1.0.0", "fixture-one");
    list_plugin(base, "quill-notes", "1.0.0", "fixture-one");
    list_library(base, "quill-library", "1.0.0");
    list_library(base, "quill-pages", "1.0.0");
    list_native_program(base, "quill-loader", "1.0.0", "Quill", REGISTER_PROBE_PATH,
                        "\"commands\": [\"quill\"], \"frontDoor\": \"quill-proxy\", \"requires\": [\"quill-notes\"], "
                        "\"libraries\": [\"runtime\", \"quill-library\"], \"pages\": \"quill-pages\"");
    list_native_manifest(base, "ink-loader", "1.0.0", "Ink", "\"commands\": [\"ink\"]");
    write_catalog(base);
}

/** The same, with a plugin Quill's host requires listed nowhere, so that the host is refused and the rest installed. */
static void prepare_refused_host(install_base *base) {
    prepare_native_hosts(base);
    cJSON_DeleteItemFromObjectCaseSensitive(base->items, "quill-notes");
    write_catalog(base);
}

/**
 * What the test prepares and asks for: the ecosystem, or with the word native a chosen native host and its command. A
 * repeat that is refused a host again completes nothing, since a set in use by then stays as it is.
 */
typedef struct asked_case {
    void (*prepare)(install_base *base);
    size_t default_count;
    size_t requested_count;
    size_t approved_count;
    size_t chosen_count;
    size_t offered_count;
    size_t unavailable_count;
    int is_repeatable;
} asked_case;

static const char *const APPROVED_COMMANDS[1] = {"quill"};
static const char *const CHOSEN_HOSTS[1] = {"quill-loader"};
static const asked_case ECOSYSTEM_CASE = {prepare_ecosystem, 2, 1, 0, 0, 0, 0, 1};
static const asked_case NATIVE_CASE = {prepare_native_hosts, 0, 0, 1, 1, 1, 0, 1};
static const asked_case REFUSED_CASE = {prepare_refused_host, 0, 0, 1, 1, 1, 1, 0};
static const asked_case *asked = &ECOSYSTEM_CASE;

/** Empties every place an install writes, keeping the catalog and PATH, so each attempt starts as the first did. */
static void fresh_places(const install_base *base) {
    CHECK(runtime_remove_tree(base->portable) == SPISOR_OK && runtime_remove_tree(base->state) == SPISOR_OK &&
          runtime_remove_tree(base->cache) == SPISOR_OK && runtime_remove_tree(base->user) == SPISOR_OK);
    write_in(base->user, ".profile", "# profile\n");
    char *homes = runtime_joined(base->user, "homes/claude");
    CHECK(spisor_make_directories(homes) == SPISOR_OK);
    spisor_memory_release(homes);
}

static void environment_of_base(const install_base *base, runtime_variable environment[4]) {
    environment[0].name = "PATH";
    environment[0].value = base->path;
    environment[1].name = "HOME";
    environment[1].value = base->user;
    environment[2].name = "USERPROFILE";
    environment[2].value = base->user;
    environment[3].name = "SHELL";
    environment[3].value = "/bin/sh";
}

/** Whether an install is told that its source is a recorded one, whose refusal names the settings file. */
static int are_sources_recorded;

/** The detail and the fix of the last refusal an install answered, printed without allocating; empty for none. */
static char refused_detail[4096];

/** Installs the ecosystem from the one local index named `index_name` in the catalog folder. */
static spisor_status install_from(const install_base *base, const char *index_name) {
    const runtime_install_definition *install = runtime_install_definition_of();
    char index[1200];
    runtime_catalog_source source;
    runtime_variable environment[4];
    runtime_install_ecosystem_argument argument = SPISOR_INIT(runtime_install_ecosystem_argument);
    runtime_install_ecosystem_answer answer;
    start_empty(&answer, sizeof answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    snprintf(index, sizeof index, "%s/%s", base->catalog, index_name);
    memset(&source, 0, sizeof source);
    source.kind = RUNTIME_CATALOG_LOCAL;
    source.location = index;
    environment_of_base(base, environment);
    argument.sources = &source;
    argument.source_count = 1;
    argument.portable = base->portable;
    argument.state = base->state;
    argument.cache = base->cache;
    argument.environment = environment;
    argument.environment_count = 4;
    argument.defaults = DEFAULT_PLUGINS;
    argument.default_count = asked->default_count;
    argument.requested = REQUESTED_PLUGINS;
    argument.requested_count = asked->requested_count;
    argument.approved_commands = APPROVED_COMMANDS;
    argument.approved_command_count = asked->approved_count;
    runtime_install_host_choice hosts = {CHOSEN_HOSTS, asked->chosen_count, NULL, 0};
    spisor_status status = runtime_install_ecosystem_with_hosts(&argument, &hosts, are_sources_recorded, &answer, &refusal);
    CHECK(hosts.offered_count == (status == SPISOR_OK ? asked->offered_count : 0));
    CHECK(status != SPISOR_OK || answer.unavailable_count == asked->unavailable_count);
    status = empty_unless_answered(status, &answer, sizeof answer);
    snprintf(refused_detail, sizeof refused_detail, "%s%s", refusal.detail == NULL ? "" : refusal.detail,
             refusal.fix == NULL ? "" : refusal.fix);
    install->release_ecosystem_answer(install->context, &answer);
    install->release_refusal(install->context, &refusal);
    return status;
}

static spisor_status install_ecosystem(const install_base *base) {
    return install_from(base, "catalog.json");
}

static int is_registration(const char *relative) {
    size_t length = strlen(relative);
    return strncmp(relative, "state/hosts/", 12) == 0 && strchr(relative + 12, '/') == NULL && length > 5 &&
           strcmp(relative + length - 5, ".json") == 0;
}

/** The position in `changes` of the record numbered `sequence`, -1 for none. */
static int ordinal_of(const cJSON *changes, double sequence) {
    int index = 0;
    const cJSON *entry;
    cJSON_ArrayForEach(entry, changes) {
        if (cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(entry, "sequence")) == sequence) {
            return index;
        }
        index++;
    }
    return -1;
}

/**
 * Numbers every change record by its position, and its parent by the parent's position, dropping nextSequence.
 *
 * @implNote A withdrawn number is never handed out again, so a repeat that completes an install memory stopped may
 * number its records differently from a clean one; it is their content, order and family that must match.
 */
static void renumber_changes(cJSON *registration) {
    cJSON *changes = cJSON_GetObjectItemCaseSensitive(registration, "changes");
    cJSON *entry;
    int index = 0;
    cJSON_DeleteItemFromObjectCaseSensitive(registration, "nextSequence");
    cJSON_ArrayForEach(entry, changes) {
        cJSON *parent = cJSON_GetObjectItemCaseSensitive(entry, "parent");
        if (parent != NULL) {
            cJSON_SetNumberValue(parent, ordinal_of(changes, cJSON_GetNumberValue(parent)));
        }
    }
    cJSON_ArrayForEach(entry, changes) {
        cJSON *sequence = cJSON_GetObjectItemCaseSensitive(entry, "sequence");
        if (sequence != NULL) {
            cJSON_SetNumberValue(sequence, index);
        }
        index++;
    }
}

/** A registration's text with its change records renumbered, or `text` itself when it is no JSON object. */
static char *renumbered(char *text) {
    cJSON *registration = cJSON_Parse(text);
    char *printed;
    if (!cJSON_IsObject(registration)) {
        cJSON_Delete(registration);
        return text;
    }
    renumber_changes(registration);
    printed = cJSON_Print(registration);
    cJSON_Delete(registration);
    CHECK(printed != NULL);
    spisor_memory_release(text);
    size_t length = strlen(printed) + 1;
    text = spisor_memory_allocate(length);
    CHECK(text != NULL);
    memcpy(text, printed, length);
    cJSON_free(printed);
    return text;
}

static void add_file(cJSON *snapshot, const char *path, const char *relative) {
    size_t length = 0;
    uint8_t *content = spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    size_t normalized_length = 0;
    char *normalized = content == NULL ? NULL : without_timestamps(content, length, &normalized_length);
    if (normalized != NULL && is_registration(relative)) {
        normalized = renumbered(normalized);
    }
    cJSON_AddStringToObject(snapshot, relative, normalized == NULL ? "(unreadable)" : normalized);
    spisor_memory_release(normalized);
    spisor_memory_release(content);
}

static void add_tree(cJSON *snapshot, const char *root, const char *relative) {
    char *directory = relative[0] == 0 ? runtime_joined(root, ".") : runtime_joined(root, relative);
    spisor_directory_listing listing;
    CHECK(spisor_list_directory(directory, &listing) == SPISOR_OK);
    for (size_t index = 0; index < listing.count; index++) {
        char child[1024];
        snprintf(child, sizeof child, "%s%s%s", relative, relative[0] == 0 ? "" : "/", listing.entries[index].name);
        if (listing.entries[index].is_directory) {
            cJSON_AddStringToObject(snapshot, child, "(directory)");
            add_tree(snapshot, root, child);
        } else {
            char *path = runtime_joined(root, child);
            add_file(snapshot, path, child);
            spisor_memory_release(path);
        }
    }
    spisor_free_directory_listing(&listing);
    spisor_memory_release(directory);
}

/** Every directory and file the install wrote under base, the files' contents without their timestamps. */
static cJSON *snapshot_of(const install_base *base) {
    cJSON *snapshot = cJSON_CreateObject();
    add_tree(snapshot, base->root, "");
    return snapshot;
}

static void report_member(const char *label, const char *name, const cJSON *member) {
    fprintf(stderr, "  %s %s: %s\n", label, name, member == NULL ? "(absent)" : member->valuestring);
}

/** Whether actual holds exactly what expected holds, naming each path that differs when not. */
static int same_snapshot(const cJSON *expected, const cJSON *actual, const char *label, uint64_t attempt) {
    int same = 1;
    for (const cJSON *member = expected->child; member != NULL; member = member->next) {
        const cJSON *other = cJSON_GetObjectItemCaseSensitive(actual, member->string);
        if (other == NULL || strcmp(other->valuestring, member->valuestring) != 0) {
            fprintf(stderr, "%s after failing allocation %llu differs from a clean install at %s\n", label,
                    (unsigned long long)attempt, member->string);
            report_member("clean", member->string, member);
            report_member("this", member->string, other);
            same = 0;
        }
    }
    for (const cJSON *member = actual->child; member != NULL; member = member->next) {
        if (!cJSON_HasObjectItem(expected, member->string)) {
            fprintf(stderr, "%s after failing allocation %llu wrote %s, which a clean install does not\n", label,
                    (unsigned long long)attempt, member->string);
            same = 0;
        }
    }
    return same;
}

static int matches_clean(const install_base *base, const cJSON *clean, const char *label, uint64_t attempt) {
    cJSON *snapshot = snapshot_of(base);
    int same = same_snapshot(clean, snapshot, label, attempt);
    cJSON_Delete(snapshot);
    return same;
}

/** What a clean install leaves, and how many allocations it makes, checking it answers OK and leaves nothing live. */
static cJSON *clean_install(const install_base *base, uint64_t *allocations) {
    fresh_places(base);
    int64_t baseline = spisor_memory_live_blocks();
    spisor_memory_fail_at(0);
    CHECK(install_ecosystem(base) == SPISOR_OK);
    *allocations = spisor_memory_attempts();
    CHECK(spisor_memory_live_blocks() == baseline);
    return snapshot_of(base);
}

static allocation_failure_mode failure_mode = FAIL_ONE_ALLOCATION;

/** The part of the test this process runs, one for each failure mode. */
static failure_part asked_part = {0, ALLOCATION_FAILURE_MODES};

static int is_asked_mode(void) {
    return runs_in_part(asked_part, (uint64_t)failure_mode + 1);
}

/** Runs the install with allocation attempt failing; 1 when it left nothing live and answered OK or OUT_OF_MEMORY. */
static int fail_once(const install_base *base, uint64_t attempt, uint64_t allocations, spisor_status *status,
                     int *ran_whole) {
    int64_t baseline = spisor_memory_live_blocks();
    fail_allocation(failure_mode, attempt);
    *status = install_ecosystem(base);
    *ran_whole = ends_failure_loop("ecosystem", attempt, allocations, spisor_memory_failed());
    spisor_memory_fail_at(0);
    if (spisor_memory_live_blocks() != baseline) {
        fprintf(stderr, "ecosystem: failing allocation %llu left %lld blocks live\n", (unsigned long long)attempt,
                (long long)(spisor_memory_live_blocks() - baseline));
        return 0;
    }
    if (*status != SPISOR_OK && *status != SPISOR_OUT_OF_MEMORY) {
        fprintf(stderr, "ecosystem: failing allocation %llu answered %d\n", (unsigned long long)attempt, (int)*status);
        return 0;
    }
    return 1;
}

static int repeats_cleanly(const install_base *base, const cJSON *clean, uint64_t attempt) {
    int64_t baseline = spisor_memory_live_blocks();
    spisor_status status = install_ecosystem(base);
    if (status != SPISOR_OK || spisor_memory_live_blocks() != baseline) {
        fprintf(stderr, "ecosystem: the repeat after failing allocation %llu answered %d and left %lld blocks live\n",
                (unsigned long long)attempt, (int)status, (long long)(spisor_memory_live_blocks() - baseline));
        return 0;
    }
    return matches_clean(base, clean, "ecosystem's repeat", attempt);
}

/**
 * Whether failing allocation attempt behaves as install.h promises: nothing left live, OK only when the install is
 * as complete as a clean one, and, where sampled, a repeat that completes it.
 */
static int fails_as_promised(const install_base *base, const cJSON *clean, uint64_t allocations, uint64_t attempt,
                             int *ran_whole) {
    fresh_places(base);
    spisor_status status = SPISOR_OK;
    int kept = fail_once(base, attempt, allocations, &status, ran_whole);
    if (kept && status == SPISOR_OK) {
        kept = matches_clean(base, clean, "ecosystem's OK answer", attempt);
    } else if (kept && asked->is_repeatable && attempt % REPEAT_EVERY == 0) {
        kept = repeats_cleanly(base, clean, attempt);
    }
    return kept;
}

/** Fails the ecosystem install allocation by allocation, between first and last when given. */
static void every_ecosystem_failure_in_mode(uint64_t first, uint64_t last) {
    install_base base;
    asked->prepare(&base);
    uint64_t allocations = 0;
    cJSON *clean = clean_install(&base, &allocations);
    uint64_t attempt = first;
    int failures_before = check_failures;
    int ran_whole = 0;
    for (; check_failures == failures_before && !ran_whole && (last == 0 || attempt <= last); attempt++) {
        if (!fails_as_promised(&base, clean, allocations, attempt, &ran_whole)) {
            check_failures++;
        }
    }
    printf("install's ecosystem%s: %llu allocations, failures %llu to %llu checked\n",
           allocation_failure_mode_name(failure_mode), (unsigned long long)allocations, (unsigned long long)first,
           (unsigned long long)(attempt - 1));
    cJSON_Delete(clean);
    finish_install_base(&base);
}

static void every_ecosystem_failure(uint64_t first, uint64_t last) {
    for (failure_mode = FAIL_ONE_ALLOCATION; failure_mode < ALLOCATION_FAILURE_MODES; failure_mode++) {
        if (!is_asked_mode()) {
            continue;
        }
        every_ecosystem_failure_in_mode(first, last);
    }
}

/**
 * Whether failing allocation attempt of an install no source yields a catalog for answers REFUSED or OUT_OF_MEMORY,
 * leaves nothing live, writes what a clean refusal writes and, refusing, refuses as it does.
 */
static int refuses_as_promised(const install_base *base, const cJSON *clean, const char *clean_detail,
                               uint64_t allocations, uint64_t attempt, int *ran_whole) {
    int64_t baseline = spisor_memory_live_blocks();
    fresh_places(base);
    fail_allocation(failure_mode, attempt);
    spisor_status status = install_from(base, "missing.json");
    *ran_whole = ends_failure_loop("ecosystem refused", attempt, allocations, spisor_memory_failed());
    spisor_memory_fail_at(0);
    if (spisor_memory_live_blocks() != baseline) {
        fprintf(stderr, "ecosystem refused: failing allocation %llu left %lld blocks live\n",
                (unsigned long long)attempt, (long long)(spisor_memory_live_blocks() - baseline));
        return 0;
    }
    if (status != SPISOR_REFUSED && status != SPISOR_OUT_OF_MEMORY) {
        fprintf(stderr, "ecosystem refused: failing allocation %llu answered %d\n", (unsigned long long)attempt,
                (int)status);
        return 0;
    }
    if (status == SPISOR_REFUSED && strcmp(refused_detail, clean_detail) != 0) {
        fprintf(stderr, "ecosystem refused: failing allocation %llu refused \"%s\"; a clean run refuses \"%s\"\n",
                (unsigned long long)attempt, refused_detail, clean_detail);
        return 0;
    }
    return matches_clean(base, clean, "ecosystem's refusal", attempt);
}

/** Fails, allocation by allocation, an install whose one source yields no catalog. */
static void every_refused_ecosystem_failure(void) {
    for (failure_mode = FAIL_ONE_ALLOCATION; failure_mode < ALLOCATION_FAILURE_MODES; failure_mode++) {
        if (!is_asked_mode()) {
            continue;
        }
        install_base base;
        prepare_ecosystem(&base);
        fresh_places(&base);
        spisor_memory_fail_at(0);
        CHECK(install_from(&base, "missing.json") == SPISOR_REFUSED);
        uint64_t allocations = spisor_memory_attempts();
        static char clean_detail[sizeof refused_detail];
        snprintf(clean_detail, sizeof clean_detail, "%s", refused_detail);
        CHECK(clean_detail[0] != '\0');
        cJSON *clean = snapshot_of(&base);
        uint64_t attempt = 1;
        int failures_before = check_failures;
        int ran_whole = 0;
        for (; check_failures == failures_before && !ran_whole; attempt++) {
            if (!refuses_as_promised(&base, clean, clean_detail, allocations, attempt, &ran_whole)) {
                check_failures++;
            }
        }
        printf("install's ecosystem refused%s%s: %llu allocations, failures 1 to %llu checked\n",
               are_sources_recorded ? " for a recorded source" : "", allocation_failure_mode_name(failure_mode),
               (unsigned long long)allocations, (unsigned long long)(attempt - 1));
        cJSON_Delete(clean);
        finish_install_base(&base);
    }
}

static void every_refusal_of_named_and_recorded_sources(void) {
    every_refused_ecosystem_failure();
    are_sources_recorded = 1;
    every_refused_ecosystem_failure();
    are_sources_recorded = 0;
}

/**
 * What a finisher needs beside the places: an environment, in which the native host's program answers that it is
 * registered, and what the host itself asks for. All of it is made before a failure is armed.
 */
typedef struct finish_request {
    install_base base;
    cJSON *places;
    cJSON *environment;
    cJSON *identity;
    cJSON *provenance;
    char *root;
} finish_request;

static void prepare_request(finish_request *request) {
    install_base *base = &request->base;
    char *home = runtime_joined(base->user, "quill");
    request->places = places_of(base);
    request->environment = environment_of(base);
    cJSON_AddStringToObject(request->environment, "SPISOR_HOME", base->portable);
    cJSON_AddStringToObject(request->environment, "SPISOR_STATE", base->state);
    cJSON_AddStringToObject(request->environment, "SPISOR_CACHE", base->cache);
    cJSON_AddStringToObject(request->environment, "PROBE_ANSWER", "{\"commands\": [], \"refusedCommands\": []}");
    request->identity = parsed("{\"id\": \"quill-loader\", \"kind\": \"host\", \"version\": \"1.0.0\", "
                               "\"requiresCommand\": false, \"commands\": []}");
    cJSON_AddStringToObject(request->identity, "home", home);
    request->provenance = parsed("{\"method\": \"catalog\", \"version\": \"1.0.0\", \"os\": \"fixture\", "
                                 "\"architecture\": \"fixture\", \"installedAt\": \"2026-12-26T10:00:00Z\"}");
    cJSON_AddStringToObject(request->provenance, "location", home);
    request->root = runtime_joined(base->state, "entries/quill-loader");
    CHECK(spisor_make_directories(request->root) == SPISOR_OK);
    spisor_memory_release(home);
}

static void release_request(finish_request *request) {
    spisor_memory_release(request->root);
    cJSON_Delete(request->provenance);
    cJSON_Delete(request->identity);
    cJSON_Delete(request->environment);
    cJSON_Delete(request->places);
    finish_install_base(&request->base);
}

/** The set in use as an install leaves it that was stopped right after its switch. */
static void stop_after_the_switch(const finish_request *request) {
    cJSON *set = recorded_set(request->base.cache);
    cJSON_DeleteItemFromObjectCaseSensitive(set, "unfinished");
    cJSON *unfinished = cJSON_AddObjectToObject(set, "unfinished");
    cJSON_AddItemToObject(unfinished, "sources", local_sources(&request->base));
    cJSON_AddItemToObject(unfinished, "enable", parsed("[\"quill-notes\"]"));
    cJSON_AddTrueToObject(unfinished, "ownHost");
    cJSON_AddItemToObject(unfinished, "applications", cJSON_CreateArray());
    cJSON_AddItemToObject(unfinished, "nativeHosts", parsed("[{\"id\": \"quill-loader\"}]"));
    cJSON_AddItemToObject(unfinished, "approvedCommands", parsed("[\"quill\"]"));
    write_recorded_set(request->base.cache, set);
    cJSON_Delete(set);
}

static int has_row(const finish_request *request) {
    cJSON *set = recorded_set(request->base.cache);
    int has_one = value_at(set, "unfinished/nativeHosts") != NULL;
    cJSON_Delete(set);
    return has_one;
}

/** The status of a call that answers 1, or 0 with a refusal, which is freed, or without one for memory. */
static spisor_status status_of(int is_done, cJSON *refusal) {
    int is_refused = refusal != NULL;
    if (is_refused) {
        fprintf(stderr, "refused: %s\n", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(refusal, "message")));
    }
    cJSON_Delete(refusal);
    return is_done ? SPISOR_OK : is_refused ? SPISOR_REFUSED : SPISOR_OUT_OF_MEMORY;
}

static spisor_status finish_everything(const finish_request *request) {
    cJSON *refusal = NULL;
    int is_done = runtime_finish_install(request->places, request->environment, RUNTIME_FINISH_EVERYTHING, NULL, &refusal);
    return status_of(is_done, refusal);
}

/** What a native host does for itself: its registration, then its entry, which ends it. */
static spisor_status register_itself(const finish_request *request) {
    runtime_hosts_registration_request registration = {.state = request->base.state,
                                                       .identity = request->identity,
                                                       .provenance = request->provenance,
                                                       .environment = request->environment};
    cJSON *refusal = NULL;
    cJSON *registered = runtime_hosts_register_native(&registration, request->base.portable, request->base.cache,
                                                      &refusal);
    int is_registered = registered != NULL;
    cJSON_Delete(registered);
    if (!is_registered) {
        return status_of(0, refusal);
    }
    const runtime_changes_definition *changes = runtime_changes_definition_of();
    runtime_change folder = SPISOR_INIT(runtime_change);
    const runtime_settled_change settled = {&folder};
    runtime_changes_settle_argument argument = SPISOR_INIT(runtime_changes_settle_argument);
    runtime_changes_settle_answer answer;
    spisor_refusal refused = SPISOR_INIT(spisor_refusal);
    start_empty(&answer, sizeof answer);
    folder.kind = RUNTIME_CHANGE_KIND_DIRECTORY;
    folder.path = request->root;
    argument.state = request->base.state;
    argument.cache = request->base.cache;
    argument.host = "quill-loader";
    argument.version = "1.0.0";
    argument.root = request->root;
    argument.changes = &settled;
    argument.change_count = 1;
    spisor_status status = changes->settle(changes->context, &argument, &answer, &refused);
    status = empty_unless_answered(status, &answer, sizeof answer);
    changes->release_settle_answer(changes->context, &answer);
    changes->release_refusal(changes->context, &refused);
    return status;
}

typedef spisor_status (*finisher)(const finish_request *request);

/** Whether run with allocation attempt failing answers as it has to, and a finish after it leaves no row. */
static int finishes_as_promised(const finish_request *request, finisher run, const char *label, uint64_t allocations,
                                uint64_t attempt, int *ran_whole) {
    stop_after_the_switch(request);
    int64_t baseline = spisor_memory_live_blocks();
    fail_allocation(failure_mode, attempt);
    spisor_status status = run(request);
    *ran_whole = ends_failure_loop(label, attempt, allocations, spisor_memory_failed());
    spisor_memory_fail_at(0);
    int64_t left = spisor_memory_live_blocks() - baseline;
    int is_right = left == 0 && (status == SPISOR_OUT_OF_MEMORY || (status == SPISOR_OK && !has_row(request)));
    is_right = is_right && run(request) == SPISOR_OK && !has_row(request);
    if (!is_right) {
        fprintf(stderr, "%s: failing allocation %llu answered %d, left %lld blocks live or a row the next leaves\n",
                label, (unsigned long long)attempt, (int)status, (long long)left);
    }
    return is_right;
}

/** Puts back the folders a finisher writes to, the portable one by removing it, since only a finisher makes it. */
static void return_to(const finish_request *request, const kept_tree *before) {
    CHECK(runtime_remove_tree(request->base.portable) == SPISOR_OK);
    restore_kept_tree(before);
}

/**
 * Fails run allocation by allocation, each time from the folders as they are now.
 *
 * @implNote What one attempt leaves is work the next no longer has, so without the folders it had the loop would end
 * long before the last allocation of the first run.
 */
static void every_failure_of(const finish_request *request, finisher run, const char *label) {
    kept_tree before = {NULL, 0};
    keep_folder(&before, request->base.state);
    keep_folder(&before, request->base.user);
    keep_folder(&before, request->base.entries);
    for (failure_mode = FAIL_ONE_ALLOCATION; failure_mode < ALLOCATION_FAILURE_MODES; failure_mode++) {
        if (!is_asked_mode()) {
            continue;
        }
        return_to(request, &before);
        stop_after_the_switch(request);
        spisor_memory_fail_at(0);
        CHECK(run(request) == SPISOR_OK);
        uint64_t allocations = spisor_memory_attempts();
        CHECK(!has_row(request));
        int ran_whole = 0;
        for (uint64_t attempt = 1; !ran_whole; attempt++) {
            return_to(request, &before);
            if (!finishes_as_promised(request, run, label, allocations, attempt, &ran_whole)) {
                check_failures++;
                break;
            }
        }
        printf("%s%s: %llu allocations checked\n", label, allocation_failure_mode_name(failure_mode),
               (unsigned long long)allocations);
    }
    return_to(request, &before);
    release_kept_tree(&before);
}

/** The folders as run leaves them when nothing fails, from which it then has only little to do. */
static void run_whole(const finish_request *request, finisher run) {
    stop_after_the_switch(request);
    CHECK(run(request) == SPISOR_OK && !has_row(request));
}

static void every_finish_failure(void) {
    finish_request request;
    memset(&request, 0, sizeof request);
    asked = &NATIVE_CASE;
    prepare_native_hosts(&request.base);
    fresh_places(&request.base);
    CHECK(install_ecosystem(&request.base) == SPISOR_OK);
    prepare_request(&request);
    every_failure_of(&request, register_itself, "a native host that registers itself");
    run_whole(&request, register_itself);
    every_failure_of(&request, register_itself, "a native host that registers itself again");
    every_failure_of(&request, finish_everything, "a command that finishes everything");
    release_request(&request);
}

int main(int argc, char **argv) {
    spisor_json_use_library_allocator();
    asked_part = failure_part_named(&argc, argv, ALLOCATION_FAILURE_MODES);
    if (argc > 1 && strcmp(argv[1], "native") == 0) {
        asked = &NATIVE_CASE;
        argc--;
        argv++;
    }
    if (argc > 1 && strcmp(argv[1], "finish") == 0) {
        every_finish_failure();
        return check_summary("out_of_memory_ecosystem_test");
    }
    if (argc > 1 && strcmp(argv[1], "refused") == 0) {
        every_refusal_of_named_and_recorded_sources();
        return check_summary("out_of_memory_ecosystem_test");
    }
    uint64_t first = argc > 1 ? strtoull(argv[1], NULL, 10) : 1;
    uint64_t last = argc > 2 ? strtoull(argv[2], NULL, 10) : 0;
    if (argc <= 1 && asked == &ECOSYSTEM_CASE) {
        every_refusal_of_named_and_recorded_sources();
    }
    every_ecosystem_failure(first == 0 ? 1 : first, last);
    if (asked == &NATIVE_CASE) {
        asked = &REFUSED_CASE;
        every_ecosystem_failure(first == 0 ? 1 : first, last);
    }
    return check_summary("out_of_memory_ecosystem_test");
}
