#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#include <wchar.h>
#include <windows.h>
#define CURRENT_PROCESS_ID _getpid()
#else
#include <unistd.h>
#define CURRENT_PROCESS_ID getpid()
#endif

#include "changes.h"
#include "spisor/allocation.h"
#include "changes_call.h"
#include "check.h"
#include "host_provenance.h"
#include "registry_call.h"
#include "scratch_directory.h"
#include "directory_tree.h"
#include "path_entry.h"
#include "paths.h"
#include "registry.h"
#include "spisor/file.h"
#include "cJSON.h"

typedef struct scratch {
    char directory[1024];
    char home[1100];
    char state[1100];
    char shims[1200];
    char entries[1100];
    int kept_in_place;
} scratch;

typedef changes_result answer;

static void fresh_scratch(scratch *place, const char *label) {
    static int sequence = 0;
    snprintf(place->directory, sizeof place->directory, RUNTIME_SCRATCH_PATH "/path-entry-%d-%d-%s",
             (int)CURRENT_PROCESS_ID, sequence++, label);
    snprintf(place->home, sizeof place->home, "%s/home", place->directory);
    snprintf(place->state, sizeof place->state, "%s/state", place->directory);
    snprintf(place->shims, sizeof place->shims, "%s/bin", place->state);
    snprintf(place->entries, sizeof place->entries, "%s/path-entries", place->directory);
    place->kept_in_place = RUNTIME_HOST_IS_WINDOWS;
    start_empty_directory(place->directory);
    CHECK(spisor_make_directories(place->home) == SPISOR_OK);
    CHECK(spisor_make_directories(place->shims) == SPISOR_OK);
    CHECK(spisor_make_directories(place->entries) == SPISOR_OK);
}

static cJSON *places_for(const scratch *place) {
    cJSON *places = cJSON_CreateObject();
    cJSON_AddStringToObject(places, "state", place->state);
    return places;
}

static void register_host(const scratch *place, const char *id) {
    cJSON *request = cJSON_CreateObject();
    cJSON_AddItemToObject(request, "places", places_for(place));
    cJSON *registration = cJSON_AddObjectToObject(request, "registration");
    cJSON_AddStringToObject(registration, "id", id);
    cJSON_AddStringToObject(registration, "kind", "host");
    cJSON_AddStringToObject(registration, "version", "1.0.0");
    cJSON_AddStringToObject(registration, "home", place->directory);
    add_host_provenance(registration, "npm", "1.0.0", place->directory);
    cJSON_AddBoolToObject(registration, "requiresCommand", 0);
    registry_result result = registry_call(REGISTRY_REGISTER, request);
    CHECK(result.status == SPISOR_OK);
    cJSON_Delete(result.tree);
}

static void register_hosts(const scratch *place) {
    register_host(place, "alpha");
    register_host(place, "beta");
}

static cJSON *path_entry_change(const scratch *place, const char *directory, const char *shell) {
    cJSON *change = cJSON_CreateObject();
    cJSON_AddStringToObject(change, "kind", "path-entry");
    cJSON_AddStringToObject(change, "directory", directory);
    cJSON_AddStringToObject(change, "home", place->home);
    if (place->kept_in_place) {
        cJSON_AddStringToObject(change, "place", place->entries);
    }
    if (shell != NULL) {
        cJSON_AddStringToObject(change, "shell", shell);
    }
    return change;
}

static answer apply_entry_in(const scratch *place, const char *host, const char *directory, const char *shell) {
    return changes_apply_call(place->state, host, path_entry_change(place, directory, shell));
}

static answer apply_entry(const scratch *place, const char *host, const char *directory) {
    return apply_entry_in(place, host, directory, "/bin/bash");
}

static long applied_sequence(const scratch *place, const char *host, const char *directory) {
    answer result = apply_entry(place, host, directory);
    const cJSON *sequence = cJSON_GetObjectItemCaseSensitive(result.tree, "sequence");
    long recorded = result.status == SPISOR_OK &&
                            cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(result.tree, "recorded")) &&
                            cJSON_IsNumber(sequence)
                        ? (long)sequence->valuedouble
                        : -1;
    if (recorded < 0) {
        char *text = result.tree == NULL ? NULL : cJSON_PrintUnformatted(result.tree);
        fprintf(stderr, "apply did not record: status %d %s %s\n", (int)result.status, result.detail,
                text == NULL ? "" : text);
        spisor_memory_release(text);
    }
    cJSON_Delete(result.tree);
    return recorded;
}

static int apply_unneeded(const scratch *place, const char *host, const char *directory) {
    answer result = apply_entry(place, host, directory);
    int unneeded = result.status == SPISOR_OK &&
                   cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(result.tree, "recorded"));
    cJSON_Delete(result.tree);
    return unneeded;
}

static int answered_existing(const scratch *place, const char *host, const char *directory, long expected) {
    answer result = apply_entry(place, host, directory);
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

static int apply_malformed(const scratch *place, const char *host, const char *directory) {
    answer result = apply_entry(place, host, directory);
    int refused = result.status == SPISOR_MALFORMED && result.detail[0] != '\0';
    cJSON_Delete(result.tree);
    return refused;
}

static int reverse_counts(const scratch *place, const char *host, int expected_reversed, int expected_drifted) {
    answer result = changes_reverse_call(place->state, host);
    const cJSON *reversed = cJSON_GetObjectItemCaseSensitive(result.tree, "reversed");
    const cJSON *drifted = cJSON_GetObjectItemCaseSensitive(result.tree, "drifted");
    int matches = result.status == SPISOR_OK && cJSON_IsNumber(reversed) &&
                  reversed->valueint == expected_reversed && cJSON_IsArray(drifted) &&
                  cJSON_GetArraySize(drifted) == expected_drifted;
    if (!matches) {
        char *text = result.tree == NULL ? NULL : cJSON_PrintUnformatted(result.tree);
        fprintf(stderr, "reverse of %s: expected %d reversed and %d drifted, got status %d %s\n", host,
                expected_reversed, expected_drifted, (int)result.status, text == NULL ? "" : text);
        spisor_memory_release(text);
    }
    cJSON_Delete(result.tree);
    return matches;
}

static int change_count(const scratch *place, const char *host) {
    cJSON *registration = NULL;
    CHECK(runtime_registry_load(place->state, host, &registration) == RUNTIME_REGISTRY_OK);
    const cJSON *changes = cJSON_GetObjectItemCaseSensitive(registration, "changes");
    int count = cJSON_IsArray(changes) ? cJSON_GetArraySize(changes) : 0;
    cJSON_Delete(registration);
    return count;
}

static void refusals_record_nothing(const scratch *place) {
    CHECK(apply_malformed(place, "alpha", "relative/bin"));
    char directory[1400];
#ifdef _WIN32
    snprintf(directory, sizeof directory, "%s/a;b", place->state);
    CHECK(apply_malformed(place, "alpha", directory));
    snprintf(directory, sizeof directory, "%s/%%TEMP%%", place->state);
    CHECK(apply_malformed(place, "alpha", directory));
#else
    snprintf(directory, sizeof directory, "%s/b$in", place->state);
    CHECK(apply_malformed(place, "alpha", directory));
    snprintf(directory, sizeof directory, "%s/a:b", place->state);
    CHECK(apply_malformed(place, "alpha", directory));
    snprintf(directory, sizeof directory, "%s/a\"b", place->state);
    CHECK(apply_malformed(place, "alpha", directory));
#endif
    CHECK(change_count(place, "alpha") == 0);
}

static void a_relative_place_is_refused_and_records_nothing(void) {
    scratch place;
    fresh_scratch(&place, "relative-place");
    register_hosts(&place);
    cJSON *change = path_entry_change(&place, place.shims, "/bin/bash");
    cJSON_DeleteItemFromObjectCaseSensitive(change, "place");
    cJSON_AddStringToObject(change, "place", "relative/entries");
    answer result = changes_apply_call(place.state, "alpha", change);
    CHECK(result.status == SPISOR_MALFORMED && strstr(result.detail, "place") != NULL);
    cJSON_Delete(result.tree);
    CHECK(change_count(&place, "alpha") == 0);
}

#ifdef _WIN32

#define ENVIRONMENT_KEY L"Environment"
#define READ_FLAGS (RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND)

typedef struct registry_text {
    wchar_t text[8192];
    DWORD type;
    int present;
} registry_text;

static void read_user_path(registry_text *value) {
    DWORD size = sizeof value->text;
    value->type = 0;
    value->text[0] = L'\0';
    LSTATUS status =
        RegGetValueW(HKEY_CURRENT_USER, ENVIRONMENT_KEY, L"Path", READ_FLAGS, &value->type, value->text, &size);
    value->present = status == ERROR_SUCCESS;
    CHECK(status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND);
}

static void path_file(const scratch *place, char *file, size_t size) {
    snprintf(file, size, "%s/Path", place->entries);
}

static void set_path_text(const scratch *place, const char *text) {
    char file[1200];
    path_file(place, file, sizeof file);
    CHECK(spisor_replace_file(file, (const uint8_t *)text, strlen(text)) == SPISOR_OK);
}

/** Whether the place keeps the Path text expected; a NULL expected means it keeps none. */
static int path_text_is(const scratch *place, const char *expected) {
    char file[1200];
    path_file(place, file, sizeof file);
    if (expected == NULL) {
        int absent = runtime_probe_entry(file) == RUNTIME_ENTRY_MISSING;
        if (!absent) {
            fprintf(stderr, "expected no Path file at %s\n", file);
            check_failures++;
        }
        return absent;
    }
    size_t length = 0;
    char *actual = (char *)spisor_read_file_reporting(file, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    int same = check_text(actual, expected, "the place's Path");
    spisor_memory_release(actual);
    return same;
}

/** The directory as runtime stores it: backslashes. */
static void stored_form(const char *directory, char *stored, size_t size) {
    snprintf(stored, size, "%s", directory);
    for (char *character = stored; *character != '\0'; character++) {
        *character = *character == '/' ? '\\' : *character;
    }
}

/** The same directory spelled another way: upper case, forward slashes and a trailing slash. */
static void other_spelling(const char *directory, char *variant, size_t size) {
    snprintf(variant, size, "%s/", directory);
    for (char *character = variant; *character != '\0'; character++) {
        *character = (char)toupper((unsigned char)*character);
    }
}

static void two_hosts_keep_the_directory_until_the_last_is_reversed(void) {
    scratch place;
    fresh_scratch(&place, "two-hosts");
    register_hosts(&place);
    const char *before = "%USERPROFILE%\\spisor-test-tools;C:\\Other";
    set_path_text(&place, before);
    char entry[1400];
    stored_form(place.shims, entry, sizeof entry);
    char with_entry[4096];
    snprintf(with_entry, sizeof with_entry, "%s;%s", before, entry);
    char variant[1400];
    other_spelling(place.shims, variant, sizeof variant);

    CHECK(applied_sequence(&place, "alpha", place.shims) == 1);
    CHECK(path_text_is(&place, with_entry));
    CHECK(applied_sequence(&place, "beta", variant) == 1);
    CHECK(path_text_is(&place, with_entry));
    CHECK(reverse_counts(&place, "alpha", 1, 0));
    CHECK(path_text_is(&place, with_entry));
    CHECK(reverse_counts(&place, "beta", 1, 0));
    CHECK(path_text_is(&place, before));
}

static void an_entry_the_user_had_is_never_removed(void) {
    scratch place;
    fresh_scratch(&place, "user-had");
    register_hosts(&place);
    char entry[1400];
    stored_form(place.shims, entry, sizeof entry);
    char users[4096];
    snprintf(users, sizeof users, "C:\\Other;%s", _strupr(entry));
    set_path_text(&place, users);
    CHECK(apply_unneeded(&place, "alpha", place.shims));
    CHECK(change_count(&place, "alpha") == 0);
    CHECK(reverse_counts(&place, "alpha", 0, 0));
    CHECK(path_text_is(&place, users));
}

/** A link of the user's that leads to the folder has it on the PATH already. */
static void an_entry_the_user_had_through_a_link_is_enough(void) {
    scratch place;
    char link[1400];
    char command[3000];
    fresh_scratch(&place, "user-link");
    register_hosts(&place);
    CHECK(spisor_make_directories(place.shims) == SPISOR_OK);
    snprintf(link, sizeof link, "%s-link", place.shims);
    snprintf(command, sizeof command, "mklink /J \"%s\" \"%s\" >NUL", link, place.shims);
    for (char *at = strchr(command, '"'); *at != '\0'; at++) {
        *at = *at == '/' ? '\\' : *at;
    }
    CHECK(system(command) == 0);
    set_path_text(&place, link);
    CHECK(apply_unneeded(&place, "alpha", place.shims));
    CHECK(path_text_is(&place, link));
}

/** Windows reads the user's entry with its variables filled in, and what is written back keeps them as they are. */
static void an_entry_the_user_wrote_with_a_variable_is_enough(void) {
    static const char users[] = "%SPISOR_TEST_FOLDER%\\bin;C:\\Other";
    scratch place;
    char other[1400];
    char entry[1400];
    char with_other[4096];
    fresh_scratch(&place, "user-variable");
    register_hosts(&place);
    CHECK(SetEnvironmentVariableA("SPISOR_TEST_FOLDER", place.state));
    set_path_text(&place, users);
    CHECK(apply_unneeded(&place, "alpha", place.shims));
    CHECK(path_text_is(&place, users));
    snprintf(other, sizeof other, "%s-other", place.shims);
    stored_form(other, entry, sizeof entry);
    snprintf(with_other, sizeof with_other, "%s;%s", users, entry);
    CHECK(applied_sequence(&place, "alpha", other) == 1);
    CHECK(path_text_is(&place, with_other));
    CHECK(reverse_counts(&place, "alpha", 1, 0));
    CHECK(path_text_is(&place, users));
    CHECK(SetEnvironmentVariableA("SPISOR_TEST_FOLDER", NULL));
}

static void an_absent_path_is_created_and_removed_again(void) {
    scratch place;
    fresh_scratch(&place, "absent");
    register_hosts(&place);
    char entry[1400];
    stored_form(place.shims, entry, sizeof entry);
    CHECK(applied_sequence(&place, "alpha", place.shims) == 1);
    CHECK(path_text_is(&place, entry));
    CHECK(reverse_counts(&place, "alpha", 1, 0));
    CHECK(path_text_is(&place, NULL));
}

static void only_the_exact_entry_leaves_when_the_user_appended_after_it(void) {
    scratch place;
    fresh_scratch(&place, "appended");
    register_hosts(&place);
    set_path_text(&place, "C:\\Other;");
    char entry[1400];
    stored_form(place.shims, entry, sizeof entry);
    CHECK(applied_sequence(&place, "alpha", place.shims) == 1);
    char appended[4096];
    snprintf(appended, sizeof appended, "C:\\Other;%s", entry);
    CHECK(path_text_is(&place, appended));
    char users[4200];
    snprintf(users, sizeof users, "%s;C:\\Later", appended);
    set_path_text(&place, users);
    CHECK(reverse_counts(&place, "alpha", 1, 0));
    CHECK(path_text_is(&place, "C:\\Other;C:\\Later"));
}

static void a_repeated_apply_records_nothing(void) {
    scratch place;
    fresh_scratch(&place, "repeat");
    register_hosts(&place);
    const char *before = "C:\\Other";
    set_path_text(&place, before);
    char entry[1400];
    stored_form(place.shims, entry, sizeof entry);
    char with_entry[4096];
    snprintf(with_entry, sizeof with_entry, "%s;%s", before, entry);
    CHECK(applied_sequence(&place, "alpha", place.shims) == 1);
    CHECK(answered_existing(&place, "alpha", place.shims, 1));
    CHECK(answered_existing(&place, "alpha", place.shims, 1));
    CHECK(change_count(&place, "alpha") == 1);
    CHECK(path_text_is(&place, with_entry));
    CHECK(reverse_counts(&place, "alpha", 1, 0));
    CHECK(path_text_is(&place, before));
}

static void windows_refusals_record_nothing(void) {
    scratch place;
    fresh_scratch(&place, "refusals");
    register_hosts(&place);
    refusals_record_nothing(&place);
    CHECK(path_text_is(&place, NULL));
}

/** The user's own Path is the default no test may write, so a test build refuses it and says how to move it. */
static void a_test_build_never_reaches_the_user_s_path(void) {
    scratch place;
    fresh_scratch(&place, "user-path");
    register_hosts(&place);
    place.kept_in_place = 0;
    answer result = apply_entry(&place, "alpha", place.shims);
    CHECK(result.status != SPISOR_OK && strstr(result.detail, "SPISOR_PATH_ENTRIES") != NULL);
    cJSON_Delete(result.tree);
    CHECK(change_count(&place, "alpha") == 0);
}

int main(void) {
    registry_text real_before;
    read_user_path(&real_before);
    two_hosts_keep_the_directory_until_the_last_is_reversed();
    an_entry_the_user_had_is_never_removed();
    an_entry_the_user_had_through_a_link_is_enough();
    an_entry_the_user_wrote_with_a_variable_is_enough();
    an_absent_path_is_created_and_removed_again();
    only_the_exact_entry_leaves_when_the_user_appended_after_it();
    a_repeated_apply_records_nothing();
    windows_refusals_record_nothing();
    a_relative_place_is_refused_and_records_nothing();
    a_test_build_never_reaches_the_user_s_path();
    registry_text real_after;
    read_user_path(&real_after);
    CHECK(real_before.present == real_after.present && real_before.type == real_after.type &&
          wcscmp(real_before.text, real_after.text) == 0);
    return check_summary("path_entry_test");
}

#else

/** 1 on macOS, where the login profile .zprofile is created beside the profiles a test writes. */
#define LOGIN_CREATED RUNTIME_HOST_IS_MACOS

static void in_home(const scratch *place, const char *relative, char *path, size_t size) {
    snprintf(path, size, "%s/%s", place->home, relative);
}

static void write_home_file(const scratch *place, const char *relative, const char *text) {
    char path[1400];
    in_home(place, relative, path, sizeof path);
    CHECK(spisor_replace_file(path, (const uint8_t *)text, strlen(text)) == SPISOR_OK);
}

static int home_file_is(const scratch *place, const char *relative, const char *expected) {
    char path[1400];
    in_home(place, relative, path, sizeof path);
    size_t length = 0;
    char *actual = (char *)spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    int same = check_text(actual, expected, relative);
    spisor_memory_release(actual);
    return same;
}

static int home_entry_exists(const scratch *place, const char *relative) {
    char path[1400];
    in_home(place, relative, path, sizeof path);
    return runtime_probe_entry(path) != RUNTIME_ENTRY_MISSING;
}

static void export_line(const char *directory, char *line, size_t size) {
    snprintf(line, size, "export PATH=\"%s:$PATH\"", directory);
}

static void with_line(const char *before, const char *directory, char *after, size_t size) {
    char line[1500];
    export_line(directory, line, sizeof line);
    snprintf(after, size, "%s%s%s\n", before, before[0] != '\0' && before[strlen(before) - 1] != '\n' ? "\n" : "",
             line);
}

static int is_kind(const cJSON *entry, const char *kind) {
    const char *actual = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "kind"));
    return actual != NULL && strcmp(actual, kind) == 0;
}

static int children_point_at_their_parent(const scratch *place, const char *host, int expected_children) {
    cJSON *registration = NULL;
    CHECK(runtime_registry_load(place->state, host, &registration) == RUNTIME_REGISTRY_OK);
    const cJSON *changes = cJSON_GetObjectItemCaseSensitive(registration, "changes");
    const cJSON *parent = cJSON_GetArrayItem(changes, 0);
    int matches = cJSON_GetArraySize(changes) == expected_children + 1 && is_kind(parent, "path-entry");
    for (int index = 1; matches && index <= expected_children; index++) {
        const cJSON *child = cJSON_GetArrayItem(changes, index);
        const cJSON *pointer = cJSON_GetObjectItemCaseSensitive(child, "parent");
        matches = is_kind(child, "profile-line") && cJSON_IsNumber(pointer) &&
                  pointer->valuedouble == cJSON_GetObjectItemCaseSensitive(parent, "sequence")->valuedouble;
    }
    cJSON_Delete(registration);
    return matches;
}

static void two_hosts_keep_the_directory_until_the_last_is_reversed(void) {
    scratch place;
    fresh_scratch(&place, "two-hosts");
    register_hosts(&place);
    const char *profile_before = "# profile\n";
    const char *bashrc_before = "alias ll='ls -l'";
    write_home_file(&place, ".profile", profile_before);
    write_home_file(&place, ".bashrc", bashrc_before);
    char profile_after[2048];
    char bashrc_after[2048];
    with_line(profile_before, place.shims, profile_after, sizeof profile_after);
    with_line(bashrc_before, place.shims, bashrc_after, sizeof bashrc_after);
    char variant[1400];
    snprintf(variant, sizeof variant, "%s/", place.shims);

    CHECK(applied_sequence(&place, "alpha", place.shims) == 1);
    CHECK(children_point_at_their_parent(&place, "alpha", 2 + LOGIN_CREATED));
    CHECK(home_file_is(&place, ".profile", profile_after));
    CHECK(home_file_is(&place, ".bashrc", bashrc_after));
    CHECK(!home_entry_exists(&place, ".zshrc"));
    CHECK(applied_sequence(&place, "beta", variant) == 1);
    CHECK(home_file_is(&place, ".profile", profile_after));
    CHECK(home_file_is(&place, ".bashrc", bashrc_after));
    CHECK(reverse_counts(&place, "alpha", 3 + LOGIN_CREATED, 0));
    CHECK(home_file_is(&place, ".profile", profile_after));
    CHECK(home_file_is(&place, ".bashrc", bashrc_after));
    CHECK(reverse_counts(&place, "beta", 3 + LOGIN_CREATED, 0));
    CHECK(home_file_is(&place, ".profile", profile_before));
    CHECK(home_file_is(&place, ".bashrc", bashrc_before));
    CHECK(!home_entry_exists(&place, ".zshrc"));
    CHECK(!home_entry_exists(&place, ".zprofile"));
}

static void a_line_the_user_had_is_never_removed(void) {
    scratch place;
    fresh_scratch(&place, "user-had");
    register_hosts(&place);
    char users[2048];
    with_line("", place.shims, users, sizeof users);
    write_home_file(&place, ".bashrc", users);
    write_home_file(&place, ".profile", "# profile\n");
    CHECK(applied_sequence(&place, "alpha", place.shims) == 1);
    CHECK(children_point_at_their_parent(&place, "alpha", 1 + LOGIN_CREATED));
    CHECK(reverse_counts(&place, "alpha", 2 + LOGIN_CREATED, 0));
    CHECK(home_file_is(&place, ".bashrc", users));
    CHECK(home_file_is(&place, ".profile", "# profile\n"));

    write_home_file(&place, ".profile", users);
    if (LOGIN_CREATED) {
        write_home_file(&place, ".zprofile", users);
    }
    CHECK(apply_unneeded(&place, "beta", place.shims));
    CHECK(change_count(&place, "beta") == 0);
    CHECK(home_file_is(&place, ".profile", users));
}

static void a_repeated_apply_adds_only_a_profile_new_since(void) {
    scratch place;
    fresh_scratch(&place, "repeat");
    register_hosts(&place);
    write_home_file(&place, ".profile", "# profile\n");
    char profile_after[2048];
    with_line("# profile\n", place.shims, profile_after, sizeof profile_after);
    CHECK(applied_sequence(&place, "alpha", place.shims) == 1);
    CHECK(answered_existing(&place, "alpha", place.shims, 1));
    CHECK(change_count(&place, "alpha") == 2 + LOGIN_CREATED);

    write_home_file(&place, ".zshrc", "# zsh\n");
    char zshrc_after[2048];
    with_line("# zsh\n", place.shims, zshrc_after, sizeof zshrc_after);
    CHECK(applied_sequence(&place, "alpha", place.shims) == 1);
    CHECK(change_count(&place, "alpha") == 3 + LOGIN_CREATED);
    CHECK(answered_existing(&place, "alpha", place.shims, 1));
    CHECK(change_count(&place, "alpha") == 3 + LOGIN_CREATED);
    CHECK(home_file_is(&place, ".profile", profile_after));
    CHECK(home_file_is(&place, ".zshrc", zshrc_after));
    CHECK(reverse_counts(&place, "alpha", 3 + LOGIN_CREATED, 0));
    CHECK(home_file_is(&place, ".profile", "# profile\n"));
    CHECK(home_file_is(&place, ".zshrc", "# zsh\n"));
}

static void the_login_profile_follows_the_shell_and_the_os(void) {
    CHECK(check_text(runtime_path_entry_login_profile(NULL, 1), ".zprofile", "no shell on macOS"));
    CHECK(check_text(runtime_path_entry_login_profile("/bin/bash", 1), ".zprofile", "bash on macOS"));
    CHECK(check_text(runtime_path_entry_login_profile("/bin/zsh", 0), ".zprofile", "zsh on Linux"));
    CHECK(check_text(runtime_path_entry_login_profile("/usr/local/bin/zsh", 0), ".zprofile", "a zsh elsewhere"));
    CHECK(check_text(runtime_path_entry_login_profile("/bin/bash", 0), ".profile", "bash on Linux"));
    CHECK(check_text(runtime_path_entry_login_profile(NULL, 0), ".profile", "no shell on Linux"));
}

static int applied_in(const scratch *place, const char *host, const char *shell) {
    answer result = apply_entry_in(place, host, place->shims, shell);
    int recorded = result.status == SPISOR_OK &&
                   cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(result.tree, "recorded"));
    if (!recorded) {
        char *text = result.tree == NULL ? NULL : cJSON_PrintUnformatted(result.tree);
        fprintf(stderr, "apply with shell %s did not record: %s\n", shell == NULL ? "(none)" : shell,
                text == NULL ? "" : text);
        spisor_memory_release(text);
    }
    cJSON_Delete(result.tree);
    return recorded;
}

static void only_line(const scratch *place, char *text, size_t size) {
    with_line("", place->shims, text, size);
}

/** zsh as the passed shell takes the macOS rule on every OS, so every runner checks it. */
static void an_empty_home_on_macos_rules_gets_a_zprofile_and_loses_it(void) {
    scratch place;
    fresh_scratch(&place, "zprofile");
    register_hosts(&place);
    char expected[2048];
    only_line(&place, expected, sizeof expected);
    CHECK(applied_in(&place, "alpha", "/bin/zsh"));
    CHECK(home_file_is(&place, ".zprofile", expected));
    CHECK(!home_entry_exists(&place, ".profile"));
    CHECK(reverse_counts(&place, "alpha", 2, 0));
    CHECK(!home_entry_exists(&place, ".zprofile"));
}

static void an_empty_home_with_bash_gets_the_login_profile(void) {
    scratch place;
    fresh_scratch(&place, "bash-login");
    register_hosts(&place);
    const char *login = RUNTIME_HOST_IS_MACOS ? ".zprofile" : ".profile";
    const char *other = RUNTIME_HOST_IS_MACOS ? ".profile" : ".zprofile";
    char expected[2048];
    only_line(&place, expected, sizeof expected);
    CHECK(applied_in(&place, "alpha", "/bin/bash"));
    CHECK(home_file_is(&place, login, expected));
    CHECK(!home_entry_exists(&place, other));
    CHECK(!home_entry_exists(&place, ".bashrc"));
    CHECK(reverse_counts(&place, "alpha", 2, 0));
    CHECK(!home_entry_exists(&place, login));
}

static void a_created_profile_the_user_added_to_survives_reversal(void) {
    scratch place;
    fresh_scratch(&place, "user-added-to");
    register_hosts(&place);
    char line_only[2048];
    char with_user[2200];
    only_line(&place, line_only, sizeof line_only);
    snprintf(with_user, sizeof with_user, "%salias ll='ls -l'\n", line_only);
    CHECK(applied_in(&place, "alpha", "/bin/zsh"));
    write_home_file(&place, ".zprofile", with_user);
    CHECK(reverse_counts(&place, "alpha", 2, 0));
    CHECK(home_file_is(&place, ".zprofile", "alias ll='ls -l'\n"));
}

static void a_created_zprofile_stays_until_the_last_host_goes(void) {
    scratch place;
    fresh_scratch(&place, "zprofile-shared");
    register_hosts(&place);
    char expected[2048];
    only_line(&place, expected, sizeof expected);
    CHECK(applied_in(&place, "alpha", "/bin/zsh"));
    CHECK(applied_in(&place, "beta", "/bin/zsh"));
    CHECK(home_file_is(&place, ".zprofile", expected));
    CHECK(reverse_counts(&place, "alpha", 2, 0));
    CHECK(home_file_is(&place, ".zprofile", expected));
    CHECK(reverse_counts(&place, "beta", 2, 0));
    CHECK(!home_entry_exists(&place, ".zprofile"));
}

static void in_entries(const scratch *place, const char *relative, char *path, size_t size) {
    snprintf(path, size, "%s/%s", place->entries, relative);
}

static int entries_file_is(const scratch *place, const char *relative, const char *expected) {
    char path[1400];
    in_entries(place, relative, path, sizeof path);
    size_t length = 0;
    char *actual = (char *)spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    int same = check_text(actual, expected, relative);
    spisor_memory_release(actual);
    return same;
}

static int entries_entry_exists(const scratch *place, const char *relative) {
    char path[1400];
    in_entries(place, relative, path, sizeof path);
    return runtime_probe_entry(path) != RUNTIME_ENTRY_MISSING;
}

static void a_place_takes_the_profile_lines_in_place_of_the_home(void) {
    scratch place;
    fresh_scratch(&place, "place");
    register_hosts(&place);
    place.kept_in_place = 1;
    write_home_file(&place, ".profile", "# profile\n");
    write_home_file(&place, ".bashrc", "# bash\n");
    const char *login = RUNTIME_HOST_IS_MACOS ? ".zprofile" : ".profile";
    char expected[2048];
    only_line(&place, expected, sizeof expected);
    CHECK(applied_in(&place, "alpha", "/bin/bash"));
    CHECK(entries_file_is(&place, login, expected));
    CHECK(!entries_entry_exists(&place, ".bashrc"));
    CHECK(home_file_is(&place, ".profile", "# profile\n"));
    CHECK(home_file_is(&place, ".bashrc", "# bash\n"));
    CHECK(!home_entry_exists(&place, ".zprofile"));
    CHECK(reverse_counts(&place, "alpha", 2, 0));
    CHECK(!entries_entry_exists(&place, login));
}

static void posix_refusals_record_nothing(void) {
    scratch place;
    fresh_scratch(&place, "refusals");
    register_hosts(&place);
    write_home_file(&place, ".profile", "# profile\n");
    refusals_record_nothing(&place);
    CHECK(home_file_is(&place, ".profile", "# profile\n"));
}

int main(void) {
    two_hosts_keep_the_directory_until_the_last_is_reversed();
    a_line_the_user_had_is_never_removed();
    a_repeated_apply_adds_only_a_profile_new_since();
    the_login_profile_follows_the_shell_and_the_os();
    an_empty_home_on_macos_rules_gets_a_zprofile_and_loses_it();
    an_empty_home_with_bash_gets_the_login_profile();
    a_created_profile_the_user_added_to_survives_reversal();
    a_created_zprofile_stays_until_the_last_host_goes();
    posix_refusals_record_nothing();
    a_relative_place_is_refused_and_records_nothing();
    a_place_takes_the_profile_lines_in_place_of_the_home();
    return check_summary("path_entry_test");
}

#endif
