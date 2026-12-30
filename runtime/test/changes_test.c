#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#include <windows.h>
#define CURRENT_PROCESS_ID _getpid()
#else
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#define CURRENT_PROCESS_ID getpid()
#endif

#include "change_reversal_hooks.h"
#include "spisor/allocation.h"
#include "changes.h"
#include "changes_call.h"
#include "check.h"
#include "host_provenance.h"
#include "registry_call.h"
#include "scratch_directory.h"
#include "directory_tree.h"
#include "links.h"
#include "paths.h"
#include "registry.h"
#include "spisor/file.h"
#include "cJSON.h"
#include "tree_snapshot.h"


typedef struct scratch {
    char directory[1024];
    char home[1100];
    char state[1100];
    char cache[1100];
} scratch;

typedef changes_result answer;

static const char *const acme_json_before = "{\n"
                                              "  \"theme\": \"dark\",\n"
                                              "  \"projects\": {\n"
                                              "    \"other\": {\n"
                                              "      \"allowedTools\": []\n"
                                              "    }\n"
                                              "  }\n"
                                              "}\n";

static const char *const path_line = "export PATH=\"/opt/spisor/bin:$PATH\"";

static void fresh_scratch(scratch *place, const char *label) {
    static int sequence = 0;
    snprintf(place->directory, sizeof place->directory, RUNTIME_SCRATCH_PATH "/changes-%d-%d-%s",
             (int)CURRENT_PROCESS_ID, sequence++, label);
    snprintf(place->home, sizeof place->home, "%s/home", place->directory);
    snprintf(place->state, sizeof place->state, "%s/state", place->directory);
    snprintf(place->cache, sizeof place->cache, "%s/cache", place->directory);
    start_empty_directory(place->directory);
    CHECK(spisor_make_directories(place->home) == SPISOR_OK);
    CHECK(spisor_make_directories(place->state) == SPISOR_OK);
}

static void in_home(const scratch *place, const char *relative, char *path, size_t size) {
    int fits = snprintf(path, size, "%s/%s", place->home, relative) < (int)size;
    CHECK(fits);
}

static void write_text(const char *path, const char *text) {
    CHECK(spisor_replace_file(path, (const uint8_t *)text, strlen(text)) == SPISOR_OK);
}

static void write_home_file(const scratch *place, const char *relative, const char *text) {
    char path[1400];
    in_home(place, relative, path, sizeof path);
    write_text(path, text);
}

/** The file's bytes as text, freed, or NULL when it cannot be read. */
static char *read_text(const char *path) {
    size_t length = 0;
    return (char *)spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
}

static int home_file_is(const scratch *place, const char *relative, const char *expected) {
    char path[1400];
    in_home(place, relative, path, sizeof path);
    char *actual = read_text(path);
    int same = check_text(actual, expected, relative);
    spisor_memory_release(actual);
    return same;
}

static int home_entry_exists(const scratch *place, const char *relative) {
    char path[1400];
    in_home(place, relative, path, sizeof path);
    return runtime_probe_entry(path) != RUNTIME_ENTRY_MISSING;
}

/** Every name, kind and byte under the scratch home, freed. */
static char *snapshot_of(const scratch *place) {
    return tree_snapshot(place->home, NULL);
}

static cJSON *places_for(const scratch *place) {
    cJSON *places = cJSON_CreateObject();
    cJSON_AddStringToObject(places, "state", place->state);
    cJSON_AddStringToObject(places, "cache", place->cache);
    return places;
}

static void register_host_at(const scratch *place, const char *id, const char *location) {
    cJSON *request = cJSON_CreateObject();
    cJSON_AddItemToObject(request, "places", places_for(place));
    cJSON *registration = cJSON_AddObjectToObject(request, "registration");
    cJSON_AddStringToObject(registration, "id", id);
    cJSON_AddStringToObject(registration, "kind", "host");
    cJSON_AddStringToObject(registration, "version", "1.0.0");
    cJSON_AddStringToObject(registration, "home", location);
    add_host_provenance(registration, "npm", "1.0.0", location);
    cJSON_AddBoolToObject(registration, "requiresCommand", 0);
    registry_result result = registry_call(REGISTRY_REGISTER, request);
    CHECK(result.status == SPISOR_OK);
    cJSON_Delete(result.tree);
}

static void register_host(const scratch *place, const char *id) {
    register_host_at(place, id, place->directory);
}

static answer apply_change(const scratch *place, const char *host, cJSON *change) {
    return changes_apply_call(place->state, host, change);
}

/** The sequence apply recorded, or -1 when it refused or recorded nothing. */
static long applied_sequence(const scratch *place, const char *host, cJSON *change) {
    answer result = apply_change(place, host, change);
    const cJSON *sequence = cJSON_GetObjectItemCaseSensitive(result.tree, "sequence");
    long recorded = result.status == SPISOR_OK &&
                            cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(result.tree, "recorded")) &&
                            cJSON_IsNumber(sequence)
                        ? (long)sequence->valuedouble
                        : -1;
    if (recorded < 0) {
        char *text = result.tree == NULL ? NULL : cJSON_PrintUnformatted(result.tree);
        fprintf(stderr, "apply did not record: status %d %s\n", (int)result.status, text == NULL ? "" : text);
        spisor_memory_release(text);
    }
    cJSON_Delete(result.tree);
    return recorded;
}

/** Whether apply answered `expected` with a refusal, the change recorded and made nowhere. */
static int apply_refused_as(const scratch *place, const char *host, cJSON *change, spisor_status expected) {
    answer result = apply_change(place, host, change);
    int refused = result.status == expected && result.detail[0] != '\0' && result.fix[0] != '\0';
    if (!refused) {
        fprintf(stderr, "expected status %d, got %d \"%s\"\n", (int)expected, (int)result.status, result.detail);
    }
    cJSON_Delete(result.tree);
    return refused;
}

static int apply_refused(const scratch *place, const char *host, cJSON *change) {
    return apply_refused_as(place, host, change, SPISOR_REFUSED);
}

static int apply_malformed(const scratch *place, const char *host, cJSON *change) {
    return apply_refused_as(place, host, change, SPISOR_MALFORMED);
}

static int apply_unneeded(const scratch *place, const char *host, cJSON *change) {
    answer result = apply_change(place, host, change);
    int unneeded = result.status == SPISOR_OK &&
                   cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(result.tree, "recorded")) &&
                   cJSON_GetObjectItemCaseSensitive(result.tree, "sequence") == NULL;
    cJSON_Delete(result.tree);
    return unneeded;
}

/** The answer of reverse, freed with cJSON_Delete; NULL when it did not succeed. */
static cJSON *reverse_host(const scratch *place, const char *host) {
    answer result = changes_reverse_call(place->state, host);
    if (result.status != SPISOR_OK) {
        char *text = result.tree == NULL ? NULL : cJSON_PrintUnformatted(result.tree);
        fprintf(stderr, "reverse failed: status %d %s\n", (int)result.status, text == NULL ? "" : text);
        spisor_memory_release(text);
        cJSON_Delete(result.tree);
        return NULL;
    }
    return result.tree;
}

static int reversed_count(const cJSON *result) {
    const cJSON *reversed = cJSON_GetObjectItemCaseSensitive(result, "reversed");
    return cJSON_IsNumber(reversed) ? reversed->valueint : -1;
}

static int drift_count(const cJSON *result) {
    const cJSON *drifted = cJSON_GetObjectItemCaseSensitive(result, "drifted");
    return cJSON_IsArray(drifted) ? cJSON_GetArraySize(drifted) : -1;
}

static int reverse_counts(const scratch *place, const char *host, int expected_reversed, int expected_drifted) {
    cJSON *result = reverse_host(place, host);
    int matches = result != NULL && reversed_count(result) == expected_reversed &&
                  drift_count(result) == expected_drifted;
    if (!matches) {
        fprintf(stderr, "reverse of %s: expected %d reversed and %d drifted, got %d and %d\n", host,
                expected_reversed, expected_drifted, reversed_count(result), drift_count(result));
    }
    cJSON_Delete(result);
    return matches;
}

static cJSON *path_change(const char *kind, const scratch *place, const char *relative) {
    char path[1400];
    in_home(place, relative, path, sizeof path);
    cJSON *change = cJSON_CreateObject();
    cJSON_AddStringToObject(change, "kind", kind);
    cJSON_AddStringToObject(change, "path", path);
    return change;
}

static cJSON *directory_change(const scratch *place, const char *relative) {
    return path_change("directory", place, relative);
}

static cJSON *file_change(const scratch *place, const char *relative, const char *content, int executable) {
    cJSON *change = path_change("file", place, relative);
    cJSON_AddStringToObject(change, "content", content);
    cJSON_AddBoolToObject(change, "executable", executable);
    return change;
}

static cJSON *file_named_change(const char *kind, const scratch *place, const char *relative) {
    char path[1400];
    in_home(place, relative, path, sizeof path);
    cJSON *change = cJSON_CreateObject();
    cJSON_AddStringToObject(change, "kind", kind);
    cJSON_AddStringToObject(change, "file", path);
    return change;
}

static cJSON *json_key_change(const scratch *place, const char *key_json, const char *value_json) {
    cJSON *change = file_named_change("json-key", place, ".acme.json");
    cJSON_AddItemToObject(change, "key", cJSON_Parse(key_json));
    cJSON_AddItemToObject(change, "value", cJSON_Parse(value_json));
    return change;
}

static cJSON *profile_line_change(const scratch *place, const char *relative, const char *line) {
    cJSON *change = file_named_change("profile-line", place, relative);
    cJSON_AddStringToObject(change, "line", line);
    return change;
}

static cJSON *loaded_registration(const scratch *place, const char *host) {
    cJSON *registration = NULL;
    CHECK(runtime_registry_load(place->state, host, &registration) == RUNTIME_REGISTRY_OK);
    return registration;
}

static int change_count(const scratch *place, const char *host) {
    cJSON *registration = loaded_registration(place, host);
    int count = cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(registration, "changes"));
    cJSON_Delete(registration);
    return count;
}

static int is_change_reversed(const scratch *place, const char *host, long sequence) {
    cJSON *registration = loaded_registration(place, host);
    int reversed = -1;
    const cJSON *entry;
    cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(registration, "changes")) {
        if ((long)cJSON_GetObjectItemCaseSensitive(entry, "sequence")->valuedouble == sequence) {
            reversed = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "reversed"));
        }
    }
    cJSON_Delete(registration);
    return reversed;
}

static int forgets(const scratch *place, const char *host) {
    cJSON *request = cJSON_CreateObject();
    cJSON_AddItemToObject(request, "places", places_for(place));
    cJSON_AddStringToObject(request, "id", host);
    registry_result result = registry_call(REGISTRY_FORGET, request);
    int forgotten = result.status == SPISOR_OK &&
                    cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(result.tree, "forgotten"));
    cJSON_Delete(result.tree);
    return forgotten;
}

static void seed_home(const scratch *place) {
    write_home_file(place, ".acme.json", acme_json_before);
    write_home_file(place, ".bashrc", "export A=1\n");
    write_home_file(place, ".zshrc", "alias ll='ls -l'");
}

static int is_owner_executable(const scratch *place, const char *relative) {
#ifdef _WIN32
    (void)place;
    (void)relative;
    return 1;
#else
    char path[1400];
    in_home(place, relative, path, sizeof path);
    struct stat status;
    return stat(path, &status) == 0 && (status.st_mode & S_IXUSR) != 0;
#endif
}

static void apply_every_kind(const scratch *place) {
    CHECK(applied_sequence(place, "alpha", directory_change(place, "tools")) == 1);
    CHECK(applied_sequence(place, "alpha", file_change(place, "tools/hello", "#!/bin/sh\necho hi\n", 1)) == 2);
    CHECK(applied_sequence(place, "alpha", json_key_change(place, "[\"projects\",\"x\",\"allowedTools\"]",
                                                            "[\"Bash\"]")) == 3);
    CHECK(applied_sequence(place, "alpha", json_key_change(place, "[\"theme\"]", "\"light\"")) == 4);
    CHECK(applied_sequence(place, "alpha", json_key_change(place, "[\"fresh\",\"deep\"]", "{\"a\":1}")) == 5);
    CHECK(applied_sequence(place, "alpha", profile_line_change(place, ".bashrc", path_line)) == 6);
    CHECK(applied_sequence(place, "alpha", profile_line_change(place, ".zshrc", path_line)) == 7);
}

static void check_every_kind_applied(const scratch *place) {
    home_file_is(place, "tools/hello", "#!/bin/sh\necho hi\n");
    CHECK(is_owner_executable(place, "tools/hello"));
    home_file_is(place, ".acme.json",
                 "{\n  \"theme\": \"light\",\n  \"projects\": {\n    \"other\": {\n      \"allowedTools\": []\n"
                 "    },\n    \"x\": {\n      \"allowedTools\": [\n        \"Bash\"\n      ]\n    }\n  },\n"
                 "  \"fresh\": {\n    \"deep\": {\n      \"a\": 1\n    }\n  }\n}\n");
    home_file_is(place, ".bashrc", "export A=1\nexport PATH=\"/opt/spisor/bin:$PATH\"\n");
    home_file_is(place, ".zshrc", "alias ll='ls -l'\nexport PATH=\"/opt/spisor/bin:$PATH\"\n");
}

static void each_kind_reverses_to_the_bytes_before(void) {
    scratch place;
    fresh_scratch(&place, "every-kind");
    register_host(&place, "alpha");
    seed_home(&place);
    char *before = snapshot_of(&place);
    apply_every_kind(&place);
    check_every_kind_applied(&place);
    CHECK(reverse_counts(&place, "alpha", 7, 0));
    char *after = snapshot_of(&place);
    check_text(after, before, "home after reverse");
    for (long sequence = 1; sequence <= 7; sequence++) {
        CHECK(is_change_reversed(&place, "alpha", sequence) == 1);
    }
    CHECK(reverse_counts(&place, "alpha", 0, 0));
    CHECK(forgets(&place, "alpha"));
    spisor_memory_release(before);
    spisor_memory_release(after);
}

static const char *const user_edited_acme_json = "{\n"
                                                   "  \"theme\": \"dark\",\n"
                                                   "  \"projects\": {\n"
                                                   "    \"other\": {\n"
                                                   "      \"allowedTools\": []\n"
                                                   "    },\n"
                                                   "    \"x\": {\n"
                                                   "      \"allowedTools\": [\n"
                                                   "        \"Read\"\n"
                                                   "      ]\n"
                                                   "    }\n"
                                                   "  }\n"
                                                   "}\n";

static void check_drift_report(const cJSON *result) {
    const cJSON *report = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(result, "drifted"), 0);
    const cJSON *sequence = cJSON_GetObjectItemCaseSensitive(report, "sequence");
    const char *detail = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(report, "detail"));
    CHECK(cJSON_IsNumber(sequence) && sequence->valueint == 1);
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(report, "kind")), "json-key", "drift kind");
    CHECK(detail != NULL && strstr(detail, "projects.x.allowedTools") != NULL);
}

static void a_key_the_user_changed_is_left_and_reported(void) {
    scratch place;
    fresh_scratch(&place, "drift");
    register_host(&place, "alpha");
    seed_home(&place);
    CHECK(applied_sequence(&place, "alpha",
                           json_key_change(&place, "[\"projects\",\"x\",\"allowedTools\"]", "[\"Bash\"]")) == 1);
    write_home_file(&place, ".acme.json", user_edited_acme_json);
    cJSON *result = reverse_host(&place, "alpha");
    CHECK(reversed_count(result) == 1 && drift_count(result) == 1);
    check_drift_report(result);
    cJSON_Delete(result);
    home_file_is(&place, ".acme.json", user_edited_acme_json);
    CHECK(is_change_reversed(&place, "alpha", 1) == 1);
}

static void an_interrupted_removal_finishes_and_reverses_nothing_twice(void) {
    scratch place;
    fresh_scratch(&place, "interrupted");
    register_host(&place, "alpha");
    CHECK(applied_sequence(&place, "alpha", directory_change(&place, "tools")) == 1);
    CHECK(applied_sequence(&place, "alpha", file_change(&place, "tools/a", "a", 0)) == 2);
    CHECK(applied_sequence(&place, "alpha", file_change(&place, "tools/b", "b", 0)) == 3);
    CHECK(applied_sequence(&place, "alpha", file_change(&place, "tools/c", "c", 0)) == 4);
    runtime_changes_allow_reversals(2);
    CHECK(reverse_counts(&place, "alpha", 2, 0));
    runtime_changes_allow_reversals(-1);
    CHECK(is_change_reversed(&place, "alpha", 4) == 1 && is_change_reversed(&place, "alpha", 3) == 1);
    CHECK(is_change_reversed(&place, "alpha", 2) == 0 && is_change_reversed(&place, "alpha", 1) == 0);
    CHECK(!home_entry_exists(&place, "tools/c") && home_entry_exists(&place, "tools/a"));
    write_home_file(&place, "tools/c", "the user's own c");
    CHECK(reverse_counts(&place, "alpha", 2, 1));
    home_file_is(&place, "tools/c", "the user's own c");
    CHECK(!home_entry_exists(&place, "tools/a") && home_entry_exists(&place, "tools"));
    CHECK(reverse_counts(&place, "alpha", 0, 0));
    CHECK(forgets(&place, "alpha"));
}

static void a_shared_line_and_directory_stay_until_both_hosts_are_reversed(void) {
    scratch place;
    fresh_scratch(&place, "shared");
    register_host(&place, "alpha");
    register_host(&place, "beta");
    seed_home(&place);
    char *before = snapshot_of(&place);
    CHECK(applied_sequence(&place, "alpha", profile_line_change(&place, ".bashrc", path_line)) == 1);
    CHECK(applied_sequence(&place, "beta", profile_line_change(&place, ".bashrc", path_line)) == 1);
    CHECK(applied_sequence(&place, "alpha", directory_change(&place, "bin")) == 2);
    CHECK(applied_sequence(&place, "beta", directory_change(&place, "bin")) == 2);
    home_file_is(&place, ".bashrc", "export A=1\nexport PATH=\"/opt/spisor/bin:$PATH\"\n");
    CHECK(reverse_counts(&place, "alpha", 2, 0));
    home_file_is(&place, ".bashrc", "export A=1\nexport PATH=\"/opt/spisor/bin:$PATH\"\n");
    CHECK(home_entry_exists(&place, "bin"));
    CHECK(reverse_counts(&place, "beta", 2, 0));
    char *after = snapshot_of(&place);
    check_text(after, before, "home after both hosts reversed");
    spisor_memory_release(before);
    spisor_memory_release(after);
}

static void an_unreadable_json_file_is_refused_and_untouched(void) {
    scratch place;
    fresh_scratch(&place, "unreadable");
    register_host(&place, "alpha");
    write_home_file(&place, ".acme.json", "{ not json");
    CHECK(apply_refused(&place, "alpha", json_key_change(&place, "[\"theme\"]", "\"light\"")));
    home_file_is(&place, ".acme.json", "{ not json");
    write_home_file(&place, ".acme.json", "[1, 2]\n");
    CHECK(apply_refused(&place, "alpha", json_key_change(&place, "[\"theme\"]", "\"light\"")));
    home_file_is(&place, ".acme.json", "[1, 2]\n");
    write_home_file(&place, ".acme.json", "{\"theme\": 3}\n");
    CHECK(apply_refused(&place, "alpha", json_key_change(&place, "[\"theme\",\"name\"]", "\"light\"")));
    home_file_is(&place, ".acme.json", "{\"theme\": 3}\n");
    CHECK(change_count(&place, "alpha") == 0);
}

static void reverse_needs_nothing_but_the_record(void) {
    scratch place;
    fresh_scratch(&place, "orphan");
    char location[1400];
    snprintf(location, sizeof location, "%s/installed-host", place.directory);
    write_text(location, "the host's binary");
    register_host_at(&place, "alpha", location);
    CHECK(applied_sequence(&place, "alpha", file_change(&place, "shim", "shim", 1)) == 1);
    CHECK(remove(location) == 0);
    CHECK(reverse_counts(&place, "alpha", 1, 0));
    CHECK(!home_entry_exists(&place, "shim"));
    CHECK(forgets(&place, "alpha"));
}

static cJSON *pending_file_entry(long sequence, const char *path) {
    cJSON *entry = cJSON_CreateObject();
    cJSON_AddNumberToObject(entry, "sequence", (double)sequence);
    cJSON_AddStringToObject(entry, "kind", "file");
    cJSON_AddStringToObject(entry, "state", "pending");
    cJSON_AddFalseToObject(entry, "reversed");
    cJSON_AddStringToObject(entry, "path", path);
    return entry;
}

static void a_pending_record_is_completed_or_dropped_from_the_disk(void) {
    scratch place;
    fresh_scratch(&place, "pending");
    register_host(&place, "alpha");
    char made[1400];
    char never_made[1400];
    in_home(&place, "made", made, sizeof made);
    in_home(&place, "never-made", never_made, sizeof never_made);
    write_text(made, "made before the crash");
    cJSON *registration = loaded_registration(&place, "alpha");
    cJSON *changes = cJSON_GetObjectItemCaseSensitive(registration, "changes");
    cJSON_AddItemToArray(changes, pending_file_entry(1, made));
    cJSON_AddItemToArray(changes, pending_file_entry(2, never_made));
    CHECK(runtime_registry_store(place.state, registration) == RUNTIME_REGISTRY_OK);
    cJSON_Delete(registration);
    CHECK(reverse_counts(&place, "alpha", 1, 0));
    CHECK(!home_entry_exists(&place, "made"));
    CHECK(change_count(&place, "alpha") == 1);
    CHECK(is_change_reversed(&place, "alpha", 1) == 1);
}

static void refusals_change_nothing(void) {
    scratch place;
    fresh_scratch(&place, "refusals");
    register_host(&place, "alpha");
    seed_home(&place);
    write_home_file(&place, "taken", "the user's file");
    CHECK(apply_refused(&place, "alpha", file_change(&place, "taken", "the host's", 0)));
    home_file_is(&place, "taken", "the user's file");
    cJSON *relative = cJSON_CreateObject();
    cJSON_AddStringToObject(relative, "kind", "directory");
    cJSON_AddStringToObject(relative, "path", "relative/tools");
    CHECK(apply_malformed(&place, "alpha", relative));
    cJSON *unknown = path_change("registry-key", &place, "anything");
    CHECK(apply_malformed(&place, "alpha", unknown));
    CHECK(apply_malformed(&place, "alpha", profile_line_change(&place, ".bashrc", "two\nlines")));
    CHECK(apply_refused(&place, "alpha", profile_line_change(&place, ".missing-profile", path_line)));
    CHECK(apply_refused(&place, "alpha", file_change(&place, "no-such-directory/file", "x", 0)));
    CHECK(apply_refused(&place, "nobody", directory_change(&place, "tools")));
    CHECK(!home_entry_exists(&place, "tools") && !home_entry_exists(&place, "no-such-directory"));
    CHECK(change_count(&place, "alpha") == 0);
}

static void what_the_user_already_has_is_not_recorded(void) {
    scratch place;
    fresh_scratch(&place, "unneeded");
    register_host(&place, "alpha");
    seed_home(&place);
    char existing[1400];
    in_home(&place, "existing", existing, sizeof existing);
    CHECK(spisor_make_directories(existing) == SPISOR_OK);
    CHECK(apply_unneeded(&place, "alpha", directory_change(&place, "existing")));
    CHECK(apply_unneeded(&place, "alpha", profile_line_change(&place, ".bashrc", "export A=1")));
    CHECK(apply_unneeded(&place, "alpha", json_key_change(&place, "[\"theme\"]", "\"dark\"")));
    CHECK(change_count(&place, "alpha") == 0);
    CHECK(reverse_counts(&place, "alpha", 0, 0));
    CHECK(home_entry_exists(&place, "existing"));
    home_file_is(&place, ".bashrc", "export A=1\n");
    home_file_is(&place, ".acme.json", acme_json_before);
}

static void a_sequence_is_never_handed_out_twice(void) {
    scratch place;
    fresh_scratch(&place, "sequence");
    register_host(&place, "alpha");
    CHECK(apply_refused(&place, "alpha", file_change(&place, "no-such-directory/file", "x", 0)));
    CHECK(change_count(&place, "alpha") == 0);
    register_host(&place, "alpha");
    CHECK(applied_sequence(&place, "alpha", directory_change(&place, "tools")) == 2);
}

static void other_spelling(const char *path, char *variant, size_t size) {
#ifdef _WIN32
    size_t index = 0;
    for (; path[index] != '\0' && index + 2 < size; index++) {
        char character = path[index] == '/' ? '\\' : path[index];
        variant[index] = character >= 'a' && character <= 'z' ? (char)(character - 'a' + 'A') : character;
    }
    variant[index] = '\\';
    variant[index + 1] = '\0';
#else
    int fits = snprintf(variant, size, "%s//", path) < (int)size;
    CHECK(fits);
#endif
}

static const char *stored_path(const cJSON *registration, int index) {
    const cJSON *entry = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(registration, "changes"), index);
    return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "path"));
}

static void two_spellings_of_one_path_are_one_target(void) {
    scratch place;
    fresh_scratch(&place, "spelling");
    register_host(&place, "alpha");
    register_host(&place, "beta");
    char path[1400];
    char variant[1400];
    in_home(&place, "shared", path, sizeof path);
    other_spelling(path, variant, sizeof variant);
    CHECK(applied_sequence(&place, "alpha", directory_change(&place, "shared")) == 1);
    cJSON *change = cJSON_CreateObject();
    cJSON_AddStringToObject(change, "kind", "directory");
    cJSON_AddStringToObject(change, "path", variant);
    CHECK(applied_sequence(&place, "beta", change) == 1);
    cJSON *registration = loaded_registration(&place, "beta");
    const char *stored = stored_path(registration, 0);
    size_t length = stored == NULL ? 0 : strlen(stored);
    CHECK(length > 0 && stored[length - 1] != '/' && stored[length - 1] != '\\');
    CHECK(RUNTIME_HOST_IS_WINDOWS ? strchr(stored, '/') == NULL : strstr(stored, "//") == NULL);
    cJSON_Delete(registration);
    CHECK(reverse_counts(&place, "alpha", 1, 0));
    CHECK(home_entry_exists(&place, "shared"));
    CHECK(reverse_counts(&place, "beta", 1, 0));
    CHECK(!home_entry_exists(&place, "shared"));
}

typedef enum host_action { APPLY_LINE, REVERSE, REGISTER_REPEATEDLY, APPLY_FILES } host_action;

#define RACING_ROUNDS 30

typedef struct host_work {
    const scratch *place;
    const char *host;
    host_action action;
    int succeeded;
} host_work;

static void apply_files(host_work *work) {
    work->succeeded = 1;
    for (int round = 0; round < RACING_ROUNDS; round++) {
        char name[64];
        snprintf(name, sizeof name, "racing-%d", round);
        work->succeeded &= applied_sequence(work->place, work->host, file_change(work->place, name, "x", 0)) > 0;
    }
}

static void register_repeatedly(host_work *work) {
    for (int round = 0; round < RACING_ROUNDS; round++) {
        register_host(work->place, work->host);
    }
    work->succeeded = 1;
}

static void perform_work(host_work *work) {
    cJSON *reversed = NULL;
    switch (work->action) {
    case APPLY_LINE:
        work->succeeded =
            applied_sequence(work->place, work->host, profile_line_change(work->place, ".bashrc", path_line)) > 0;
        break;
    case REVERSE:
        reversed = reverse_host(work->place, work->host);
        work->succeeded = reversed != NULL;
        cJSON_Delete(reversed);
        break;
    case REGISTER_REPEATEDLY:
        register_repeatedly(work);
        break;
    case APPLY_FILES:
        apply_files(work);
        break;
    }
}

#ifdef _WIN32
static DWORD WINAPI work_entry(LPVOID argument) {
    perform_work(argument);
    return 0;
}

static void run_together(host_work *first, host_work *second) {
    HANDLE handles[2];
    handles[0] = CreateThread(NULL, 0, work_entry, first, 0, NULL);
    handles[1] = CreateThread(NULL, 0, work_entry, second, 0, NULL);
    CHECK(handles[0] != NULL && handles[1] != NULL);
    for (int index = 0; index < 2; index++) {
        if (handles[index] != NULL) {
            WaitForSingleObject(handles[index], INFINITE);
            CloseHandle(handles[index]);
        }
    }
}
#else
static void *work_entry(void *argument) {
    perform_work(argument);
    return NULL;
}

static void run_together(host_work *first, host_work *second) {
    pthread_t threads[2];
    CHECK(pthread_create(&threads[0], NULL, work_entry, first) == 0);
    CHECK(pthread_create(&threads[1], NULL, work_entry, second) == 0);
    pthread_join(threads[0], NULL);
    pthread_join(threads[1], NULL);
}
#endif

static int both_together(const scratch *place, host_action alpha_action, host_action beta_action) {
    host_work alpha = {place, "alpha", alpha_action, 0};
    host_work beta = {place, "beta", beta_action, 0};
    run_together(&alpha, &beta);
    return alpha.succeeded && beta.succeeded;
}

static int line_occurrences(const scratch *place) {
    char path[1400];
    in_home(place, ".bashrc", path, sizeof path);
    char *text = read_text(path);
    int count = 0;
    for (const char *cursor = text; cursor != NULL && (cursor = strstr(cursor, path_line)) != NULL; cursor++) {
        count++;
    }
    spisor_memory_release(text);
    return count;
}

static int race_round(const scratch *place) {
    int held_right = both_together(place, APPLY_LINE, APPLY_LINE) && line_occurrences(place) == 1;
    held_right &= both_together(place, REVERSE, REVERSE) && line_occurrences(place) == 0;
    host_work alpha = {place, "alpha", APPLY_LINE, 0};
    perform_work(&alpha);
    held_right &= alpha.succeeded && both_together(place, REVERSE, APPLY_LINE) && line_occurrences(place) == 1;
    host_work beta = {place, "beta", REVERSE, 0};
    perform_work(&beta);
    return held_right && beta.succeeded && line_occurrences(place) == 0;
}

static int listed_host_count(const scratch *place) {
    cJSON *request = cJSON_CreateObject();
    cJSON_AddItemToObject(request, "places", places_for(place));
    registry_result result = registry_call(REGISTRY_LIST, request);
    const cJSON *hosts = cJSON_GetObjectItemCaseSensitive(result.tree, "hosts");
    const cJSON *unreadable = cJSON_GetObjectItemCaseSensitive(result.tree, "unreadable");
    int count = cJSON_GetArraySize(unreadable) == 0 ? cJSON_GetArraySize(hosts) : -1;
    cJSON_Delete(result.tree);
    return count;
}

static void hosts_racing_on_a_shared_line_keep_it_exactly_while_held(void) {
    scratch place;
    fresh_scratch(&place, "racing-line");
    register_host(&place, "alpha");
    register_host(&place, "beta");
    seed_home(&place);
    int rounds_right = 0;
    for (int round = 0; round < RACING_ROUNDS; round++) {
        rounds_right += race_round(&place);
    }
    if (rounds_right != RACING_ROUNDS) {
        fprintf(stderr, "racing hosts: %d of %d rounds kept the line exactly while held\n", rounds_right,
                RACING_ROUNDS);
    }
    CHECK(rounds_right == RACING_ROUNDS);
    home_file_is(&place, ".bashrc", "export A=1\n");
    CHECK(listed_host_count(&place) == 2);
}

static void registering_while_applying_never_drops_a_record(void) {
    scratch place;
    fresh_scratch(&place, "racing-register");
    register_host(&place, "alpha");
    host_work registering = {&place, "alpha", REGISTER_REPEATEDLY, 0};
    host_work applying = {&place, "alpha", APPLY_FILES, 0};
    run_together(&registering, &applying);
    CHECK(registering.succeeded && applying.succeeded);
    CHECK(change_count(&place, "alpha") == RACING_ROUNDS);
}

static int answered_existing(const scratch *place, const char *host, cJSON *change, long expected) {
    answer result = apply_change(place, host, change);
    const cJSON *sequence = cJSON_GetObjectItemCaseSensitive(result.tree, "sequence");
    int answered = result.status == SPISOR_OK &&
                   cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(result.tree, "recorded")) &&
                   cJSON_IsNumber(sequence) && (long)sequence->valuedouble == expected;
    if (!answered) {
        char *text = result.tree == NULL ? NULL : cJSON_PrintUnformatted(result.tree);
        fprintf(stderr, "expected recorded false with sequence %ld, got %s\n", expected, text == NULL ? "" : text);
        spisor_memory_release(text);
    }
    cJSON_Delete(result.tree);
    return answered;
}

static void a_repeated_change_answers_its_record_and_records_nothing(void) {
    scratch place;
    fresh_scratch(&place, "repeat");
    register_host(&place, "alpha");
    write_home_file(&place, ".acme.json", acme_json_before);
    write_home_file(&place, ".bashrc", "# bash\n");
    char *before = snapshot_of(&place);
    CHECK(applied_sequence(&place, "alpha", directory_change(&place, "tools")) == 1);
    CHECK(applied_sequence(&place, "alpha", file_change(&place, "tools/c", "#!/bin/sh\n", 1)) == 2);
    CHECK(applied_sequence(&place, "alpha", json_key_change(&place, "[\"theme\"]", "\"light\"")) == 3);
    CHECK(applied_sequence(&place, "alpha", profile_line_change(&place, ".bashrc", path_line)) == 4);
    char *applied = snapshot_of(&place);
    CHECK(answered_existing(&place, "alpha", directory_change(&place, "tools"), 1));
    CHECK(answered_existing(&place, "alpha", file_change(&place, "tools/c", "#!/bin/sh\n", 1), 2));
    CHECK(answered_existing(&place, "alpha", json_key_change(&place, "[\"theme\"]", "\"light\""), 3));
    CHECK(answered_existing(&place, "alpha", profile_line_change(&place, ".bashrc", path_line), 4));
    CHECK(change_count(&place, "alpha") == 4);
    char *repeated = snapshot_of(&place);
    CHECK(check_text(repeated, applied, "home after the repeats"));
    CHECK(reverse_counts(&place, "alpha", 4, 0));
    char *after = snapshot_of(&place);
    CHECK(check_text(after, before, "home after one reverse"));
    spisor_memory_release(before);
    spisor_memory_release(applied);
    spisor_memory_release(repeated);
    spisor_memory_release(after);
}

static void a_file_asked_for_new_content_is_rewritten_under_its_record(void) {
    scratch place;
    fresh_scratch(&place, "new-content");
    register_host(&place, "alpha");
    register_host(&place, "beta");
    char *before = snapshot_of(&place);
    CHECK(applied_sequence(&place, "alpha", file_change(&place, "shim", "run one\n", 1)) == 1);
    CHECK(answered_existing(&place, "alpha", file_change(&place, "shim", "run two\n", 1), 1));
    CHECK(home_file_is(&place, "shim", "run two\n"));
    CHECK(is_owner_executable(&place, "shim"));
    CHECK(answered_existing(&place, "alpha", file_change(&place, "shim", "run two\n", 1), 1));
    CHECK(home_file_is(&place, "shim", "run two\n"));
    CHECK(change_count(&place, "alpha") == 1);
    CHECK(apply_refused(&place, "beta", file_change(&place, "shim", "run three\n", 1)));
    CHECK(home_file_is(&place, "shim", "run two\n"));
    char path[1400];
    in_home(&place, "shim", path, sizeof path);
    CHECK(remove(path) == 0);
    CHECK(answered_existing(&place, "alpha", file_change(&place, "shim", "run four\n", 1), 1));
    CHECK(home_file_is(&place, "shim", "run four\n"));
    CHECK(reverse_counts(&place, "alpha", 1, 0));
    char *after = snapshot_of(&place);
    CHECK(check_text(after, before, "home after reversing the rewritten file"));
    spisor_memory_release(before);
    spisor_memory_release(after);
}

static void the_c_entry_point_records_like_the_json_one(void) {
    scratch place;
    fresh_scratch(&place, "c-entry");
    register_host(&place, "alpha");
    cJSON *change = directory_change(&place, "bin");
    runtime_changes_outcome outcome = runtime_changes_apply(place.state, "alpha", change);
    CHECK(outcome.answer == RUNTIME_CHANGES_RECORDED && outcome.sequence == 1);
    outcome = runtime_changes_apply(place.state, "alpha", change);
    CHECK(outcome.answer == RUNTIME_CHANGES_UNNEEDED && outcome.sequence == 1);
    cJSON_Delete(change);
    cJSON *taken = file_change(&place, "bin", "x", 0);
    outcome = runtime_changes_apply(place.state, "alpha", taken);
    CHECK(outcome.answer == RUNTIME_CHANGES_REFUSED && outcome.reason[0] != '\0');
    cJSON_Delete(taken);
    CHECK(reverse_counts(&place, "alpha", 1, 0));
    CHECK(!home_entry_exists(&place, "bin"));
}

/** Applies change, which is refused, and expects its fix to be start, relative in the home if it is one, and ending. */
static void expect_fix(const scratch *place, const char *host, cJSON *change, const char *start, const char *relative,
                       const char *ending) {
    char path[1400] = "";
    char expected[2048];
    if (relative != NULL) {
        char written[1400];
        in_home(place, relative, written, sizeof written);
        char *normal = runtime_change_normal_path(written);
        snprintf(path, sizeof path, "%s", normal);
        spisor_memory_release(normal);
    }
    snprintf(expected, sizeof expected, "%s%s%s", start, path, ending);
    answer result = apply_change(place, host, change);
    CHECK(result.status == SPISOR_REFUSED);
    CHECK(check_text(result.fix, expected, "the fix of a refused change"));
    cJSON_Delete(result.tree);
}

static void a_refused_change_says_what_to_do(void) {
    scratch place;
    fresh_scratch(&place, "fixes");
    register_host(&place, "alpha");
    write_home_file(&place, "taken", "a stranger's");
    write_home_file(&place, ".acme.json", "no json");
    expect_fix(&place, "alpha", file_change(&place, "taken", "the host's", 0), "move ", "taken",
               " to another folder, then install again");
    expect_fix(&place, "alpha", directory_change(&place, "taken"), "move ", "taken",
               " to another folder, then install again");
    expect_fix(&place, "alpha", json_key_change(&place, "[\"theme\"]", "\"light\""), "repair ", ".acme.json",
               ", or move it away, then try again");
    expect_fix(&place, "alpha", file_change(&place, "no-such-directory/file", "x", 0), "make sure ",
               "no-such-directory/file", " can be written, then try again");
    expect_fix(&place, "nobody", directory_change(&place, "tools"), "register the host, then make the change again",
               NULL, "");
    CHECK(home_file_is(&place, "taken", "a stranger's"));
}

static void a_link_left_where_a_file_was_is_removed_never_followed(void) {
    scratch place;
    fresh_scratch(&place, "link");
    register_host(&place, "alpha");
    char sentinel[1400];
    char shim[1400];
    snprintf(sentinel, sizeof sentinel, "%s/sentinel", place.directory);
    in_home(&place, "shim", shim, sizeof shim);
    write_text(sentinel, "outside the home");
    CHECK(applied_sequence(&place, "alpha", file_change(&place, "shim", "shim", 0)) == 1);
    CHECK(remove(shim) == 0);
    if (!create_link_or_skip(shim, sentinel)) {
        return;
    }
    CHECK(reverse_counts(&place, "alpha", 1, 0));
    CHECK(!home_entry_exists(&place, "shim"));
    char *kept = read_text(sentinel);
    check_text(kept, "outside the home", "link target");
    spisor_memory_release(kept);
}

/** A home whose `linked` leads to the empty folder `theirs`, by a junction on Windows with is_junction. */
static int start_linked_folder(scratch *place, int is_junction, char link[1400]) {
    char folder[1400];
    fresh_scratch(place, is_junction ? "junction" : "linked-folder");
    register_host(place, "alpha");
    in_home(place, "theirs", folder, sizeof folder);
    in_home(place, "linked", link, 1400);
    CHECK(spisor_make_directories(folder) == SPISOR_OK);
    if (!is_junction) {
        return create_folder_link_or_skip(link, folder);
    }
    link_folder(folder, link);
    return 1;
}

static void a_link_to_a_folder_is_a_folder_the_user_has(int is_junction) {
    scratch place;
    char link[1400];
    if (!start_linked_folder(&place, is_junction, link)) {
        return;
    }
    CHECK(apply_unneeded(&place, "alpha", directory_change(&place, "linked")));
    CHECK(applied_sequence(&place, "alpha", file_change(&place, "linked/made", "the host's", 0)) == 1);
    CHECK(home_file_is(&place, "theirs/made", "the host's"));
    CHECK(reverse_counts(&place, "alpha", 1, 0));
    CHECK(!home_entry_exists(&place, "theirs/made") && home_entry_exists(&place, "theirs"));
    CHECK(remove_folder_link(link));
}

/** The folder a host made is one the user replaced by then, so no other host shares it and nobody takes it away. */
static void a_link_in_the_place_of_a_made_folder_is_the_users(void) {
    scratch place;
    char link[1400];
    fresh_scratch(&place, "folder-now-linked");
    register_host(&place, "alpha");
    register_host(&place, "beta");
    in_home(&place, "tools", link, sizeof link);
    char folder[1400];
    in_home(&place, "theirs", folder, sizeof folder);
    CHECK(applied_sequence(&place, "alpha", directory_change(&place, "tools")) == 1);
    CHECK(rename(link, folder) == 0);
    link_folder(folder, link);
    CHECK(apply_unneeded(&place, "beta", directory_change(&place, "tools")));
    CHECK(reverse_counts(&place, "alpha", 1, 1));
    CHECK(home_entry_exists(&place, "theirs") && remove_folder_link(link));
}

static void a_link_to_no_folder_is_refused(void) {
    scratch place;
    char link[1400];
    char folder[1400];
    if (!start_linked_folder(&place, 0, link)) {
        return;
    }
    in_home(&place, "theirs", folder, sizeof folder);
    CHECK(runtime_remove_empty_directory(folder) == RUNTIME_ENTRY_DONE);
    CHECK(apply_refused(&place, "alpha", directory_change(&place, "linked")));
    write_text(folder, "a file by now");
    CHECK(apply_refused(&place, "alpha", directory_change(&place, "linked")));
    CHECK(remove_folder_link(link));
}

static void a_link_to_a_profile_the_host_created_stays_without_the_line(void) {
    scratch place;
    fresh_scratch(&place, "linked-profile");
    register_host(&place, "alpha");
    char profile[1400];
    char kept[1400];
    in_home(&place, ".zprofile", profile, sizeof profile);
    in_home(&place, "kept-profile", kept, sizeof kept);
    cJSON *change = profile_line_change(&place, ".zprofile", path_line);
    cJSON_AddTrueToObject(change, "create");
    CHECK(applied_sequence(&place, "alpha", change) == 1);
    CHECK(rename(profile, kept) == 0);
    if (!create_link_or_skip(profile, kept)) {
        return;
    }
    CHECK(reverse_counts(&place, "alpha", 1, 0));
    CHECK(is_link(profile));
    home_file_is(&place, "kept-profile", "");
}

static void an_appended_line_is_crlf_only_when_every_line_of_the_profile_is(void) {
    scratch place;
    fresh_scratch(&place, "line-endings");
    register_host(&place, "alpha");
    write_home_file(&place, ".bashrc", "export A=1\nexport B=2\r\nexport C=3\n");
    write_home_file(&place, ".zshrc", "export A=1\r\nexport B=2\r\n");
    char *before = snapshot_of(&place);
    CHECK(applied_sequence(&place, "alpha", profile_line_change(&place, ".bashrc", path_line)) == 1);
    CHECK(applied_sequence(&place, "alpha", profile_line_change(&place, ".zshrc", path_line)) == 2);
    home_file_is(&place, ".bashrc", "export A=1\nexport B=2\r\nexport C=3\nexport PATH=\"/opt/spisor/bin:$PATH\"\n");
    home_file_is(&place, ".zshrc", "export A=1\r\nexport B=2\r\nexport PATH=\"/opt/spisor/bin:$PATH\"\r\n");
    CHECK(reverse_counts(&place, "alpha", 2, 0));
    char *after = snapshot_of(&place);
    check_text(after, before, "home after reversing the lines");
    spisor_memory_release(before);
    spisor_memory_release(after);
}

static cJSON *settings_key_change(const scratch *place, const char *key_json, const char *value_json) {
    cJSON *change = file_named_change("json-key", place, "settings.json");
    cJSON_AddItemToObject(change, "key", cJSON_Parse(key_json));
    cJSON_AddItemToObject(change, "value", cJSON_Parse(value_json));
    return change;
}

static void apply_the_plugin_keys(const scratch *place) {
    CHECK(applied_sequence(place, "alpha",
                           settings_key_change(place, "[\"extraKnownMarketplaces\",\"spisor\"]",
                                               "{\"source\":{\"source\":\"directory\",\"path\":\"/x\"}}")) > 0);
    CHECK(applied_sequence(place, "alpha", settings_key_change(place, "[\"enabledPlugins\",\"spisor@spisor\"]",
                                                               "true")) > 0);
}

/** The probe's hand-formatted settings.json, with ending as its line ending and trailer after the last brace. */
static void odd_settings(char *text, size_t size, const char *ending, const char *trailer) {
    snprintf(text, size,
             "{\"hooks\":{\"SessionStart\":[{\"hooks\":[{\"type\":\"command\",\"command\":\"echo hi\"}]}]},%s"
             "    \"enabledPlugins\": { \"other@market\": true },  \"n\": 1.50, \"u\": \"\\u00e9\" }%s",
             ending, trailer);
}

static void a_hand_formatted_file_keeps_its_bytes_and_comes_back_exactly(const char *ending, const char *trailer,
                                                                         const char *label) {
    scratch place;
    fresh_scratch(&place, "hand-formatted");
    register_host(&place, "alpha");
    char original[512];
    odd_settings(original, sizeof original, ending, trailer);
    write_home_file(&place, "settings.json", original);
    char *before = snapshot_of(&place);
    apply_the_plugin_keys(&place);
    char installed[1024];
    snprintf(installed, sizeof installed,
             "{\"hooks\":{\"SessionStart\":[{\"hooks\":[{\"type\":\"command\",\"command\":\"echo hi\"}]}]},%s"
             "    \"enabledPlugins\": { \"other@market\": true, \"spisor@spisor\": true },  \"n\": 1.50, "
             "\"u\": \"\\u00e9\",\"extraKnownMarketplaces\":{\"spisor\":{\"source\":{\"source\":\"directory\","
             "\"path\":\"/x\"}}} }%s",
             ending, trailer);
    home_file_is(&place, "settings.json", installed);
    CHECK(reverse_counts(&place, "alpha", 2, 0));
    char *after = snapshot_of(&place);
    check_text(after, before, label);
    spisor_memory_release(before);
    spisor_memory_release(after);
}

static void hand_formatted_files_come_back_byte_identical(void) {
    a_hand_formatted_file_keeps_its_bytes_and_comes_back_exactly("\n", "\n", "LF with a trailing newline");
    a_hand_formatted_file_keeps_its_bytes_and_comes_back_exactly("\r\n", "\r\n", "CRLF with a trailing newline");
    a_hand_formatted_file_keeps_its_bytes_and_comes_back_exactly("\n", "", "LF without a trailing newline");
}

static const char *const pretty_settings = "{\r\n"
                                           "    \"theme\": \"dark\",\r\n"
                                           "    \"n\": 1.50,\r\n"
                                           "    \"enabledPlugins\": {\r\n"
                                           "        \"other@market\": true\r\n"
                                           "    }\r\n"
                                           "}";

static void a_pretty_file_takes_the_member_in_its_own_style(void) {
    scratch place;
    fresh_scratch(&place, "pretty-style");
    register_host(&place, "alpha");
    write_home_file(&place, "settings.json", pretty_settings);
    apply_the_plugin_keys(&place);
    home_file_is(&place, "settings.json",
                 "{\r\n    \"theme\": \"dark\",\r\n    \"n\": 1.50,\r\n    \"enabledPlugins\": {\r\n"
                 "        \"other@market\": true,\r\n        \"spisor@spisor\": true\r\n    },\r\n"
                 "    \"extraKnownMarketplaces\": {\r\n        \"spisor\": {\r\n            \"source\": {\r\n"
                 "                \"source\": \"directory\",\r\n                \"path\": \"/x\"\r\n"
                 "            }\r\n        }\r\n    }\r\n}");
    CHECK(reverse_counts(&place, "alpha", 2, 0));
    home_file_is(&place, "settings.json", pretty_settings);
}

static void an_untouched_file_gets_its_exact_bytes_back(void) {
    scratch place;
    fresh_scratch(&place, "exact-bytes");
    register_host(&place, "alpha");
    const char *original = "{\n  \"enabledPlugins\": {  },\n  \"theme\": \"dark\"\n}\n";
    write_home_file(&place, "settings.json", original);
    CHECK(applied_sequence(&place, "alpha", settings_key_change(&place, "[\"enabledPlugins\",\"spisor@spisor\"]",
                                                                "true")) == 1);
    home_file_is(&place, "settings.json",
                 "{\n  \"enabledPlugins\": {  \n    \"spisor@spisor\": true\n  },\n  \"theme\": \"dark\"\n}\n");
    CHECK(reverse_counts(&place, "alpha", 1, 0));
    home_file_is(&place, "settings.json", original);
}

static void a_member_the_user_added_after_ours_survives_the_reverse(void) {
    scratch place;
    fresh_scratch(&place, "user-added");
    register_host(&place, "alpha");
    write_home_file(&place, "settings.json", "{\n  \"n\": 1.50,\n  \"theme\": \"dark\"\n}\n");
    CHECK(applied_sequence(&place, "alpha", settings_key_change(&place, "[\"enabledPlugins\",\"spisor@spisor\"]",
                                                                "true")) == 1);
    CHECK(applied_sequence(&place, "alpha", settings_key_change(&place, "[\"n\"]", "2")) == 2);
    write_home_file(&place, "settings.json",
                    "{\n  \"n\": 2,\n  \"theme\": \"dark\",\n  \"enabledPlugins\": {\n"
                    "    \"spisor@spisor\": true,\n    \"theirs@market\": true\n  },\n  \"u\": \"\\u00e9\"\n}\n");
    CHECK(reverse_counts(&place, "alpha", 2, 0));
    home_file_is(&place, "settings.json",
                 "{\n  \"n\": 1.50,\n  \"theme\": \"dark\",\n  \"enabledPlugins\": {\n"
                 "    \"theirs@market\": true\n  },\n  \"u\": \"\\u00e9\"\n}\n");
}

static void an_emptied_object_the_host_created_goes_with_its_member(void) {
    scratch place;
    fresh_scratch(&place, "emptied");
    register_host(&place, "alpha");
    write_home_file(&place, "settings.json", "{\n  \"n\": 1.50\n}\n");
    CHECK(applied_sequence(&place, "alpha", settings_key_change(&place, "[\"enabledPlugins\",\"spisor@spisor\"]",
                                                                "true")) == 1);
    write_home_file(&place, "settings.json",
                    "{\n  \"mine\": 1,\n  \"n\": 1.50,\n  \"enabledPlugins\": {\n    \"spisor@spisor\": true\n  }\n}\n");
    CHECK(reverse_counts(&place, "alpha", 1, 0));
    home_file_is(&place, "settings.json", "{\n  \"mine\": 1,\n  \"n\": 1.50\n}\n");
}

static void a_value_the_user_changed_is_reported_and_the_file_left(void) {
    scratch place;
    fresh_scratch(&place, "user-changed");
    register_host(&place, "alpha");
    char original[512];
    odd_settings(original, sizeof original, "\n", "\n");
    write_home_file(&place, "settings.json", original);
    apply_the_plugin_keys(&place);
    const char *edited = "{\"enabledPlugins\": { \"spisor@spisor\": false }, \"n\": 1.50}";
    write_home_file(&place, "settings.json", edited);
    cJSON *result = reverse_host(&place, "alpha");
    CHECK(reversed_count(result) == 2 && drift_count(result) == 1);
    cJSON_Delete(result);
    home_file_is(&place, "settings.json", edited);
}

static cJSON *created_settings_key_change(const scratch *place, int create) {
    cJSON *change = settings_key_change(place, "[\"enabledPlugins\",\"spisor@spisor\"]", "true");
    cJSON_AddBoolToObject(change, "create", create);
    return change;
}

static void an_absent_file_is_created_only_when_asked_and_removed_on_reverse(void) {
    scratch place;
    fresh_scratch(&place, "created-json");
    register_host(&place, "alpha");
    char *before = snapshot_of(&place);
    CHECK(apply_refused(&place, "alpha", created_settings_key_change(&place, 0)));
    CHECK(!home_entry_exists(&place, "settings.json"));
    CHECK(applied_sequence(&place, "alpha", created_settings_key_change(&place, 1)) == 1);
    home_file_is(&place, "settings.json", "{\n  \"enabledPlugins\": {\n    \"spisor@spisor\": true\n  }\n}\n");
    CHECK(reverse_counts(&place, "alpha", 1, 0));
    char *after = snapshot_of(&place);
    check_text(after, before, "home after reversing a created json file");
    CHECK(applied_sequence(&place, "alpha", created_settings_key_change(&place, 1)) == 2);
    write_home_file(&place, "settings.json",
                    "{\n  \"enabledPlugins\": {\n    \"spisor@spisor\": true\n  },\n  \"mine\": 1\n}\n");
    CHECK(reverse_counts(&place, "alpha", 1, 0));
    home_file_is(&place, "settings.json", "{\n  \"mine\": 1\n}\n");
    spisor_memory_release(before);
    spisor_memory_release(after);
}

static void a_malformed_settings_file_is_refused_and_untouched(void) {
    scratch place;
    fresh_scratch(&place, "malformed-settings");
    register_host(&place, "alpha");
    const char *broken = "{\n  \"n\": 1.50,\n  \"enabledPlugins\": {\n}\n";
    write_home_file(&place, "settings.json", broken);
    CHECK(apply_refused(&place, "alpha", settings_key_change(&place, "[\"enabledPlugins\",\"spisor@spisor\"]",
                                                             "true")));
    home_file_is(&place, "settings.json", broken);
    CHECK(change_count(&place, "alpha") == 0);
}

int main(void) {
    hand_formatted_files_come_back_byte_identical();
    a_pretty_file_takes_the_member_in_its_own_style();
    an_untouched_file_gets_its_exact_bytes_back();
    a_member_the_user_added_after_ours_survives_the_reverse();
    an_emptied_object_the_host_created_goes_with_its_member();
    a_value_the_user_changed_is_reported_and_the_file_left();
    an_absent_file_is_created_only_when_asked_and_removed_on_reverse();
    a_malformed_settings_file_is_refused_and_untouched();
    each_kind_reverses_to_the_bytes_before();
    a_key_the_user_changed_is_left_and_reported();
    an_interrupted_removal_finishes_and_reverses_nothing_twice();
    a_shared_line_and_directory_stay_until_both_hosts_are_reversed();
    an_unreadable_json_file_is_refused_and_untouched();
    reverse_needs_nothing_but_the_record();
    a_pending_record_is_completed_or_dropped_from_the_disk();
    refusals_change_nothing();
    what_the_user_already_has_is_not_recorded();
    a_sequence_is_never_handed_out_twice();
    two_spellings_of_one_path_are_one_target();
    hosts_racing_on_a_shared_line_keep_it_exactly_while_held();
    registering_while_applying_never_drops_a_record();
    a_repeated_change_answers_its_record_and_records_nothing();
    a_file_asked_for_new_content_is_rewritten_under_its_record();
    the_c_entry_point_records_like_the_json_one();
    a_refused_change_says_what_to_do();
    a_link_left_where_a_file_was_is_removed_never_followed();
    a_link_to_a_folder_is_a_folder_the_user_has(0);
    a_link_to_a_folder_is_a_folder_the_user_has(1);
    a_link_in_the_place_of_a_made_folder_is_the_users();
    a_link_to_no_folder_is_refused();
    a_link_to_a_profile_the_host_created_stays_without_the_line();
    an_appended_line_is_crlf_only_when_every_line_of_the_profile_is();
    return summary_with_links("changes_test");
}
