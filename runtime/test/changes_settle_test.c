#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "changes_settle.h"
#include "held_file.h"
#include "hosts_lock.h"
#include "json_members.h"
#include "json_service.h"
#include "links.h"
#include "registry.h"
#include "settle_scratch.h"
#include "text_copy.h"
#include "tree_snapshot.h"

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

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
    CHECK(refused.detail[0] != 0 && strstr(refused.fix, "move ") == refused.fix &&
          strstr(refused.fix, "blocked to another folder, then install again") != NULL);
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
typedef enum wanted {
    NOTHING,
    WHOLE,
    WHOLE_ANEW,
    SET,
    SET_ANEW,
    SET_UNMADE,
    SET_RENAMED,
    A_LINE,
    A_FOLDER
} wanted;

/** What the user did to it in between. */
typedef enum meanwhile { NOTHING_DONE, CHANGED_BY_USER, DELETED_BY_USER } meanwhile;

#define REFUSED "refused"
#define NO_FILE "nothing"
#define FOLDER_THERE "folder"
#define MINE "{\"mine\":1}"
#define V1 "{\"v\":1}"
#define V2 "{\"v\":2}"
#define QUILL "{\"editor\":\"quill\"}"
#define NIB "{\"editor\":\"nib\"}"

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
    {NOTHING, NOTHING, CHANGED_BY_USER, MINE, 0},
    {NOTHING, WHOLE, NOTHING_DONE, V1, 0},
    {NOTHING, WHOLE, CHANGED_BY_USER, REFUSED, 0},
    {NOTHING, SET, NOTHING_DONE, QUILL, 0},
    {NOTHING, SET, CHANGED_BY_USER, "{\"mine\":1,\"editor\":\"quill\"}", 0},
    {NOTHING, SET_UNMADE, NOTHING_DONE, REFUSED, 0},
    {NOTHING, A_LINE, NOTHING_DONE, "load quill", 0},
    {NOTHING, A_FOLDER, CHANGED_BY_USER, REFUSED, 0},
    {WHOLE, NOTHING, NOTHING_DONE, NO_FILE, 0},
    {WHOLE, NOTHING, CHANGED_BY_USER, "{\"v\":1,\"mine\":1}", 1},
    {WHOLE, NOTHING, DELETED_BY_USER, NO_FILE, 0},
    {WHOLE, WHOLE, NOTHING_DONE, V1, 0},
    {WHOLE, WHOLE, CHANGED_BY_USER, "{\"v\":1,\"mine\":1}", 0},
    {WHOLE, WHOLE, DELETED_BY_USER, V1, 0},
    {WHOLE, WHOLE_ANEW, NOTHING_DONE, V2, 0},
    {WHOLE, WHOLE_ANEW, CHANGED_BY_USER, V2, 1},
    {WHOLE, WHOLE_ANEW, DELETED_BY_USER, V2, 0},
    {SET, NOTHING, NOTHING_DONE, NO_FILE, 0},
    {SET, NOTHING, CHANGED_BY_USER, MINE, 0},
    {SET, NOTHING, DELETED_BY_USER, NO_FILE, 0},
    {SET, SET, NOTHING_DONE, QUILL, 0},
    {SET, SET, CHANGED_BY_USER, "{\"editor\":\"quill\",\"mine\":1}", 0},
    {SET, SET, DELETED_BY_USER, QUILL, 0},
    {SET, SET_ANEW, NOTHING_DONE, NIB, 0},
    {SET, SET_ANEW, CHANGED_BY_USER, "{\"editor\":\"nib\",\"mine\":1}", 0},
    {SET, SET_ANEW, DELETED_BY_USER, NIB, 0},
    {SET, SET_UNMADE, NOTHING_DONE, QUILL, 0},
    {SET, SET_UNMADE, DELETED_BY_USER, NO_FILE, 0},
    {SET, SET_RENAMED, NOTHING_DONE, "{\"theme\":\"quill\"}", 0},
    {SET, SET_RENAMED, CHANGED_BY_USER, "{\"mine\":1,\"theme\":\"quill\"}", 0},
    {SET, SET_RENAMED, DELETED_BY_USER, "{\"theme\":\"quill\"}", 0},
    {A_LINE, NOTHING, NOTHING_DONE, NO_FILE, 0},
    {A_LINE, NOTHING, CHANGED_BY_USER, "my own work", 0},
    {A_LINE, NOTHING, DELETED_BY_USER, NO_FILE, 0},
    {A_LINE, A_LINE, NOTHING_DONE, "load quill", 0},
    {A_LINE, A_LINE, CHANGED_BY_USER, "load quill|my own work", 0},
    {A_LINE, A_LINE, DELETED_BY_USER, "load quill", 0},
    {A_FOLDER, NOTHING, NOTHING_DONE, NO_FILE, 0},
    {A_FOLDER, NOTHING, CHANGED_BY_USER, FOLDER_THERE, 1},
    {A_FOLDER, NOTHING, DELETED_BY_USER, NO_FILE, 0},
    {A_FOLDER, A_FOLDER, NOTHING_DONE, FOLDER_THERE, 0},
    {A_FOLDER, A_FOLDER, CHANGED_BY_USER, FOLDER_THERE, 0},
    {A_FOLDER, A_FOLDER, DELETED_BY_USER, FOLDER_THERE, 0},
};

#define TABLE_PATH "conf.json"

static cJSON *entry_wanting(const scratch *place, wanted want) {
    cJSON *entry = cJSON_CreateArray();
    if (want == WHOLE || want == WHOLE_ANEW) {
        add_file(entry, place->root, TABLE_PATH, want == WHOLE ? V1 : V2);
    } else if (want == A_FOLDER) {
        add_folder(entry, place->root, TABLE_PATH);
    } else if (want == A_LINE) {
        add_line(entry, place->root, TABLE_PATH, "load quill");
    } else if (want != NOTHING) {
        add_setting(entry, place->root, TABLE_PATH, want == SET_RENAMED ? "theme" : "editor");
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
    static const char *const CHANGED[] = {[NOTHING] = MINE,
                                          [WHOLE] = "{\"v\":1,\"mine\":1}",
                                          [SET] = "{\"editor\":\"quill\",\"mine\":1}",
                                          [A_LINE] = "load quill\nmy own work\n"};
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

/** Text with its lines parted by a bar, freed. */
static char *on_one_line(char *text) {
    size_t length = strlen(text);
    while (length > 0 && text[length - 1] == '\n') {
        text[--length] = 0;
    }
    for (char *end = strchr(text, '\n'); end != NULL; end = strchr(end, '\n')) {
        *end = '|';
    }
    return text;
}

/** What stands at the path: NO_FILE for nothing, FOLDER_THERE for a folder, else the file on one line, freed. */
static char *what_is_there(const scratch *place) {
    char path[2048];
    path_below(place->root, TABLE_PATH, path);
    runtime_entry_kind kind = runtime_probe_entry(path);
    if (kind != RUNTIME_ENTRY_OTHER) {
        return spisor_copy_text(kind == RUNTIME_ENTRY_DIRECTORY ? FOLDER_THERE : NO_FILE);
    }
    char *text = read_text(path);
    cJSON *json = cJSON_Parse(text);
    if (json == NULL) {
        return on_one_line(text);
    }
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

/** What a path is it stays, whatever the user made of it, until the host is removed. */
static void a_path_never_changes_its_kind(void) {
    static const wanted KINDS[] = {WHOLE, SET, A_LINE, A_FOLDER};
    for (size_t had = 0; had < 4; had++) {
        for (size_t next = 0; next < 4; next++) {
            for (int between = NOTHING_DONE; between <= DELETED_BY_USER; between++) {
                table_cell cell = {KINDS[had], KINDS[next], (meanwhile)between, REFUSED, 0};
                if (had != next) {
                    walk_cell(&cell);
                }
            }
        }
    }
}

static void the_refusal_of_another_kind_names_the_path_and_the_way(void) {
    scratch place;
    start_scratch(&place, "kind-named");
    settle_whole(&place, entry_wanting(&place, WHOLE));
    changes_result refused = settle(&place, entry_wanting(&place, SET));
    CHECK(refused.status == SPISOR_REFUSED && strstr(refused.detail, TABLE_PATH) != NULL);
    CHECK(strstr(refused.fix, "another path") != NULL && strstr(refused.fix, "remove") != NULL);
    cJSON_Delete(refused.tree);
    finish_scratch(&place);
}

/** Settles the wishes one after the other, the last of which has to leave there at the path. */
static void expect_after(const wanted *wishes, size_t count, const char *expected) {
    scratch place;
    start_scratch(&place, "one-after-another");
    for (size_t index = 0; index < count; index++) {
        settle_whole(&place, entry_wanting(&place, wishes[index]));
    }
    char *there = what_is_there(&place);
    CHECK(check_text(there, expected, "after the last of them"));
    spisor_memory_release(there);
    finish_scratch(&place);
}

static void a_setting_goes_back_to_an_earlier_value(void) {
    static const wanted to_and_fro[] = {SET, SET_ANEW, SET};
    static const wanted twice[] = {SET, SET_ANEW, SET, SET_ANEW};
    static const wanted and_gone[] = {SET, SET_ANEW, SET, NOTHING};
    expect_after(to_and_fro, 3, QUILL);
    expect_after(twice, 4, NIB);
    expect_after(and_gone, 4, NO_FILE);
}

static void what_the_user_took_out_of_a_file_is_set_anew(void) {
    static const wanted kinds[] = {SET, A_LINE};
    static const char *const emptied[] = {"{ }\n", "\n"};
    for (size_t kind = 0; kind < 2; kind++) {
        for (int is_wanted = 0; is_wanted < 2; is_wanted++) {
            scratch place;
            char path[2048];
            start_scratch(&place, "taken-out");
            settle_whole(&place, entry_wanting(&place, kinds[kind]));
            path_below(place.root, TABLE_PATH, path);
            write_text(path, emptied[kind]);
            expect_all_undone(&place, entry_wanting(&place, kinds[kind]));
            settle_whole(&place, entry_wanting(&place, is_wanted ? kinds[kind] : NOTHING));
            char *there = what_is_there(&place);
            CHECK(check_text(there, !is_wanted ? NO_FILE : kind == 0 ? QUILL : "load quill", "taken out"));
            spisor_memory_release(there);
            settle_whole(&place, cJSON_CreateArray());
            CHECK(!is_there(place.root, TABLE_PATH));
            finish_scratch(&place);
        }
    }
}

/** What the user had set there before is given back into the file, so its folder is no longer the host's alone. */
static void a_folder_that_keeps_a_value_given_back_is_named(void) {
    scratch place;
    char settings[2048];
    start_scratch(&place, "given-back");
    cJSON *entry = entry_of(&place, "earlier", 1);
    add_setting(entry, place.root, "one/settings.json", "editor");
    settle_whole(&place, cJSON_Duplicate(entry, 1));
    path_below(place.root, "one/settings.json", settings);
    write_text(settings, "{\"editor\":\"quill\",\"theme\":\"mine\"}");
    add_setting(entry, place.root, "one/settings.json", "theme");
    changes_result replaced = settle(&place, entry);
    expect_left(&replaced, "one/settings.json");
    cJSON_Delete(replaced.tree);
    changes_result settled = settle(&place, entry_of(&place, "later", 0));
    expect_left(&settled, "/one");
    cJSON_Delete(settled.tree);
    CHECK(file_is(place.root, "one/settings.json", "{\"theme\":\"mine\"}"));
    finish_scratch(&place);
}

static void a_file_made_for_a_setting_goes_with_the_last_of_them(void) {
    static const wanted renamed[] = {SET, SET_RENAMED, NOTHING};
    static const wanted and_back[] = {SET, SET_RENAMED, SET, NOTHING};
    expect_after(renamed, 3, NO_FILE);
    expect_after(and_back, 4, NO_FILE);
}

/** What the user made of a file is kept beside it when the next version writes it, once for each content. */
static void what_the_user_made_of_a_rewritten_file_is_kept_beside_it(void) {
    static const char *const kept[] = {TABLE_PATH ".yours", TABLE_PATH ".yours-2"};
    static const char *const mine[] = {"first of mine", "second of mine"};
    scratch place;
    char path[2048];
    start_scratch(&place, "kept-beside");
    settle_whole(&place, entry_wanting(&place, WHOLE));
    path_below(place.root, TABLE_PATH, path);
    for (int round = 0; round < 2; round++) {
        write_text(path, mine[round]);
        cJSON *refused = entry_wanting(&place, round == 0 ? WHOLE_ANEW : WHOLE);
        expect_all_undone(&place, refused);
        changes_result settled = settle(&place, entry_wanting(&place, round == 0 ? WHOLE_ANEW : WHOLE));
        CHECK(settled.status == SPISOR_OK && cJSON_GetArraySize(settled.tree) == round + 1);
        cJSON_Delete(settled.tree);
        CHECK(file_is(place.root, kept[round], mine[round]));
        CHECK(file_is(place.root, TABLE_PATH, round == 0 ? V2 : V1));
    }
    finish_scratch(&place);
}

static cJSON *entry_with_executable(const scratch *place, const char *content, int executable) {
    cJSON *entry = cJSON_CreateArray();
    add_file(entry, place->root, "hook.sh", content);
    cJSON_AddBoolToObject(entry->child, "executable", executable);
    return entry;
}

#if !defined(_WIN32)
static void expect_rights(const scratch *place, const char *relative, unsigned rights) {
    char path[2048];
    struct stat status;
    path_below(place->root, relative, path);
    CHECK(stat(path, &status) == 0 && (status.st_mode & 07777) == rights);
}

static void a_file_keeps_its_rights_and_gets_those_asked_for(void) {
    scratch place;
    char hook[2048];
    start_scratch(&place, "rights");
    path_below(place.root, "hook.sh", hook);
    settle_whole(&place, entry_with_executable(&place, "one", 1));
    CHECK(chmod(hook, 0750) == 0);
    expect_all_undone(&place, entry_with_executable(&place, "two", 0));
    expect_rights(&place, "hook.sh", 0750);
    settle_whole(&place, entry_with_executable(&place, "two", 1));
    expect_rights(&place, "hook.sh", 0750);
    settle_whole(&place, entry_with_executable(&place, "two", 0));
    expect_rights(&place, "hook.sh", 0640);
    CHECK(chmod(hook, 0711) == 0);
    settle_whole(&place, entry_with_executable(&place, "again", 0));
    expect_rights(&place, "hook.sh", 0711);
    write_text(hook, "mine alone");
    settle_whole(&place, entry_with_executable(&place, "again", 1));
    CHECK(file_is(place.root, "hook.sh", "mine alone"));
    CHECK(remove(hook) == 0);
    settle_whole(&place, entry_with_executable(&place, "two", 0));
    CHECK(chmod(hook, 0640) == 0);
    settle_whole(&place, entry_with_executable(&place, "two", 1));
    expect_rights(&place, "hook.sh", 0750);
    write_text(hook, "mine");
    CHECK(chmod(hook, 0600) == 0);
    changes_result settled = settle(&place, entry_with_executable(&place, "three", 1));
    expect_left(&settled, "hook.sh.yours");
    cJSON_Delete(settled.tree);
    expect_rights(&place, "hook.sh.yours", 0600);
    expect_rights(&place, "hook.sh", 0600);
    finish_scratch(&place);
}
#endif

static void two_wishes_for_one_path_are_refused_at_the_start(void) {
    static const wanted PAIRS[][2] = {{WHOLE, SET}, {SET, WHOLE}, {WHOLE, WHOLE_ANEW}, {WHOLE, WHOLE},
                                      {A_FOLDER, WHOLE}, {SET, A_FOLDER}, {SET, SET_ANEW}, {SET, A_LINE}};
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

static void another_right_to_run_a_file_leaves_what_the_user_wrote_into_it(void) {
    scratch place;
    char hook[2048];
    start_scratch(&place, "right-alone");
    path_below(place.root, "hook.sh", hook);
    settle_whole(&place, entry_with_executable(&place, "the host's", 0));
    write_text(hook, "my own words");
    settle_whole(&place, entry_with_executable(&place, "the host's", 1));
    CHECK(file_is(place.root, "hook.sh", "my own words"));
    changes_result settled = settle(&place, entry_with_executable(&place, "of the next", 0));
    expect_left(&settled, "hook.sh.yours");
    cJSON_Delete(settled.tree);
    finish_scratch(&place);
}

/** Expects the link at hook and what it points to as the user left them, and the link named when told to. */
static void expect_link_alone(const scratch *place, cJSON *entry, int is_named) {
    changes_result settled = settle(place, entry);
    CHECK(settled.status == SPISOR_OK);
    if (is_named) {
        expect_left(&settled, "hook.sh");
    } else {
        CHECK(cJSON_GetArraySize(settled.tree) == 0);
    }
    cJSON_Delete(settled.tree);
    int out_of_memory = 0;
    char hook[2048];
    path_below(place->root, "hook.sh", hook);
    CHECK(spisor_is_link(hook, &out_of_memory) && file_is(place->home, "theirs.sh", "my own words"));
#if !defined(_WIN32)
    struct stat status;
    CHECK(stat(hook, &status) == 0 && (status.st_mode & 07777) == 0640);
#endif
}

static void a_link_the_user_put_in_a_files_place_is_left_alone_and_named(void) {
    scratch place;
    char hook[2048];
    char theirs[2048];
    start_scratch(&place, "link-in-place");
    path_below(place.root, "hook.sh", hook);
    path_below(place.home, "theirs.sh", theirs);
    settle_whole(&place, entry_with_executable(&place, "the host's", 0));
    write_text(theirs, "my own words");
#if !defined(_WIN32)
    CHECK(chmod(theirs, 0640) == 0);
#endif
    CHECK(remove(hook) == 0);
    if (create_link_or_skip(hook, theirs)) {
        expect_link_alone(&place, entry_with_executable(&place, "the host's", 0), 0);
        expect_link_alone(&place, entry_with_executable(&place, "the host's", 1), 1);
        expect_link_alone(&place, entry_with_executable(&place, "the host's", 1), 1);
        expect_link_alone(&place, entry_with_executable(&place, "of the next", 1), 1);
        CHECK(remove(hook) == 0);
        settle_whole(&place, entry_with_executable(&place, "of the next", 1));
        CHECK(file_is(place.root, "hook.sh", "of the next"));
    }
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

/** The host's plugins record under its id, and the drive a file of theirs is on may not be connected just now. */
static void what_a_plugin_wrote_is_remembered_while_it_is_out_of_sight(void) {
    scratch place;
    char drive[2048];
    char away[2048];
    start_scratch(&place, "out-of-sight");
    path_below(place.home, "drive", drive);
    path_below(place.home, "away", away);
    make_folder(drive);
    settle_whole(&place, earlier_entry(&place));
    plugin_writes(&place, drive, "plugin.txt");
    CHECK(rename(drive, away) == 0);
    settle_whole(&place, later_entry(&place));
    CHECK(rename(away, drive) == 0);
    plugin_writes(&place, drive, "plugin.txt");
    changes_result removed = changes_reverse_call(place.state, HOST);
    CHECK(removed.status == SPISOR_OK && !is_there(drive, "plugin.txt"));
    cJSON_Delete(removed.tree);
    finish_scratch(&place);
}

static cJSON *entry_setting(const scratch *place, const char *value) {
    cJSON *entry = cJSON_CreateArray();
    add_setting(entry, place->home, "settings.json", "editor");
    cJSON_SetValuestring(cJSON_GetObjectItemCaseSensitive(entry->child, "value"), value);
    return entry;
}

/** Expects entry to name the settings file and the setting whose value it replaced, but never the value. */
static void expect_replaced(const scratch *place, cJSON *entry) {
    changes_result settled = settle(place, entry);
    expect_left(&settled, "home/settings.json");
    const char *reason = runtime_json_text(cJSON_GetArrayItem(settled.tree, 0), "reason");
    CHECK(reason != NULL && strstr(reason, "editor") != NULL && strstr(reason, "MINE") == NULL);
    cJSON_Delete(settled.tree);
}

static void a_value_that_is_replaced_is_named_once_and_comes_back(void) {
    for (int is_taken_out = 0; is_taken_out < 2; is_taken_out++) {
        scratch place;
        char settings[2048];
        start_scratch(&place, "replaced");
        path_below(place.home, "settings.json", settings);
        settle_whole(&place, entry_setting(&place, "quill"));
        write_text(settings, "{\"editor\":\"MINE\"}");
        settle_whole(&place, entry_setting(&place, "quill"));
        CHECK(file_is(place.home, "settings.json", "{\"editor\":\"MINE\"}"));
        expect_replaced(&place, entry_setting(&place, "nib"));
        settle_whole(&place, entry_setting(&place, "nib"));
        if (is_taken_out) {
            write_text(settings, "{}");
            settle_whole(&place, entry_setting(&place, "nib"));
        }
        settle_whole(&place, entry_setting(&place, "ink"));
        changes_result removed = changes_reverse_call(place.state, HOST);
        CHECK(removed.status == SPISOR_OK && file_is(place.home, "settings.json", "{\"editor\":\"MINE\"}"));
        cJSON_Delete(removed.tree);
        finish_scratch(&place);
    }
}

static void a_value_of_the_users_is_named_by_the_first_entry_too(void) {
    scratch place;
    char settings[2048];
    start_scratch(&place, "replaced-first");
    path_below(place.home, "settings.json", settings);
    write_text(settings, "{\"editor\":\"MINE\"}");
    expect_replaced(&place, entry_setting(&place, "quill"));
    finish_scratch(&place);
}

static void a_removal_leaves_and_names_a_file_the_user_changed(void) {
    scratch place;
    char hook[2048];
    start_scratch(&place, "removal");
    settle_whole(&place, earlier_entry(&place));
    path_below(place.root, "hook.txt", hook);
    write_text(hook, "mine");
    changes_result removed = changes_reverse_call(place.state, HOST);
    CHECK(removed.status == SPISOR_OK);
    const cJSON *drifted = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(removed.tree, "drifted"), 0);
    CHECK(drifted != NULL && strstr(runtime_json_text(drifted, "detail"), "hook.txt") != NULL);
    cJSON_Delete(removed.tree);
    CHECK(file_is(place.root, "hook.txt", "mine") && !is_there(place.root, "commands"));
    finish_scratch(&place);
}

static cJSON *entry_with_member_in_member(const scratch *place, int has_outer, int has_inner) {
    cJSON *entry = cJSON_CreateArray();
    if (has_outer) {
        add_setting(entry, place->root, TABLE_PATH, "outer");
    }
    if (has_inner) {
        add_setting(entry, place->root, TABLE_PATH, "outer");
        cJSON *inner = cJSON_GetArrayItem(entry, cJSON_GetArraySize(entry) - 1);
        cJSON_AddItemToArray(cJSON_GetObjectItemCaseSensitive(inner, "key"), cJSON_CreateString("inner"));
    }
    return entry;
}

static void a_member_within_another_is_refused(void) {
    scratch place;
    start_scratch(&place, "within");
    expect_malformed(&place, HOST, place.root, entry_with_member_in_member(&place, 1, 1));
    settle_whole(&place, entry_with_member_in_member(&place, 0, 1));
    changes_result refused = settle(&place, entry_with_member_in_member(&place, 1, 0));
    CHECK(refused.status == SPISOR_REFUSED && strstr(refused.detail, TABLE_PATH) != NULL);
    cJSON_Delete(refused.tree);
    finish_scratch(&place);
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

static void add_settings_folder(cJSON *entry, const scratch *place) {
    add_folder(entry, place->home, "settings");
    add_file(entry, place->home, "settings/hook.txt", "hook of 1");
}

/** A folder the host made that the user moved, a link in its place: what goes into it goes through, and both stay. */
static void a_folder_that_became_a_link_is_settled_and_left(void) {
    scratch place;
    start_scratch(&place, "folder-link");
    char folder[2048];
    char elsewhere[2048];
    path_below(place.home, "settings", folder);
    path_below(place.home, "elsewhere", elsewhere);
    cJSON *entry = cJSON_CreateArray();
    add_settings_folder(entry, &place);
    settle_whole(&place, entry);
    CHECK(rename(folder, elsewhere) == 0);
    link_folder(elsewhere, folder);
    entry = cJSON_CreateArray();
    add_settings_folder(entry, &place);
    settle_whole(&place, entry);
    CHECK(file_is(elsewhere, "hook.txt", "hook of 1") && is_link(folder));
    changes_result reversed = changes_reverse_call(place.state, HOST);
    CHECK(reversed.status == SPISOR_OK);
    cJSON_Delete(reversed.tree);
    CHECK(!is_there(elsewhere, "hook.txt") && is_there(place.home, "elsewhere"));
    CHECK(remove_folder_link(folder));
    finish_scratch(&place);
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
    changes_result elsewhere =
        changes_settle_in_call(place.state, "cache", HOST, "1.0.0", place.root, earlier_entry(&place));
    CHECK(elsewhere.status == SPISOR_MALFORMED && !is_there(place.root, "commands"));
    changes_result unversioned =
        changes_settle_in_call(place.state, place.state, HOST, NULL, place.root, earlier_entry(&place));
    CHECK(unversioned.status == SPISOR_MALFORMED && !is_there(place.root, "commands"));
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

static void a_file_to_copy_that_is_gone_is_named_by_the_fix(void) {
    scratch place;
    char gone[2048];
    char copied[2048];
    start_scratch(&place, "gone");
    path_below(place.home, "gone.bin", gone);
    path_below(place.home, "copied.bin", copied);
    cJSON *entry = cJSON_CreateArray();
    cJSON *change = cJSON_CreateObject();
    cJSON_AddStringToObject(change, "kind", "file");
    cJSON_AddStringToObject(change, "path", copied);
    cJSON_AddStringToObject(change, "source", gone);
    cJSON_AddItemToArray(entry, change);
    changes_result refused = settle(&place, entry);
    CHECK(refused.status == SPISOR_REFUSED);
    CHECK(strstr(refused.fix, "restore ") == refused.fix && strstr(refused.fix, "gone.bin, then try again") != NULL);
    cJSON_Delete(refused.tree);
    finish_scratch(&place);
}

/** Looks at a copy of entry, which writes nothing, and expects what settling the entry then answers. */
static void expect_looked(const scratch *place, const cJSON *entry) {
    char *before = tree_snapshot(place->directory, NULL);
    changes_result looked = changes_look_call(place->state, HOST, place->root, cJSON_Duplicate(entry, 1));
    char *after = tree_snapshot(place->directory, NULL);
    CHECK(check_text(after, before, "a look writes nothing"));
    changes_result settled = settle(place, cJSON_Duplicate(entry, 1));
    CHECK(looked.status == settled.status);
    CHECK(check_text(looked.detail, settled.detail, "the reason of a look"));
    CHECK(check_text(looked.fix, settled.fix, "the fix of a look"));
    cJSON_Delete(settled.tree);
    spisor_memory_release(after);
    spisor_memory_release(before);
}

static void a_look_answers_as_settling_does(void) {
    scratch place;
    char path[2048];
    start_scratch(&place, "look");
    path_below(place.home, "blocked", path);
    make_folder(path);
    cJSON *blocked = earlier_entry(&place);
    add_file(blocked, place.home, "blocked", "never written");
    expect_looked(&place, blocked);
    cJSON *first = earlier_entry(&place);
    expect_looked(&place, first);
    expect_looked(&place, first);
    cJSON *later = later_entry(&place);
    expect_looked(&place, later);
    cJSON *of_another_kind = cJSON_CreateArray();
    add_folder(of_another_kind, place.root, "hook.txt");
    expect_looked(&place, of_another_kind);
    path_below(place.home, "broken.json", path);
    write_text(path, "{\"editor\": ");
    add_setting(later, place.home, "broken.json", "editor");
    expect_looked(&place, later);
    cJSON_Delete(of_another_kind);
    cJSON_Delete(later);
    cJSON_Delete(first);
    cJSON_Delete(blocked);
    finish_scratch(&place);
}

static void a_look_knows_what_an_earlier_change_makes(void) {
    scratch place;
    start_scratch(&place, "look-made");
    cJSON *entry = cJSON_CreateArray();
    add_setting(entry, place.home, "made.json", "editor");
    add_setting(entry, place.home, "made.json", "theme");
    cJSON_DeleteItemFromObjectCaseSensitive(cJSON_GetArrayItem(entry, 1), "create");
    expect_looked(&place, entry);
    CHECK(is_there(place.home, "made.json"));
    cJSON_Delete(entry);
    finish_scratch(&place);
}

static void add_copied(cJSON *entry, const char *folder, const char *relative, const char *source) {
    char from[2048];
    char to[2048];
    path_below(folder, source, from);
    path_below(folder, relative, to);
    cJSON *change = cJSON_CreateObject();
    cJSON_AddStringToObject(change, "kind", "file");
    cJSON_AddStringToObject(change, "path", to);
    cJSON_AddStringToObject(change, "source", from);
    cJSON_AddItemToArray(entry, change);
}

/** A file, a copy of it and a copy of that, none of which is there yet. */
static cJSON *entry_of_copies(const scratch *place) {
    cJSON *entry = cJSON_CreateArray();
    add_file(entry, place->home, "made.txt", "made");
    add_copied(entry, place->home, "copy.txt", "made.txt");
    add_copied(entry, place->home, "again.txt", "copy.txt");
    return entry;
}

static void a_look_knows_what_an_earlier_change_makes_to_be_copied(void) {
    scratch place;
    start_scratch(&place, "look-copied");
    cJSON *entry = entry_of_copies(&place);
    add_setting(entry, place.home, "made.json", "editor");
    add_copied(entry, place.home, "copy.json", "made.json");
    expect_looked(&place, entry);
    CHECK(file_is(place.home, "again.txt", "made"));
    CHECK(is_there(place.home, "copy.json"));
    expect_looked(&place, entry);
    cJSON_Delete(entry);
    finish_scratch(&place);
}

static void a_look_finds_what_is_in_the_way_of_a_copy_of_what_is_made(void) {
    scratch place;
    char path[2048];
    start_scratch(&place, "look-copy-blocked");
    path_below(place.home, "again.txt", path);
    write_text(path, "the user's");
    cJSON *entry = entry_of_copies(&place);
    expect_looked(&place, entry);
    CHECK(file_is(place.home, "again.txt", "the user's") && !is_there(place.home, "made.txt"));
    cJSON_Delete(entry);
    finish_scratch(&place);
}

static void a_look_refuses_a_copy_of_what_no_earlier_change_makes_a_file(void) {
    scratch place;
    start_scratch(&place, "look-later");
    cJSON *entry = cJSON_CreateArray();
    add_copied(entry, place.home, "copy.txt", "made.txt");
    add_file(entry, place.home, "made.txt", "made");
    expect_looked(&place, entry);
    CHECK(!is_there(place.home, "made.txt"));
    cJSON *of_folder = cJSON_CreateArray();
    add_folder(of_folder, place.home, "made");
    add_copied(of_folder, place.home, "copy.txt", "made");
    expect_looked(&place, of_folder);
    cJSON_Delete(of_folder);
    cJSON_Delete(entry);
    finish_scratch(&place);
}

/** @implNote No plugin can ask for a file to be moved, so this one goes past the service. */
static void a_look_knows_where_an_earlier_change_moves_a_file(void) {
    scratch place;
    char path[2048];
    char aside[2048];
    cJSON *refusal = NULL;
    start_scratch(&place, "look-moved");
    path_below(place.home, "tool.txt", path);
    path_below(place.home, "tool.aside", aside);
    write_text(path, "the user's");
    cJSON *entry = cJSON_CreateArray();
    cJSON *moved = cJSON_CreateObject();
    cJSON_AddStringToObject(moved, "kind", "moved-file");
    cJSON_AddStringToObject(moved, "path", path);
    cJSON_AddStringToObject(moved, "aside", aside);
    cJSON_AddItemToArray(entry, moved);
    add_copied(entry, place.home, "copy.txt", "tool.aside");
    CHECK(runtime_changes_settle_look(place.state, HOST, NULL, entry, &refusal) && refusal == NULL);
    runtime_changes_settling settling = {.state = place.state, .host = HOST, .changes = entry};
    CHECK(runtime_changes_settle_start(&settling, &refusal) && refusal == NULL);
    runtime_changes_settle_end(&settling);
    CHECK(file_is(place.home, "copy.txt", "the user's") && !is_there(place.home, "tool.txt"));
    cJSON_Delete(refusal);
    cJSON_Delete(entry);
    finish_scratch(&place);
}

/** Settles only change, which nobody can make, and expects its fix to be start, with ending at its end. */
static void expect_fix(const scratch *place, cJSON *change, const char *start, const char *ending) {
    cJSON *entry = cJSON_CreateArray();
    cJSON_AddItemToArray(entry, change);
    expect_looked(place, entry);
    changes_result refused = settle(place, entry);
    size_t length = strlen(refused.fix);
    int is_expected = strstr(refused.fix, start) == refused.fix && length >= strlen(ending) &&
                      strcmp(refused.fix + length - strlen(ending), ending) == 0;
    CHECK(refused.status == SPISOR_REFUSED && is_expected);
    if (!is_expected) {
        fprintf(stderr, "expected %s ... %s for \"%s\", got: %s\n", start, ending, refused.detail, refused.fix);
    }
    cJSON_Delete(refused.tree);
}

static void a_file_that_is_not_there_is_to_be_restored(void) {
    scratch place;
    char profile[2048];
    start_scratch(&place, "no-profile");
    path_below(place.home, "profile", profile);
    cJSON *change = cJSON_CreateObject();
    cJSON_AddStringToObject(change, "kind", "profile-line");
    cJSON_AddStringToObject(change, "file", profile);
    cJSON_AddStringToObject(change, "line", "a line");
    expect_fix(&place, change, "restore ", "profile, then try again");
    finish_scratch(&place);
}

static void a_path_entry_that_cannot_be_made_says_what_to_look_at(void) {
    static const char *const PATH_FILES[] = {"Path", ".profile", ".zprofile"};
    scratch place;
    char tools[2048];
    char file[2048];
    start_scratch(&place, "no-path");
    path_below(place.root, "tools", tools);
    for (size_t index = 0; index < sizeof PATH_FILES / sizeof *PATH_FILES; index++) {
        path_below(place.home, PATH_FILES[index], file);
        make_folder(file);
    }
    cJSON *change = cJSON_CreateObject();
    cJSON_AddStringToObject(change, "kind", "path-entry");
    cJSON_AddStringToObject(change, "directory", tools);
    cJSON_AddStringToObject(change, "home", place.home);
    cJSON_AddStringToObject(change, "place", place.home);
    expect_fix(&place, change, "make sure your PATH", "can be changed, then try again");
    finish_scratch(&place);
}

int main(void) {
    every_change_stands_and_is_reversed_with_the_host();
    a_refused_change_leaves_none_of_a_first_entry();
    a_file_to_copy_that_is_gone_is_named_by_the_fix();
    a_look_answers_as_settling_does();
    a_look_knows_what_an_earlier_change_makes();
    a_look_knows_what_an_earlier_change_makes_to_be_copied();
    a_look_finds_what_is_in_the_way_of_a_copy_of_what_is_made();
    a_look_refuses_a_copy_of_what_no_earlier_change_makes_a_file();
    a_look_knows_where_an_earlier_change_moves_a_file();
    a_file_that_is_not_there_is_to_be_restored();
    a_path_entry_that_cannot_be_made_says_what_to_look_at();
    a_refused_change_gives_a_rewritten_file_its_earlier_bytes();
    a_refused_change_makes_no_file_the_user_deleted();
    an_undo_that_fails_at_any_step_is_put_right_by_the_next_settle();
    a_file_nobody_can_read_refuses_the_entry_and_the_next_one_is_whole();
    a_deleted_folder_is_written_anew_whole();
    every_cell_of_the_table_comes_out_as_it_says();
    a_path_never_changes_its_kind();
    the_refusal_of_another_kind_names_the_path_and_the_way();
    a_setting_goes_back_to_an_earlier_value();
    a_file_made_for_a_setting_goes_with_the_last_of_them();
    what_the_user_took_out_of_a_file_is_set_anew();
    a_folder_that_keeps_a_value_given_back_is_named();
    what_the_user_made_of_a_rewritten_file_is_kept_beside_it();
#if !defined(_WIN32)
    a_file_keeps_its_rights_and_gets_those_asked_for();
#endif
    two_wishes_for_one_path_are_refused_at_the_start();
    a_setting_of_its_own_in_the_root_is_taken_back_with_its_file();
    another_right_to_run_a_file_leaves_what_the_user_wrote_into_it();
    a_link_the_user_put_in_a_files_place_is_left_alone_and_named();
    what_the_user_put_beside_a_setting_stays_and_its_folder_is_named();
    what_the_entry_no_longer_has_is_taken_back();
    what_the_user_changed_stays_and_is_named_until_it_is_gone();
    what_is_held_open_is_named_and_taken_back_the_next_time();
    the_same_entry_again_records_nothing();
    what_a_plugin_wrote_is_remembered_while_it_is_out_of_sight();
    a_value_that_is_replaced_is_named_once_and_comes_back();
    a_value_of_the_users_is_named_by_the_first_entry_too();
    a_removal_leaves_and_names_a_file_the_user_changed();
    a_member_within_another_is_refused();
    only_the_root_is_swept();
    a_root_written_in_another_form_is_the_same_root();
    without_a_root_nothing_is_taken_back();
    a_folder_that_became_a_link_is_settled_and_left();
    nothing_behind_a_link_is_taken_from_a_root_outside_the_state_place();
    a_malformed_call_changes_nothing();
    a_host_nobody_registered_is_refused();
    return summary_with_links("changes_settle_test");
}
