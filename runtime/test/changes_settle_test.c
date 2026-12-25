#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#define CURRENT_PROCESS_ID _getpid()
#else
#include <unistd.h>
#define CURRENT_PROCESS_ID getpid()
#endif

#include "cJSON.h"
#include "changes_call.h"
#include "check.h"
#include "directory_tree.h"
#include "held_file.h"
#include "host_provenance.h"
#include "json_members.h"
#include "links.h"
#include "registry.h"
#include "registry_call.h"
#include "scratch_directory.h"
#include "spisor/allocation.h"
#include "spisor/file.h"
#include "tree_snapshot.h"

#define HOST "quill-loader"

/** A registered host with an entry folder of its own below the state place and an application's home beside it. */
typedef struct scratch {
    char directory[1024];
    char state[1100];
    char root[2048];
    char home[1100];
} scratch;

static void make_folder(const char *path) {
    CHECK(spisor_make_directories(path) == SPISOR_OK);
}

static void register_host(const scratch *place) {
    cJSON *request = cJSON_CreateObject();
    cJSON *places = cJSON_AddObjectToObject(request, "places");
    cJSON_AddStringToObject(places, "state", place->state);
    cJSON_AddStringToObject(places, "cache", place->state);
    cJSON *registration = cJSON_AddObjectToObject(request, "registration");
    cJSON_AddStringToObject(registration, "id", HOST);
    cJSON_AddStringToObject(registration, "kind", "host");
    cJSON_AddStringToObject(registration, "version", "1.0.0");
    cJSON_AddStringToObject(registration, "home", place->home);
    add_host_provenance(registration, "npm", "1.0.0", place->home);
    cJSON_AddBoolToObject(registration, "requiresCommand", 0);
    registry_result registered = registry_call(REGISTRY_REGISTER, request);
    CHECK(registered.status == SPISOR_OK);
    cJSON_Delete(registered.tree);
}

static void start_scratch(scratch *place, const char *label) {
    static int sequence = 0;
    snprintf(place->directory, sizeof place->directory, RUNTIME_SCRATCH_PATH "/settle-%d-%d-%s",
             (int)CURRENT_PROCESS_ID, sequence++, label);
    snprintf(place->state, sizeof place->state, "%s/state", place->directory);
    snprintf(place->root, sizeof place->root, "%s/entries/" HOST, place->state);
    snprintf(place->home, sizeof place->home, "%s/home", place->directory);
    start_empty_directory(place->directory);
    make_folder(place->root);
    make_folder(place->home);
    register_host(place);
}

static void finish_scratch(const scratch *place) {
    CHECK(runtime_remove_tree(place->directory) == SPISOR_OK);
}

static void path_below(const char *folder, const char *relative, char path[2048]) {
    CHECK(snprintf(path, 2048, "%s/%s", folder, relative) < 2048);
}

static void write_text(const char *path, const char *text) {
    CHECK(spisor_replace_file(path, (const uint8_t *)text, strlen(text)) == SPISOR_OK);
}

static char *read_text(const char *path) {
    size_t length = 0;
    return (char *)spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
}

static int file_is(const char *folder, const char *relative, const char *expected) {
    char path[2048];
    path_below(folder, relative, path);
    char *actual = read_text(path);
    int same = check_text(actual, expected, relative);
    spisor_memory_release(actual);
    return same;
}

static int is_there(const char *folder, const char *relative) {
    char path[2048];
    path_below(folder, relative, path);
    return runtime_probe_entry(path) != RUNTIME_ENTRY_MISSING;
}

static void add_folder(cJSON *entry, const char *folder, const char *relative) {
    char path[2048];
    path_below(folder, relative, path);
    cJSON *change = cJSON_CreateObject();
    cJSON_AddStringToObject(change, "kind", "directory");
    cJSON_AddStringToObject(change, "path", path);
    cJSON_AddItemToArray(entry, change);
}

static void add_file(cJSON *entry, const char *folder, const char *relative, const char *content) {
    char path[2048];
    path_below(folder, relative, path);
    cJSON *change = cJSON_CreateObject();
    cJSON_AddStringToObject(change, "kind", "file");
    cJSON_AddStringToObject(change, "path", path);
    cJSON_AddStringToObject(change, "content", content);
    cJSON_AddItemToArray(entry, change);
}

static void add_setting(cJSON *entry, const char *folder, const char *relative, const char *key) {
    char path[2048];
    path_below(folder, relative, path);
    cJSON *change = cJSON_CreateObject();
    cJSON_AddStringToObject(change, "kind", "json-key");
    cJSON_AddStringToObject(change, "file", path);
    cJSON_AddItemToArray(cJSON_AddArrayToObject(change, "key"), cJSON_CreateString(key));
    cJSON_AddStringToObject(change, "value", "quill");
    cJSON_AddTrueToObject(change, "create");
    cJSON_AddItemToArray(entry, change);
}

static changes_result settle(const scratch *place, cJSON *entry) {
    return changes_settle_call(place->state, HOST, place->root, entry);
}

static void settle_whole(const scratch *place, cJSON *entry) {
    changes_result settled = settle(place, entry);
    CHECK(settled.status == SPISOR_OK);
    CHECK(settled.status != SPISOR_OK || cJSON_GetArraySize(settled.tree) == 0);
    cJSON_Delete(settled.tree);
}

/** The first of what a settle left, whose path ends with relative; NULL when it left anything else. */
static const cJSON *only_left(const changes_result *settled, const char *relative) {
    const cJSON *left = cJSON_GetArrayItem(settled->tree, 0);
    const char *path = runtime_json_text(left, "path");
    size_t length = strlen(relative);
    int is_it = cJSON_GetArraySize(settled->tree) == 1 && path != NULL && strlen(path) >= length;
    for (size_t index = 0; is_it && index < length; index++) {
        char found = path[strlen(path) - length + index];
        is_it = found == relative[index] || (found == '\\' && relative[index] == '/');
    }
    return is_it ? left : NULL;
}

static void expect_left(const changes_result *settled, const char *relative) {
    const cJSON *left = only_left(settled, relative);
    CHECK(settled->status == SPISOR_OK);
    CHECK(left != NULL);
    CHECK(left == NULL || (runtime_json_text(left, "reason")[0] != 0 && runtime_json_text(left, "fix")[0] != 0));
}

static char *stored_registration(const scratch *place) {
    char path[2048];
    path_below(place->state, "hosts/" HOST ".json", path);
    return read_text(path);
}

/** The entry of the version before: a command in a folder of its own, a hook, and a member of the user's settings. */
static cJSON *earlier_entry(const scratch *place) {
    cJSON *entry = cJSON_CreateArray();
    add_folder(entry, place->root, "commands");
    add_file(entry, place->root, "commands/show.md", "show");
    add_file(entry, place->root, "hook.txt", "hook of 1");
    add_setting(entry, place->home, "settings.json", "editor");
    return entry;
}

/** The entry of the version after it, which has no command any more and another hook. */
static cJSON *later_entry(const scratch *place) {
    cJSON *entry = cJSON_CreateArray();
    add_file(entry, place->root, "hook.txt", "hook of 2");
    add_setting(entry, place->home, "settings.json", "editor");
    return entry;
}

static void every_change_stands_and_is_reversed_with_the_host(void) {
    scratch place;
    start_scratch(&place, "whole");
    char *before = tree_snapshot(place.directory, "/state/hosts");
    settle_whole(&place, earlier_entry(&place));
    CHECK(file_is(place.root, "commands/show.md", "show"));
    CHECK(file_is(place.root, "hook.txt", "hook of 1"));
    CHECK(is_there(place.home, "settings.json"));
    changes_result reversed = changes_reverse_call(place.state, HOST);
    CHECK(reversed.status == SPISOR_OK);
    cJSON_Delete(reversed.tree);
    char *after = tree_snapshot(place.directory, "/state/hosts");
    CHECK(check_text(after, before, "a removal leaves the tree as it was"));
    spisor_memory_release(after);
    spisor_memory_release(before);
    finish_scratch(&place);
}

/** Settles entry with a last change nobody can make, since a folder stands where its file would go. */
static void expect_all_undone(const scratch *place, cJSON *entry) {
    char blocked[2048];
    path_below(place->home, "blocked", blocked);
    make_folder(blocked);
    char *before = tree_snapshot(place->directory, NULL);
    add_file(entry, place->home, "blocked", "never written");
    changes_result refused = settle(place, entry);
    CHECK(refused.status == SPISOR_REFUSED);
    CHECK(refused.detail[0] != 0 && refused.fix[0] != 0);
    cJSON_Delete(refused.tree);
    char *after = tree_snapshot(place->directory, NULL);
    CHECK(check_text(after, before, "a refused entry leaves the tree as it was"));
    spisor_memory_release(after);
    spisor_memory_release(before);
}

static void a_refused_change_leaves_none_of_a_first_entry(void) {
    scratch place;
    start_scratch(&place, "refused-first");
    expect_all_undone(&place, earlier_entry(&place));
    finish_scratch(&place);
}

static void a_refused_change_gives_a_rewritten_file_its_earlier_bytes(void) {
    scratch place;
    start_scratch(&place, "refused-later");
    settle_whole(&place, earlier_entry(&place));
    expect_all_undone(&place, later_entry(&place));
    CHECK(file_is(place.root, "hook.txt", "hook of 1"));
    CHECK(is_there(place.root, "commands/show.md"));
    settle_whole(&place, later_entry(&place));
    CHECK(file_is(place.root, "hook.txt", "hook of 2"));
    finish_scratch(&place);
}

static void a_refused_change_makes_no_file_the_user_deleted(void) {
    scratch place;
    start_scratch(&place, "refused-deleted");
    settle_whole(&place, earlier_entry(&place));
    char hook[2048];
    path_below(place.root, "hook.txt", hook);
    CHECK(remove(hook) == 0);
    expect_all_undone(&place, later_entry(&place));
    CHECK(!is_there(place.root, "hook.txt"));
    finish_scratch(&place);
}

static void what_the_entry_no_longer_has_is_taken_back(void) {
    scratch place;
    start_scratch(&place, "taken-back");
    settle_whole(&place, earlier_entry(&place));
    settle_whole(&place, later_entry(&place));
    CHECK(!is_there(place.root, "commands"));
    CHECK(file_is(place.root, "hook.txt", "hook of 2"));
    finish_scratch(&place);
}

static void what_the_user_changed_stays_and_is_named_until_it_is_gone(void) {
    scratch place;
    start_scratch(&place, "changed");
    settle_whole(&place, earlier_entry(&place));
    char command[2048];
    path_below(place.root, "commands/show.md", command);
    write_text(command, "mine");
    changes_result settled = settle(&place, later_entry(&place));
    expect_left(&settled, "commands/show.md");
    CHECK(file_is(place.root, "commands/show.md", "mine"));
    CHECK(file_is(place.root, "hook.txt", "hook of 2"));
    cJSON_Delete(settled.tree);
    CHECK(remove(command) == 0);
    settle_whole(&place, later_entry(&place));
    CHECK(!is_there(place.root, "commands"));
    finish_scratch(&place);
}

static void what_is_held_open_is_named_and_taken_back_the_next_time(void) {
    scratch place;
    start_scratch(&place, "held");
    settle_whole(&place, earlier_entry(&place));
    char command[2048];
    path_below(place.root, "commands/show.md", command);
    held_file held;
    if (hold_file(&held, command)) {
        changes_result settled = settle(&place, later_entry(&place));
        CHECK(settled.status == SPISOR_OK);
        CHECK(cJSON_GetArraySize(settled.tree) > 0);
        CHECK(file_is(place.root, "commands/show.md", "show"));
        cJSON_Delete(settled.tree);
        let_go(&held);
    } else {
        fprintf(stderr, "SKIPPED: this user may delete anything, so no file could be held\n");
    }
    settle_whole(&place, later_entry(&place));
    CHECK(!is_there(place.root, "commands"));
    finish_scratch(&place);
}

static void the_same_entry_again_records_nothing(void) {
    scratch place;
    start_scratch(&place, "again");
    settle_whole(&place, earlier_entry(&place));
    char *before = stored_registration(&place);
    settle_whole(&place, earlier_entry(&place));
    char *after = stored_registration(&place);
    CHECK(check_text(after, before, "the same entry again"));
    spisor_memory_release(after);
    spisor_memory_release(before);
    finish_scratch(&place);
}

/** Records a file for the host as one of its plugins does, under the host's own id. */
static void plugin_writes(const scratch *place, const char *folder, const char *relative) {
    cJSON *changes = cJSON_CreateArray();
    add_file(changes, folder, relative, "of a plugin");
    changes_result applied = changes_apply_call(place->state, HOST, cJSON_DetachItemFromArray(changes, 0));
    CHECK(applied.status == SPISOR_OK);
    cJSON_Delete(applied.tree);
    cJSON_Delete(changes);
}

static void only_the_root_is_swept(void) {
    scratch place;
    start_scratch(&place, "root-alone");
    char beside[2048];
    path_below(place.state, "entries/" HOST "-more", beside);
    make_folder(beside);
    plugin_writes(&place, place.home, "plugin.txt");
    plugin_writes(&place, beside, "plugin.txt");
    settle_whole(&place, earlier_entry(&place));
    settle_whole(&place, later_entry(&place));
    CHECK(file_is(place.home, "plugin.txt", "of a plugin"));
    CHECK(file_is(beside, "plugin.txt", "of a plugin"));
    finish_scratch(&place);
}

static void a_root_written_in_another_form_is_the_same_root(void) {
    scratch place;
    start_scratch(&place, "root-form");
    settle_whole(&place, earlier_entry(&place));
    char root[2048];
    path_below(place.state, "entries/../entries//" HOST "/", root);
    changes_result settled = changes_settle_call(place.state, HOST, root, later_entry(&place));
    CHECK(settled.status == SPISOR_OK);
    cJSON_Delete(settled.tree);
    CHECK(!is_there(place.root, "commands"));
    finish_scratch(&place);
}

static void without_a_root_nothing_is_taken_back(void) {
    scratch place;
    start_scratch(&place, "no-root");
    settle_whole(&place, earlier_entry(&place));
    changes_result settled = changes_settle_call(place.state, HOST, NULL, later_entry(&place));
    CHECK(settled.status == SPISOR_OK && cJSON_GetArraySize(settled.tree) == 0);
    cJSON_Delete(settled.tree);
    CHECK(is_there(place.root, "commands/show.md"));
    finish_scratch(&place);
}

/** Puts a link where folder was, what it held now lying elsewhere; 0 on a system that makes none. */
static int turn_into_a_link(const char *folder, const char *elsewhere) {
    CHECK(rename(folder, elsewhere) == 0);
    if (create_folder_link_or_skip(folder, elsewhere)) {
        return 1;
    }
    CHECK(rename(elsewhere, folder) == 0);
    return 0;
}

static void nothing_behind_a_link_is_taken_from_a_root_outside_the_state_place(void) {
    static const char *const linked[] = {"application/entry", "application/entry/commands"};
    static const char *const kept[] = {"commands/show.md", "show.md"};
    for (size_t index = 0; index < sizeof linked / sizeof *linked; index++) {
        scratch place;
        start_scratch(&place, "linked");
        path_below(place.home, "application/entry", place.root);
        make_folder(place.root);
        settle_whole(&place, earlier_entry(&place));
        char folder[2048];
        char elsewhere[2048];
        path_below(place.home, linked[index], folder);
        path_below(place.home, "elsewhere", elsewhere);
        if (turn_into_a_link(folder, elsewhere)) {
            changes_result settled = settle(&place, later_entry(&place));
            CHECK(settled.status == SPISOR_OK && cJSON_GetArraySize(settled.tree) > 0);
            cJSON_Delete(settled.tree);
            CHECK(file_is(elsewhere, kept[index], "show"));
        }
        finish_scratch(&place);
    }
}

static void expect_malformed(const scratch *place, const char *host, const char *root, cJSON *entry) {
    char *before = tree_snapshot(place->directory, NULL);
    changes_result refused = changes_settle_call(place->state, host, root, entry);
    CHECK(refused.status == SPISOR_MALFORMED);
    CHECK(refused.detail[0] != 0 && refused.fix[0] != 0);
    cJSON_Delete(refused.tree);
    char *after = tree_snapshot(place->directory, NULL);
    CHECK(check_text(after, before, "a malformed call changes nothing"));
    spisor_memory_release(after);
    spisor_memory_release(before);
}

static void a_malformed_call_changes_nothing(void) {
    scratch place;
    start_scratch(&place, "malformed");
    expect_malformed(&place, NULL, place.root, earlier_entry(&place));
    expect_malformed(&place, HOST, "entries/" HOST, earlier_entry(&place));
    cJSON *unusable = earlier_entry(&place);
    add_file(unusable, "", "relative.txt", "nowhere");
    cJSON_SetValuestring(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(unusable, 4), "path"), "a.txt");
    expect_malformed(&place, HOST, place.root, unusable);
    finish_scratch(&place);
}

static void a_host_nobody_registered_is_refused(void) {
    scratch place;
    start_scratch(&place, "unregistered");
    changes_result refused = changes_settle_call(place.state, "nib-loader", place.root, earlier_entry(&place));
    CHECK(refused.status == SPISOR_REFUSED && strstr(refused.detail, "nib-loader") != NULL);
    cJSON_Delete(refused.tree);
    CHECK(!is_there(place.root, "commands"));
    finish_scratch(&place);
}

int main(void) {
    every_change_stands_and_is_reversed_with_the_host();
    a_refused_change_leaves_none_of_a_first_entry();
    a_refused_change_gives_a_rewritten_file_its_earlier_bytes();
    a_refused_change_makes_no_file_the_user_deleted();
    what_the_entry_no_longer_has_is_taken_back();
    what_the_user_changed_stays_and_is_named_until_it_is_gone();
    what_is_held_open_is_named_and_taken_back_the_next_time();
    the_same_entry_again_records_nothing();
    only_the_root_is_swept();
    a_root_written_in_another_form_is_the_same_root();
    without_a_root_nothing_is_taken_back();
    nothing_behind_a_link_is_taken_from_a_root_outside_the_state_place();
    a_malformed_call_changes_nothing();
    a_host_nobody_registered_is_refused();
    return summary_with_links("changes_settle_test");
}
