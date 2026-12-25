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
#include "changes_settle.h"
#include "check.h"
#include "directory_tree.h"
#include "held_file.h"
#include "host_provenance.h"
#include "hosts_lock.h"
#include "json_service.h"
#include "json_members.h"
#include "links.h"
#include "registry.h"
#include "registry_call.h"
#include "scratch_directory.h"
#include "spisor/allocation.h"
#include "spisor/file.h"
#include "text_copy.h"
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
    if (left == NULL) {
        char *all = cJSON_PrintUnformatted(settled->tree);
        fprintf(stderr, "expected only %s left: %s\n", relative, all == NULL ? settled->detail : all);
        cJSON_free(all);
    }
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

/** An entry of one version, each of whose files says which: a file in a folder, one at the root, and what is new. */
static cJSON *entry_of(const scratch *place, const char *version, int with_new) {
    cJSON *entry = cJSON_CreateArray();
    add_folder(entry, place->root, "");
    add_folder(entry, place->root, "two");
    add_file(entry, place->root, "two/hook.txt", version);
    if (with_new) {
        add_folder(entry, place->root, "one");
        add_file(entry, place->root, "one/new.txt", version);
    }
    add_file(entry, place->root, "second.txt", version);
    return entry;
}

static void expect_entry_of(const scratch *place, const char *version, int with_new) {
    CHECK(file_is(place->root, "two/hook.txt", version));
    CHECK(file_is(place->root, "second.txt", version));
    CHECK(with_new ? file_is(place->root, "one/new.txt", version) : !is_there(place->root, "one"));
}

/** Applies the later entry and undoes it while the file at held_path cannot be replaced or deleted; the refusal. */
static cJSON *undo_beside(const scratch *place, const char *held_path) {
    cJSON *entry = entry_of(place, "later", 1);
    cJSON *refusal = NULL;
    spisor_lock *guard = NULL;
    held_file held;
    runtime_changes_settling settling = {
        .state = place->state, .host = HOST, .root = place->root, .changes = entry};
    CHECK(runtime_hosts_lock(place->state, &guard) == SPISOR_OK);
    CHECK(runtime_changes_settle_start(&settling, &refusal));
    if (hold_file(&held, held_path)) {
        refusal = runtime_refusal("a later step was refused", "mend it");
        runtime_changes_settle_undo(&settling, &refusal);
        let_go(&held);
    } else {
        fprintf(stderr, "SKIPPED: this user may delete anything, so no file could be held\n");
    }
    runtime_changes_settle_end(&settling);
    spisor_unlock(guard);
    cJSON_Delete(entry);
    return refusal;
}

/** Whatever undoing could not do is named, and either entry written next stands whole. */
static void an_undo_that_fails_at_any_step_is_put_right_by_the_next_settle(void) {
    static const char *const held[] = {"entries/" HOST "/one/new.txt", "entries/" HOST "/two/hook.txt",
                                       "entries/" HOST "/second.txt", "hosts/" HOST ".json"};
    static const char *const named[] = {"new.txt", "hook.txt", "second.txt", "hook.txt"};
    for (size_t step = 0; step < sizeof held / sizeof *held; step++) {
        for (int goes_back = 0; goes_back < 2; goes_back++) {
            scratch place;
            char path[2048];
            start_scratch(&place, "undo-fails");
            settle_whole(&place, entry_of(&place, "earlier", 0));
            path_below(place.state, held[step], path);
            cJSON *refusal = undo_beside(&place, path);
            const char *message = runtime_json_text(refusal, "message");
            CHECK(refusal == NULL || (strstr(message, "a later step was refused; ") == message &&
                                      strstr(message, named[step]) != NULL));
            cJSON_Delete(refusal);
            settle_whole(&place, entry_of(&place, goes_back ? "earlier" : "later", !goes_back));
            expect_entry_of(&place, goes_back ? "earlier" : "later", !goes_back);
            finish_scratch(&place);
        }
    }
}

static void a_file_nobody_can_read_refuses_the_entry_and_the_next_one_is_whole(void) {
    scratch place;
    char hidden[2048];
    hidden_file held;
    start_scratch(&place, "unreadable");
    settle_whole(&place, entry_of(&place, "earlier", 0));
    path_below(place.root, "second.txt", hidden);
    if (hide_file(&held, hidden)) {
        changes_result refused = settle(&place, entry_of(&place, "later", 0));
        CHECK(refused.status == SPISOR_REFUSED && strstr(refused.detail, "second.txt") != NULL);
        cJSON_Delete(refused.tree);
        show_file(&held);
        expect_entry_of(&place, "earlier", 0);
    }
    settle_whole(&place, entry_of(&place, "later", 0));
    expect_entry_of(&place, "later", 0);
    finish_scratch(&place);
}

static void a_deleted_folder_is_written_anew_whole(void) {
    for (int is_later = 0; is_later < 2; is_later++) {
        scratch place;
        start_scratch(&place, "deleted");
        cJSON *entry = entry_of(&place, "earlier", 1);
        add_setting(entry, place.root, "two/settings.json", "editor");
        settle_whole(&place, cJSON_Duplicate(entry, 1));
        CHECK(runtime_remove_tree(place.root) == SPISOR_OK);
        cJSON *next = entry_of(&place, is_later ? "later" : "earlier", 1);
        add_setting(next, place.root, "two/settings.json", "editor");
        settle_whole(&place, next);
        expect_entry_of(&place, is_later ? "later" : "earlier", 1);
        CHECK(is_there(place.root, "two/settings.json"));
        changes_result reversed = changes_reverse_call(place.state, HOST);
        CHECK(reversed.status == SPISOR_OK && !is_there(place.root, "two") && !is_there(place.root, "second.txt"));
        cJSON_Delete(reversed.tree);
        cJSON_Delete(entry);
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

/** What an entry wants at the one path of the table. */
typedef enum wanted { NOTHING, WHOLE, WHOLE_ANEW, SET, SET_ANEW, SET_UNMADE, A_FOLDER } wanted;

/** What the user did to it in between. */
typedef enum meanwhile { NOTHING_DONE, CHANGED_BY_USER, DELETED_BY_USER } meanwhile;

#define REFUSED "refused"
#define NO_FILE "nothing"
#define FOLDER_THERE "folder"

/** One cell of the table in CONTENT.md: what is there once the next entry is settled, and whether it is named. */
typedef struct table_cell {
    wanted had;
    wanted next;
    meanwhile between;
    const char *there;
    int is_named;
} table_cell;

static const table_cell TABLE[] = {
    {NOTHING, NOTHING, NOTHING_DONE, NO_FILE, 0},
    {NOTHING, NOTHING, CHANGED_BY_USER, "{\"mine\":1}", 0},
    {NOTHING, WHOLE, NOTHING_DONE, "{\"v\":1}", 0},
    {NOTHING, WHOLE, CHANGED_BY_USER, REFUSED, 0},
    {NOTHING, SET, NOTHING_DONE, "{\"editor\":\"quill\"}", 0},
    {NOTHING, SET, CHANGED_BY_USER, "{\"mine\":1,\"editor\":\"quill\"}", 0},
    {NOTHING, SET_UNMADE, NOTHING_DONE, REFUSED, 0},
    {NOTHING, A_FOLDER, CHANGED_BY_USER, REFUSED, 0},
    {WHOLE, NOTHING, NOTHING_DONE, NO_FILE, 0},
    {WHOLE, NOTHING, CHANGED_BY_USER, "{\"v\":1,\"mine\":1}", 1},
    {WHOLE, NOTHING, DELETED_BY_USER, NO_FILE, 0},
    {WHOLE, WHOLE, NOTHING_DONE, "{\"v\":1}", 0},
    {WHOLE, WHOLE, CHANGED_BY_USER, "{\"v\":1,\"mine\":1}", 0},
    {WHOLE, WHOLE, DELETED_BY_USER, "{\"v\":1}", 0},
    {WHOLE, WHOLE_ANEW, NOTHING_DONE, "{\"v\":2}", 0},
    {WHOLE, WHOLE_ANEW, CHANGED_BY_USER, "{\"v\":2}", 0},
    {WHOLE, WHOLE_ANEW, DELETED_BY_USER, "{\"v\":2}", 0},
    {WHOLE, SET, NOTHING_DONE, "{\"editor\":\"quill\"}", 0},
    {WHOLE, SET, CHANGED_BY_USER, "{\"v\":1,\"mine\":1,\"editor\":\"quill\"}", 0},
    {WHOLE, SET, DELETED_BY_USER, "{\"editor\":\"quill\"}", 0},
    {WHOLE, SET_UNMADE, NOTHING_DONE, REFUSED, 0},
    {WHOLE, SET_UNMADE, CHANGED_BY_USER, "{\"v\":1,\"mine\":1,\"editor\":\"quill\"}", 0},
    {WHOLE, SET_UNMADE, DELETED_BY_USER, REFUSED, 0},
    {WHOLE, A_FOLDER, NOTHING_DONE, FOLDER_THERE, 0},
    {WHOLE, A_FOLDER, CHANGED_BY_USER, REFUSED, 0},
    {WHOLE, A_FOLDER, DELETED_BY_USER, FOLDER_THERE, 0},
    {SET, NOTHING, NOTHING_DONE, NO_FILE, 0},
    {SET, NOTHING, CHANGED_BY_USER, "{\"mine\":1}", 0},
    {SET, NOTHING, DELETED_BY_USER, NO_FILE, 0},
    {SET, WHOLE, NOTHING_DONE, "{\"v\":1}", 0},
    {SET, WHOLE, CHANGED_BY_USER, REFUSED, 0},
    {SET, WHOLE, DELETED_BY_USER, "{\"v\":1}", 0},
    {SET, SET, NOTHING_DONE, "{\"editor\":\"quill\"}", 0},
    {SET, SET, CHANGED_BY_USER, "{\"editor\":\"quill\",\"mine\":1}", 0},
    {SET, SET, DELETED_BY_USER, "{\"editor\":\"quill\"}", 0},
    {SET, SET_ANEW, NOTHING_DONE, "{\"editor\":\"nib\"}", 0},
    {SET, SET_ANEW, CHANGED_BY_USER, "{\"editor\":\"nib\",\"mine\":1}", 0},
    {SET, SET_ANEW, DELETED_BY_USER, "{\"editor\":\"nib\"}", 0},
    {SET, SET_UNMADE, NOTHING_DONE, "{\"editor\":\"quill\"}", 0},
    {SET, SET_UNMADE, DELETED_BY_USER, NO_FILE, 0},
    {SET, A_FOLDER, NOTHING_DONE, FOLDER_THERE, 0},
    {SET, A_FOLDER, CHANGED_BY_USER, REFUSED, 0},
    {A_FOLDER, NOTHING, NOTHING_DONE, NO_FILE, 0},
    {A_FOLDER, NOTHING, CHANGED_BY_USER, FOLDER_THERE, 1},
    {A_FOLDER, NOTHING, DELETED_BY_USER, NO_FILE, 0},
    {A_FOLDER, WHOLE, NOTHING_DONE, REFUSED, 0},
    {A_FOLDER, WHOLE, DELETED_BY_USER, "{\"v\":1}", 0},
    {A_FOLDER, SET, NOTHING_DONE, REFUSED, 0},
    {A_FOLDER, A_FOLDER, CHANGED_BY_USER, FOLDER_THERE, 0},
    {A_FOLDER, A_FOLDER, DELETED_BY_USER, FOLDER_THERE, 0},
};

#define TABLE_PATH "conf.json"

static cJSON *entry_wanting(const scratch *place, wanted want) {
    cJSON *entry = cJSON_CreateArray();
    if (want == WHOLE || want == WHOLE_ANEW) {
        add_file(entry, place->root, TABLE_PATH, want == WHOLE ? "{\"v\":1}" : "{\"v\":2}");
    } else if (want == A_FOLDER) {
        add_folder(entry, place->root, TABLE_PATH);
    } else if (want != NOTHING) {
        add_setting(entry, place->root, TABLE_PATH, "editor");
    }
    if (want == SET_ANEW) {
        cJSON_SetValuestring(cJSON_GetObjectItemCaseSensitive(entry->child, "value"), "nib");
    }
    if (want == SET_UNMADE) {
        cJSON_DeleteItemFromObjectCaseSensitive(entry->child, "create");
    }
    return entry;
}

static void do_meanwhile(const scratch *place, const table_cell *cell) {
    static const char *const CHANGED[] = {[NOTHING] = "{\"mine\":1}", [WHOLE] = "{\"v\":1,\"mine\":1}",
                                          [SET] = "{\"editor\":\"quill\",\"mine\":1}"};
    char path[2048];
    path_below(place->root, cell->had == A_FOLDER && cell->between == CHANGED_BY_USER ? TABLE_PATH "/mine.txt"
                                                                                      : TABLE_PATH,
               path);
    if (cell->between == CHANGED_BY_USER) {
        write_text(path, cell->had == A_FOLDER ? "mine" : CHANGED[cell->had]);
    } else if (cell->between == DELETED_BY_USER) {
        CHECK(runtime_remove_tree(path) == SPISOR_OK);
    }
}

/** What stands at the path: NO_FILE for nothing, FOLDER_THERE for a folder, else the file's JSON on one line, freed. */
static char *what_is_there(const scratch *place) {
    char path[2048];
    path_below(place->root, TABLE_PATH, path);
    runtime_entry_kind kind = runtime_probe_entry(path);
    if (kind != RUNTIME_ENTRY_OTHER) {
        return spisor_copy_text(kind == RUNTIME_ENTRY_DIRECTORY ? FOLDER_THERE : NO_FILE);
    }
    char *text = read_text(path);
    cJSON *json = cJSON_Parse(text);
    char *line = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);
    spisor_memory_release(text);
    return line;
}

/** The same entry again changes nothing, and one that wants nothing leaves only what the user made theirs. */
static void expect_settled(const scratch *place, const table_cell *cell, const char *label) {
    char *before = tree_snapshot(place->directory, NULL);
    changes_result again = settle(place, entry_wanting(place, cell->next));
    CHECK(again.status == SPISOR_OK);
    cJSON_Delete(again.tree);
    char *after = tree_snapshot(place->directory, NULL);
    CHECK(check_text(after, before, label));
    spisor_memory_release(after);
    spisor_memory_release(before);
    changes_result removed = changes_reverse_call(place->state, HOST);
    char *left = what_is_there(place);
    CHECK(removed.status == SPISOR_OK);
    CHECK(strstr(left, "quill") == NULL);
    CHECK(strcmp(left, NO_FILE) == 0 || cell->between == CHANGED_BY_USER);
    spisor_memory_release(left);
    cJSON_Delete(removed.tree);
}

static void walk_cell(const table_cell *cell) {
    char label[128];
    scratch place;
    snprintf(label, sizeof label, "had %d, wants %d, meanwhile %d", cell->had, cell->next, cell->between);
    start_scratch(&place, "table");
    settle_whole(&place, entry_wanting(&place, cell->had));
    do_meanwhile(&place, cell);
    char *before = tree_snapshot(place.directory, NULL);
    changes_result settled = settle(&place, entry_wanting(&place, cell->next));
    if (strcmp(cell->there, REFUSED) == 0) {
        char *after = tree_snapshot(place.directory, NULL);
        CHECK(check_text(settled.status == SPISOR_REFUSED ? REFUSED : "settled", REFUSED, label));
        CHECK(check_text(after, before, label));
        spisor_memory_release(after);
    } else {
        char *there = what_is_there(&place);
        CHECK(check_text(settled.status == SPISOR_OK ? "settled" : settled.detail, "settled", label));
        CHECK(check_text(there, cell->there, label));
        CHECK((cJSON_GetArraySize(settled.tree) > 0) == cell->is_named);
        spisor_memory_release(there);
        expect_settled(&place, cell, label);
    }
    cJSON_Delete(settled.tree);
    spisor_memory_release(before);
    finish_scratch(&place);
}

/** @implNote The table of CONTENT.md, "An entry from one version to the next", cell by cell. */
static void every_cell_of_the_table_comes_out_as_it_says(void) {
    for (size_t index = 0; index < sizeof TABLE / sizeof *TABLE; index++) {
        walk_cell(&TABLE[index]);
    }
}

static void two_wishes_for_one_path_are_refused_at_the_start(void) {
    static const wanted PAIRS[][2] = {{WHOLE, SET}, {SET, WHOLE}, {WHOLE, WHOLE_ANEW}, {WHOLE, WHOLE},
                                      {A_FOLDER, WHOLE}, {SET, A_FOLDER}, {SET, SET_ANEW}};
    scratch place;
    start_scratch(&place, "two-wishes");
    for (size_t index = 0; index < sizeof PAIRS / sizeof *PAIRS; index++) {
        cJSON *entry = entry_wanting(&place, PAIRS[index][0]);
        cJSON *second = entry_wanting(&place, PAIRS[index][1]);
        cJSON_AddItemToArray(entry, cJSON_DetachItemFromArray(second, 0));
        cJSON_Delete(second);
        expect_malformed(&place, HOST, place.root, entry);
    }
    finish_scratch(&place);
}

static void a_setting_of_its_own_in_the_root_is_taken_back_with_its_file(void) {
    scratch place;
    start_scratch(&place, "own-setting");
    cJSON *entry = entry_of(&place, "earlier", 1);
    add_setting(entry, place.root, "one/settings.json", "editor");
    add_setting(entry, place.root, "one/settings.json", "theme");
    settle_whole(&place, entry);
    settle_whole(&place, entry_of(&place, "later", 0));
    CHECK(!is_there(place.root, "one"));
    finish_scratch(&place);
}

static void what_the_user_put_beside_a_setting_stays_and_its_folder_is_named(void) {
    scratch place;
    char settings[2048];
    start_scratch(&place, "beside-setting");
    cJSON *entry = entry_of(&place, "earlier", 1);
    add_setting(entry, place.root, "one/settings.json", "editor");
    settle_whole(&place, entry);
    path_below(place.root, "one/settings.json", settings);
    write_text(settings, "{\"editor\": \"quill\", \"mine\": 1}");
    changes_result settled = settle(&place, entry_of(&place, "later", 0));
    expect_left(&settled, "/one");
    cJSON_Delete(settled.tree);
    CHECK(file_is(place.root, "one/settings.json", "{\"mine\": 1}"));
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

static void a_malformed_call_changes_nothing(void) {
    scratch place;
    start_scratch(&place, "malformed");
    expect_malformed(&place, NULL, place.root, earlier_entry(&place));
    expect_malformed(&place, HOST, "entries/" HOST, earlier_entry(&place));
    cJSON *unusable = earlier_entry(&place);
    add_file(unusable, "", "relative.txt", "nowhere");
    cJSON_SetValuestring(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(unusable, 4), "path"), "a.txt");
    expect_malformed(&place, HOST, place.root, unusable);
    cJSON *twice = earlier_entry(&place);
    add_file(twice, place.root, "commands/../hook.txt", "hook again");
    expect_malformed(&place, HOST, place.root, twice);
    finish_scratch(&place);
}

static void a_host_nobody_registered_is_refused(void) {
    scratch place;
    start_scratch(&place, "unregistered");
    changes_result refused = changes_settle_call(place.state, "nib-loader", place.root, earlier_entry(&place));
    CHECK(refused.status == SPISOR_REFUSED && strstr(refused.detail, "nib-loader") != NULL);
    cJSON_Delete(refused.tree);
    refused = changes_settle_call(place.state, "nib-loader", place.root, cJSON_CreateArray());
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
    an_undo_that_fails_at_any_step_is_put_right_by_the_next_settle();
    a_file_nobody_can_read_refuses_the_entry_and_the_next_one_is_whole();
    a_deleted_folder_is_written_anew_whole();
    every_cell_of_the_table_comes_out_as_it_says();
    two_wishes_for_one_path_are_refused_at_the_start();
    a_setting_of_its_own_in_the_root_is_taken_back_with_its_file();
    what_the_user_put_beside_a_setting_stays_and_its_folder_is_named();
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
