#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <string.h>

#include "check.h"
#include "file_age.h"
#include "runtime_testing_fixture.h"
#include "spisor/allocation.h"
#include "spisor/json_allocation.h"

#define LATER_MILLISECONDS 1893456000000.0

static char user[1200];
static char local[1200];
static char portable[1200];
static char state[1200];
static char cache[1200];
static char secrets[1200];
static char outside[1200];

static runtime_variable environment[8];

/** A parent holding every place apart, each overridden, so nothing reads the real user's own. */
static void start_places(const char *label) {
    start_parent(label);
    snprintf(user, sizeof user, "%s/user", parent);
    snprintf(local, sizeof local, "%s/local", parent);
    snprintf(portable, sizeof portable, "%s/portable", parent);
    snprintf(state, sizeof state, "%s/state", parent);
    snprintf(cache, sizeof cache, "%s/cache", parent);
    snprintf(secrets, sizeof secrets, "%s/secrets", parent);
    snprintf(outside, sizeof outside, "%s/outside", parent);
    const runtime_variable variables[8] = {{"HOME", user},          {"USERPROFILE", user},  {"LOCALAPPDATA", local},
                                           {"SPISOR_HOME", portable}, {"SPISOR_STATE", state}, {"SPISOR_CACHE", cache},
                                           {"SPISOR_SECRETS", secrets}, {"XDG_STATE_HOME", local}};
    memcpy(environment, variables, sizeof variables);
}

static void written(const char *place, const char *relative, const char *text) {
    char path[1400];
    char folder[1400];
    snprintf(path, sizeof path, "%s/%s", place, relative);
    snprintf(folder, sizeof folder, "%s", path);
    *strrchr(folder, '/') = '\0';
    CHECK(spisor_make_directories(folder) == SPISOR_OK);
    write_text(path, text);
}

/** The snapshot as one text, a line an entry, so two can be compared whole. */
static char *snapshot(void) {
    runtime_testing_real_places_argument argument = SPISOR_INIT(runtime_testing_real_places_argument);
    runtime_testing_places_snapshot_answer answer = SPISOR_INIT(runtime_testing_places_snapshot_answer);
    size_t length = 1;
    char *text;
    argument.environment = environment;
    argument.environment_count = sizeof environment / sizeof environment[0];
    CHECK(testing()->places_snapshot(NULL, &argument, &answer, NULL) == SPISOR_OK);
    for (size_t index = 0; index < answer.entry_count; index++) {
        length += strlen(answer.entries[index].path) + 100;
    }
    text = spisor_memory_allocate(length);
    CHECK(text != NULL);
    text[0] = '\0';
    for (size_t index = 0; index < answer.entry_count; index++) {
        const runtime_testing_snapshot_entry *entry = &answer.entries[index];
        size_t used = strlen(text);
        snprintf(text + used, length - used, "%s %s %llu\n", entry->path,
                 entry->sha256 == NULL ? "folder" : entry->sha256, (unsigned long long)entry->size);
    }
    testing()->release_places_snapshot_answer(NULL, &answer);
    return text;
}

static void expect_same(const char *before, const char *label) {
    char *after = snapshot();
    if (strcmp(before, after) != 0) {
        fprintf(stderr, "%s: the snapshot changed\nbefore:\n%safter:\n%s", label, before, after);
        CHECK(0);
    }
    spisor_memory_release(after);
}

static void expect_changed(const char *before, const char *label) {
    char *after = snapshot();
    if (strcmp(before, after) == 0) {
        fprintf(stderr, "%s: the snapshot did not change\n", label);
        CHECK(0);
    }
    spisor_memory_release(after);
}

static void start_with_accounts(const char *label) {
    start_places(label);
    written(state, "accounts.json", "{}");
    written(state, "logs/2026-11-25/host-10-00-00.log", "started");
}

static void a_rewrite_of_the_same_bytes_at_a_later_time_reads_as_unchanged(void) {
    char *before;
    char path[1400];
    start_with_accounts("same-bytes");
    before = snapshot();
    written(state, "accounts.json", "{}");
    snprintf(path, sizeof path, "%s/accounts.json", state);
    set_modified(path, LATER_MILLISECONDS);
    set_modified(state, LATER_MILLISECONDS);
    expect_same(before, "a rewrite of the same bytes");
    spisor_memory_release(before);
    finish_parent();
}

static void what_every_live_run_writes_reads_as_unchanged(void) {
    char *before;
    start_with_accounts("live-run");
    before = snapshot();
    written(state, "logs/2026-11-25/host-10-00-00.log", "started and served");
    written(state, "logs/2026-11-25/host-11-00-00.log", "started");
    written(state, "processes/test-host.json", "{\"pid\":1}");
    written(state, ".settings.lock", "");
    expect_same(before, "logs, process records and locks");
    spisor_memory_release(before);
    finish_parent();
}

static void a_file_whose_bytes_changed_at_the_same_size_is_seen(void) {
    char *before;
    start_with_accounts("same-size");
    before = snapshot();
    written(state, "accounts.json", "[]");
    expect_changed(before, "bytes changed at the same size");
    spisor_memory_release(before);
    finish_parent();
}

static void a_folder_or_a_file_that_appeared_is_seen(void) {
    char *before;
    char *with_folder;
    char folder[1400];
    start_with_accounts("appeared");
    before = snapshot();
    snprintf(folder, sizeof folder, "%s/bundles", cache);
    CHECK(spisor_make_directories(folder) == SPISOR_OK);
    expect_changed(before, "a folder appeared");
    with_folder = snapshot();
    written(cache, "bundles/plugin.js", "export default {}");
    expect_changed(with_folder, "a file appeared");
    spisor_memory_release(with_folder);
    spisor_memory_release(before);
    finish_parent();
}

static void every_place_and_the_secrets_file_are_looked_at_and_nothing_else(void) {
    const char *const places[3] = {portable, state, cache};
    char *before;
    start_with_accounts("every-place");
    for (size_t index = 0; index < 3; index++) {
        before = snapshot();
        written(places[index], "plugins/a/settings.json", "{}");
        expect_changed(before, "a file in a place");
        spisor_memory_release(before);
    }
    before = snapshot();
    written(secrets, "secrets.json", "{}");
    expect_changed(before, "the secrets file");
    spisor_memory_release(before);
    before = snapshot();
    written(outside, "elsewhere.json", "{}");
    written(user, "elsewhere.json", "{}");
    expect_same(before, "a file outside every place");
    spisor_memory_release(before);
    finish_parent();
}

static void a_short_argument_is_refused(void) {
    runtime_testing_real_places_argument argument = SPISOR_INIT(runtime_testing_real_places_argument);
    runtime_testing_places_snapshot_answer answer = SPISOR_INIT(runtime_testing_places_snapshot_answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.size = sizeof argument.size;
    CHECK(testing()->places_snapshot(NULL, &argument, &answer, &refusal) == SPISOR_MALFORMED);
    CHECK(answer.entry_count == 0 && answer.storage == NULL);
    testing()->release_refusal(NULL, &refusal);
}

int main(void) {
    spisor_json_use_library_allocator();
    a_rewrite_of_the_same_bytes_at_a_later_time_reads_as_unchanged();
    what_every_live_run_writes_reads_as_unchanged();
    a_file_whose_bytes_changed_at_the_same_size_is_seen();
    a_folder_or_a_file_that_appeared_is_seen();
    every_place_and_the_secrets_file_are_looked_at_and_nothing_else();
    a_short_argument_is_refused();
    return check_summary("runtime_testing_places_snapshot_test");
}
