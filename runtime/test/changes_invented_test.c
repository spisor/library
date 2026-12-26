#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

/**
 * @file
 * Settles invented versions one after the other, with a user who edits and deletes in between and stops of the process
 * at any allocation, and holds each run to two rules: text the user wrote is never gone without a word, and what the
 * record says is what lies on the disk. Every text of the user's holds a USER word of its own, every one of the host's
 * a HOST one, so nothing has to be remembered beside the disk. Run as `changes_invented_test [seed] [runs]`.
 */

#include <stdarg.h>
#include <stdlib.h>

#include "allocation.h"
#include "cJSON.h"
#include "change_kinds.h"
#include "changes_settle.h"
#include "child_process.h"
#include "directory_listing.h"
#include "entry_places.h"
#include "hosts_lock.h"
#include "json_members.h"
#include "links.h"
#include "registry.h"
#include "settle_scratch.h"
#include "text_builder.h"
#include "text_copy.h"
#include "tree_snapshot.h"

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

#define FIRST_SEED 20261226u
#define RUNS 200
#define STEPS 7
#define MOST_FILES 128
#define LINKED "linked-"
#define MOST_ALLOCATIONS 1500
/** Fewer than what is allocated between a change of the disk and its record, so one stop falls in between. */
#define STOPS_APART 11
#define USER "user-"
#define HOST_WORD "host-"
#define USER_WORD_LENGTH 9

typedef enum place_kind { WHOLE_FILE, FOLDER, MEMBERS, LINES } place_kind;

typedef struct pool_place {
    const char *relative;
    place_kind kind;
    int is_in_home;
    int needs_folder;
} pool_place;

static const pool_place POOL[] = {
    {"hook.txt", WHOLE_FILE, 0, 0},     {"sub", FOLDER, 0, 0},           {"sub/command.txt", WHOLE_FILE, 0, 1},
    {"conf.json", MEMBERS, 0, 0},       {"sub/set.json", MEMBERS, 0, 1}, {"start.txt", LINES, 0, 0},
    {"settings.json", MEMBERS, 1, 0},   {"profile.txt", LINES, 1, 0},
};
#define POOL_SIZE (sizeof POOL / sizeof *POOL)
#define SUB_FOLDER 1
#define SUB_COMMAND 2

typedef struct found_file {
    char path[1024];
    char *text;
} found_file;

/** What lies on the disk but for the registry; a folder has no text. */
typedef struct found_tree {
    found_file files[MOST_FILES];
    size_t count;
} found_tree;

typedef struct world {
    scratch place;
    uint64_t random;
    unsigned seed;
    int step;
    int next_word;
    int is_broken;
    spisor_text story;
    /** The words the record was to give back into files the user has deleted since, which gave them up. */
    char given_up[4096];
    const char *program;
} world;

static int settles_done;
static int settles_refused;
static int settles_stopped;
static int links_made;

static unsigned below(world *in, unsigned limit) {
    in->random ^= in->random << 13;
    in->random ^= in->random >> 7;
    in->random ^= in->random << 17;
    return (unsigned)((in->random >> 11) % limit);
}

static void tell(world *in, const char *format, ...) {
    char line[2048];
    va_list values;
    va_start(values, format);
    vsnprintf(line, sizeof line, format, values);
    va_end(values);
    size_t length = strlen(in->place.directory);
    char *from = line;
    for (char *at = strstr(line, in->place.directory); at != NULL; at = strstr(from, in->place.directory)) {
        *at = 0;
        spisor_text_add(&in->story, from);
        from = at + length;
    }
    spisor_text_add(&in->story, from);
    spisor_text_add(&in->story, "\n");
}

/** Fails the test with the story of the run so far, once for each run. */
static void complain(world *in, const char *format, ...) {
    char line[2048];
    va_list values;
    if (in->is_broken) {
        return;
    }
    va_start(values, format);
    vsnprintf(line, sizeof line, format, values);
    va_end(values);
    in->is_broken = 1;
    check_failures++;
    char *story = spisor_text_finish(&in->story);
    spisor_text_start(&in->story);
    fprintf(stderr, "seed %u, step %d: %s\n%s\n", in->seed, in->step, line, story == NULL ? "" : story);
    spisor_memory_release(story);
}

static void collect(const char *folder, const char *left_out, found_tree *tree) {
    spisor_directory_listing listing;
    if (spisor_list_directory(folder, &listing) != SPISOR_OK) {
        return;
    }
    for (size_t index = 0; index < listing.count && tree->count < MOST_FILES; index++) {
        found_file *file = &tree->files[tree->count];
        snprintf(file->path, sizeof file->path, "%s/%s", folder, listing.entries[index].name);
        if (strcmp(file->path, left_out) == 0) {
            continue;
        }
        tree->count++;
        file->text = listing.entries[index].is_directory ? NULL : read_text(file->path);
        if (listing.entries[index].is_directory) {
            char below_it[1024];
            snprintf(below_it, sizeof below_it, "%s", file->path);
            collect(below_it, left_out, tree);
        }
    }
    spisor_free_directory_listing(&listing);
}

static found_tree *tree_of(const world *in) {
    char registry[1200];
    found_tree *tree = spisor_memory_allocate_zeroed(1, sizeof *tree);
    snprintf(registry, sizeof registry, "%s/hosts", in->place.state);
    collect(in->place.root, registry, tree);
    collect(in->place.home, registry, tree);
    CHECK(tree->count < MOST_FILES);
    return tree;
}

static void release_tree(found_tree *tree) {
    for (size_t index = 0; index < tree->count; index++) {
        spisor_memory_release(tree->files[index].text);
    }
    spisor_memory_release(tree);
}

static const found_file *file_at(const found_tree *tree, const char *path) {
    for (size_t index = 0; index < tree->count; index++) {
        if (runtime_change_paths_equal(tree->files[index].path, path)) {
            return &tree->files[index];
        }
    }
    return NULL;
}

static int holds(const found_file *file, const char *word) {
    return file != NULL && file->text != NULL && strstr(file->text, word) != NULL;
}

static cJSON *registration_of(const world *in) {
    cJSON *registration = NULL;
    CHECK(runtime_registry_load(in->place.state, HOST, &registration) == RUNTIME_REGISTRY_OK);
    return registration;
}

static const cJSON *records_of(const cJSON *registration) {
    return cJSON_GetObjectItemCaseSensitive(registration, "changes");
}

static int is_in_force(const cJSON *record) {
    return !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "reversed"));
}

static int is_of(const cJSON *change, const char *kind) {
    return strcmp(runtime_json_text(change, "kind"), kind) == 0;
}

static void path_of(const world *in, const pool_place *place, char path[2048]) {
    path_below(place->is_in_home ? in->place.home : in->place.root, place->relative, path);
}

/* What the user does. */

static const char *new_word(world *in, char word[16]) {
    snprintf(word, 16, USER "%04d", in->next_word++);
    return word;
}

static void user_writes(world *in, const char *path, const char *text) {
    tell(in, "  user writes %s: %s", path, text);
    write_text(path, text);
}

static void user_sets(world *in, const char *path, const char *text, const char *key, const char *value) {
    cJSON *json = cJSON_Parse(text == NULL ? "{}" : text);
    json = json == NULL ? cJSON_CreateObject() : json;
    cJSON_DeleteItemFromObjectCaseSensitive(json, key);
    cJSON_AddStringToObject(json, key, value);
    char *written = cJSON_PrintUnformatted(json);
    user_writes(in, path, written);
    cJSON_free(written);
    cJSON_Delete(json);
}

/**
 * Takes one member of the host's out of the JSON file at path, or one line of its out of any other. A file is never
 * left without a word, since nothing would say then whose it is.
 */
static void user_takes_out(world *in, const pool_place *place) {
    char path[2048];
    char word[16];
    path_of(in, place, path);
    char *text = runtime_probe_entry(path) == RUNTIME_ENTRY_OTHER ? read_text(path) : NULL;
    char *line = text == NULL ? NULL : strstr(text, HOST_WORD);
    cJSON *json = text == NULL ? NULL : cJSON_Parse(text);
    if (json != NULL && json->child != NULL && place->kind == MEMBERS) {
        cJSON_Delete(cJSON_DetachItemFromArray(json, 0));
        char *left = cJSON_PrintUnformatted(json);
        user_sets(in, path, left, "mine", new_word(in, word));
        cJSON_free(left);
    } else if (json == NULL && line != NULL && place->kind == LINES) {
        char written[4096];
        size_t length = strcspn(line, "\n");
        *line = 0;
        snprintf(written, sizeof written, "%s%s%s", text, new_word(in, word), line + length);
        user_writes(in, path, written);
    }
    cJSON_Delete(json);
    spisor_memory_release(text);
}

static void user_edits(world *in, const pool_place *place) {
    static const char *const KEYS[] = {"editor", "theme", "mine"};
    char path[2048];
    char word[16];
    char text[4096];
    path_of(in, place, path);
    new_word(in, word);
    runtime_entry_kind found = runtime_probe_entry(path);
    if (found == RUNTIME_ENTRY_DIRECTORY) {
        snprintf(text, sizeof text, "%s/%s.txt", path, word);
        user_writes(in, text, word);
        return;
    }
    if (place->needs_folder && !is_there(in->place.root, POOL[SUB_FOLDER].relative)) {
        return;
    }
    if (place->kind == FOLDER) {
        return;
    }
    char *before = found == RUNTIME_ENTRY_MISSING ? NULL : read_text(path);
    if (place->kind == MEMBERS) {
        user_sets(in, path, before, KEYS[below(in, 3)], word);
    } else {
        int is_added = before != NULL && below(in, 2) == 0;
        const char *parted = is_added && *before != 0 && before[strlen(before) - 1] != '\n' ? "\n" : "";
        snprintf(text, sizeof text, "%s%s%s\n", is_added ? before : "", parted, word);
        user_writes(in, path, text);
    }
    spisor_memory_release(before);
}

/** Gives up every value the record keeps for a file at or beneath path, which the user deletes. */
static void give_up_beneath(world *in, const char *path) {
    cJSON *registration = registration_of(in);
    const cJSON *record;
    cJSON_ArrayForEach(record, records_of(registration)) {
        int out_of_memory = 0;
        const char *previous = runtime_json_text(record, "previous");
        size_t length = strlen(in->given_up);
        if (previous != NULL && runtime_is_within(path, runtime_entry_place(record), &out_of_memory) &&
            length + strlen(previous) + 2 < sizeof in->given_up) {
            snprintf(in->given_up + length, sizeof in->given_up - length, "%s ", previous);
        }
    }
    cJSON_Delete(registration);
}

static void user_deletes(world *in, const pool_place *place) {
    char path[2048];
    path_of(in, place, path);
    tell(in, "  user deletes %s", path);
    give_up_beneath(in, path);
    CHECK(runtime_remove_tree(path) == SPISOR_OK);
}

/** Puts a link to a file of their own in the place of a whole file, on a system that lets them. */
static void user_links(world *in, const pool_place *place) {
    char path[2048];
    char theirs[2048];
    char word[16];
    path_of(in, place, path);
    snprintf(theirs, sizeof theirs, "%s/" LINKED "%d.txt", in->place.home, in->next_word);
    if (place->kind != WHOLE_FILE || runtime_probe_entry(path) != RUNTIME_ENTRY_OTHER) {
        return;
    }
    user_writes(in, theirs, new_word(in, word));
#if !defined(_WIN32)
    CHECK(chmod(theirs, 0640) == 0);
#endif
    user_deletes(in, place);
    if (create_link(path, theirs) == 1) {
        tell(in, "  user links %s to it", path);
        links_made++;
    }
}

static void user_acts(world *in) {
    unsigned actions = below(in, 4);
    for (unsigned action = 0; action < actions; action++) {
        const pool_place *place = &POOL[below(in, POOL_SIZE)];
        unsigned chance = below(in, 20);
        if (chance == 0) {
            tell(in, "  user deletes the whole entry folder");
            give_up_beneath(in, in->place.root);
            CHECK(runtime_remove_tree(in->place.root) == SPISOR_OK);
        } else if (chance < 6) {
            user_deletes(in, place);
        } else if (chance < 9) {
            user_takes_out(in, place);
        } else if (chance == 9) {
            user_links(in, &POOL[below(in, 2) * SUB_COMMAND]);
        } else if (is_there(in->place.root, "")) {
            user_edits(in, place);
        }
    }
}

/* What a version wants. */

static void want_members(world *in, cJSON *entry, const char *folder, const pool_place *place) {
    static const char *const KEYS[] = {"editor", "theme"};
    int makes_it = !place->is_in_home || below(in, 2) == 0;
    for (size_t index = 0; index < 2; index++) {
        char value[32];
        if (below(in, 3) == 0) {
            continue;
        }
        snprintf(value, sizeof value, HOST_WORD "%u", below(in, 3));
        add_setting(entry, folder, place->relative, KEYS[index]);
        cJSON *change = cJSON_GetArrayItem(entry, cJSON_GetArraySize(entry) - 1);
        cJSON_SetValuestring(cJSON_GetObjectItemCaseSensitive(change, "value"), value);
        if (!makes_it) {
            cJSON_DeleteItemFromObjectCaseSensitive(change, "create");
        }
    }
}

static void want(world *in, cJSON *entry, const pool_place *place, place_kind kind) {
    const char *folder = place->is_in_home ? in->place.home : in->place.root;
    char text[32];
    snprintf(text, sizeof text, HOST_WORD "%u", below(in, 3));
    if (kind == WHOLE_FILE) {
        add_file(entry, folder, place->relative, text);
        cJSON_AddBoolToObject(cJSON_GetArrayItem(entry, cJSON_GetArraySize(entry) - 1), "executable",
                              below(in, 2) == 0);
    } else if (kind == FOLDER) {
        add_folder(entry, folder, place->relative);
    } else if (kind == LINES) {
        add_line(entry, folder, place->relative, text);
    } else {
        want_members(in, entry, folder, place);
    }
}

static cJSON *invented_entry(world *in) {
    cJSON *entry = cJSON_CreateArray();
    int has_folder = below(in, 4) != 0;
    add_folder(entry, in->place.root, "");
    if (has_folder) {
        want(in, entry, &POOL[SUB_FOLDER], FOLDER);
    }
    for (size_t index = 0; index < POOL_SIZE; index++) {
        const pool_place *place = &POOL[index];
        int is_possible = index != SUB_FOLDER && (has_folder || !place->needs_folder);
        if (is_possible && below(in, 3) != 0) {
            int is_another = below(in, 60) == 0;
            want(in, entry, place, is_another ? (place_kind)below(in, 4) : place->kind);
        }
    }
    return entry;
}

/* The two rules. */

static int names_path(const cJSON *left, const char *path) {
    const cJSON *item;
    cJSON_ArrayForEach(item, left) {
        if (runtime_change_paths_equal(runtime_json_text(item, "path"), path)) {
            return 1;
        }
    }
    return 0;
}

/** Whether a record in force keeps word as the value it is to give back into the file at path. */
static int is_to_be_given_back(const cJSON *records, const char *path, const char *word) {
    const cJSON *record;
    cJSON_ArrayForEach(record, records) {
        const char *previous = runtime_json_text(record, "previous");
        if (is_in_force(record) && previous != NULL && strstr(previous, word) != NULL &&
            runtime_change_paths_equal(runtime_entry_place(record), path)) {
            return 1;
        }
    }
    return 0;
}

/** Whether word, of the file at path, is there still, or beside it or in the record to be put back and then named. */
static int is_kept(const char *word, const char *path, const found_tree *after, const cJSON *records,
                   const cJSON *left) {
    if (holds(file_at(after, path), word)) {
        return 1;
    }
    if (is_to_be_given_back(records, path, word)) {
        return left == NULL || names_path(left, path);
    }
    for (size_t index = 0; index < after->count; index++) {
        if (holds(&after->files[index], word)) {
            return left == NULL || names_path(left, after->files[index].path);
        }
    }
    return 0;
}

/** The first rule; left is NULL when the settle was stopped and so had nobody to name anything to. */
static void expect_user_text_kept(world *in, const found_tree *before, const found_tree *after, const cJSON *left) {
    cJSON *registration = registration_of(in);
    for (size_t index = 0; index < before->count; index++) {
        const char *text = before->files[index].text;
        int is_stopped_write = strstr(before->files[index].path, ".tmp") != NULL;
        text = text == NULL || is_stopped_write ? "" : text;
        for (const char *at = strstr(text, USER); at != NULL; at = strstr(at + 1, USER)) {
            char word[USER_WORD_LENGTH + 1];
            snprintf(word, sizeof word, "%s", at);
            if (!is_kept(word, before->files[index].path, after, records_of(registration), left)) {
                complain(in, "%s of %s is gone without a word", word, before->files[index].path);
            }
        }
    }
    cJSON_Delete(registration);
}

/** Whether what file holds for the member record set is a value of the user's. */
static int is_users_value(const found_file *file, const cJSON *record) {
    cJSON *json = file == NULL ? NULL : cJSON_Parse(file->text);
    const char *key = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(record, "key")->child);
    const char *value = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(json, key));
    int is_users = value != NULL && strncmp(value, USER, strlen(USER)) == 0;
    cJSON_Delete(json);
    return is_users;
}

/** Whether a record in force keeps a value the user gave the member of record, which then is the one to come back. */
static int is_a_newer_value_kept(const cJSON *records, const cJSON *record) {
    const cJSON *other;
    cJSON_ArrayForEach(other, records) {
        const char *previous = runtime_json_text(other, "previous");
        if (is_in_force(other) && previous != NULL && strncmp(previous, USER, strlen(USER)) == 0 &&
            runtime_change_paths_equal(runtime_entry_place(other), runtime_entry_place(record)) &&
            cJSON_Compare(cJSON_GetObjectItemCaseSensitive(other, "key"),
                          cJSON_GetObjectItemCaseSensitive(record, "key"), 1)) {
            return 1;
        }
    }
    return 0;
}

/**
 * The first rule for what only the record held before: it is there still, or back in the file, or the user set another
 * value or deleted the file it was for; and what a stopped settle could not name is named now.
 */
static void expect_replaced_values_kept(world *in, const cJSON *records_before, const found_tree *after,
                                        const cJSON *left) {
    cJSON *registration = registration_of(in);
    const cJSON *record;
    cJSON_ArrayForEach(record, records_before) {
        const char *previous = runtime_json_text(record, "previous");
        const char *path = runtime_entry_place(record);
        if (!is_in_force(record) || previous == NULL || strncmp(previous, USER, strlen(USER)) != 0) {
            continue;
        }
        int is_in_record = is_to_be_given_back(records_of(registration), path, previous);
        int is_there_still = is_in_record || holds(file_at(after, path), previous) ||
                             strstr(in->given_up, previous) != NULL ||
                             is_a_newer_value_kept(records_of(registration), record) ||
                             is_users_value(file_at(after, path), record);
        int is_owed = is_in_record && cJSON_HasObjectItem(record, "untold");
        if (!is_there_still || (is_owed && !names_path(left, path))) {
            complain(in, "%s, which was to come back into %s, is gone or was never named", previous, path);
        }
    }
    cJSON_Delete(registration);
}

static int is_newest_of_member(const cJSON *record) {
    for (const cJSON *later = record->next; later != NULL; later = later->next) {
        if (is_in_force(later) && is_of(later, "json-key") &&
            runtime_change_paths_equal(runtime_json_text(later, "file"), runtime_json_text(record, "file")) &&
            cJSON_Compare(cJSON_GetObjectItemCaseSensitive(later, "key"),
                          cJSON_GetObjectItemCaseSensitive(record, "key"), 1)) {
            return 0;
        }
    }
    return 1;
}

/** Whether the member change sets has its value in file, or the user's own, as all of a file is that is no JSON now. */
static int has_member(const found_file *file, const cJSON *change) {
    cJSON *json = file == NULL ? NULL : cJSON_Parse(file->text);
    const char *key = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(change, "key")->child);
    const char *value = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(json, key));
    int is_users = json == NULL && holds(file, USER);
    int is_right = is_users || (value != NULL && (strncmp(value, USER, strlen(USER)) == 0 ||
                                     strcmp(value, runtime_json_text(change, "value")) == 0));
    cJSON_Delete(json);
    return is_right;
}

/** Whether a link of the user's stands at path. */
static int is_users_link(const char *path) {
    int out_of_memory = 0;
    return spisor_is_link(path, &out_of_memory);
}

/** A file behind a link of the user's keeps its rights and every byte whatever is asked of the one in its place. */
static void expect_linked_files_alone(world *in, const found_tree *tree) {
    for (size_t index = 0; index < tree->count; index++) {
        const found_file *file = &tree->files[index];
        if (strstr(file->path, LINKED) == NULL) {
            continue;
        }
#if !defined(_WIN32)
        struct stat status;
        if (stat(file->path, &status) != 0 || (status.st_mode & 07777) != 0640) {
            complain(in, "the rights of %s, which a link points to, were changed", file->path);
        }
#endif
        if (!holds(file, USER) || holds(file, HOST_WORD)) {
            complain(in, "%s, which a link points to, was changed: %s", file->path, file->text);
        }
    }
}

static int is_whole_as_recorded(const found_file *file, const cJSON *record) {
    char digest[RUNTIME_CHANGE_DIGEST_SIZE];
    if (file == NULL || file->text == NULL) {
        return 0;
    }
    runtime_change_digest((const uint8_t *)file->text, strlen(file->text), digest);
    int is_finished = runtime_json_text(record, "writing") == NULL;
    return holds(file, USER) || (is_finished && strcmp(digest, runtime_json_text(record, "digest")) == 0);
}

static int is_in_home(const world *in, const char *path) {
    return strncmp(path + strlen(in->place.directory) + 1, "home", 4) == 0;
}

/**
 * Whether record says only what an earlier entry did outside its folder, which stays recorded whatever became of it, as
 * what a plugin did there does.
 */
static int is_only_remembered(const world *in, const cJSON *entry, const cJSON *record) {
    const cJSON *change;
    cJSON_ArrayForEach(change, entry) {
        if (runtime_change_repeats(record, change)) {
            return 0;
        }
    }
    return is_in_home(in, runtime_entry_place(record));
}

/** Whether entry sets the member record set in a file it does not make, so one that is gone is not missed. */
static int is_set_unmade(const cJSON *entry, const cJSON *record) {
    const cJSON *change;
    cJSON_ArrayForEach(change, entry) {
        if (is_of(change, "json-key") && !cJSON_HasObjectItem(change, "create") &&
            runtime_change_paths_equal(runtime_json_text(change, "file"), runtime_entry_place(record))) {
            return 1;
        }
    }
    return 0;
}

static int is_true_record(const cJSON *entry, const cJSON *record, const found_tree *tree) {
    const char *path = runtime_entry_place(record);
    const found_file *file = file_at(tree, path);
    if (strcmp(runtime_json_text(record, "state"), "applied") != 0) {
        return 0;
    }
    if (is_of(record, "directory")) {
        return runtime_probe_entry(path) == RUNTIME_ENTRY_DIRECTORY;
    }
    if (is_of(record, "file")) {
        return is_whole_as_recorded(file, record);
    }
    if (file == NULL) {
        return is_set_unmade(entry, record);
    }
    return is_of(record, "json-key") ? !is_newest_of_member(record) || has_member(file, record)
                                     : holds(file, runtime_json_text(record, "line"));
}

static void complain_of(world *in, const char *what, const cJSON *change, const found_tree *tree) {
    char *text = cJSON_PrintUnformatted(change);
    const found_file *file = file_at(tree, runtime_entry_place(change));
    complain(in, "%s: %s, on the disk: %s", what, text, file == NULL || file->text == NULL ? "no file" : file->text);
    cJSON_free(text);
}

/** The first record in force about the file or folder at path, NULL for none. */
static const cJSON *record_of(const cJSON *records, const char *path) {
    const cJSON *record;
    cJSON_ArrayForEach(record, records) {
        const char *place = runtime_entry_place(record);
        if (is_in_force(record) && place != NULL && runtime_change_paths_equal(place, path)) {
            return record;
        }
    }
    return NULL;
}

static int is_wanted_text(const cJSON *entry, const char *path, const char *word) {
    const cJSON *change;
    cJSON_ArrayForEach(change, entry) {
        const char *value = runtime_json_text(change, is_of(change, "json-key") ? "value" : "line");
        if (value != NULL && strcmp(value, word) == 0 &&
            runtime_change_paths_equal(runtime_json_text(change, "file"), path)) {
            return 1;
        }
    }
    return 0;
}

/** Whether every value and line of the host's in file, which it only sets something in, is one entry wants there. */
static int holds_only_wanted(const found_file *file, const cJSON *entry) {
    for (const char *at = strstr(file->text, HOST_WORD); at != NULL; at = strstr(at + 1, HOST_WORD)) {
        char word[7];
        snprintf(word, sizeof word, "%s", at);
        if (!is_wanted_text(entry, file->path, word)) {
            return 0;
        }
    }
    return 1;
}

/** Whether what lies in the entry's folder is recorded or the user's, and holds nothing an earlier version set. */
static void expect_nothing_unrecorded(world *in, const cJSON *entry, const cJSON *records, const found_tree *tree) {
    for (size_t index = 0; index < tree->count; index++) {
        const found_file *file = &tree->files[index];
        const cJSON *record = record_of(records, file->path);
        if (is_in_home(in, file->path)) {
            continue;
        }
        if (record == NULL && !holds(file, USER)) {
            complain(in, "%s is neither recorded nor the user's: %s", file->path,
                     file->text == NULL ? "a folder" : file->text);
        }
        int is_set_in = record != NULL && !is_of(record, "file") && !is_of(record, "directory");
        if (is_set_in && file->text != NULL && !holds_only_wanted(file, entry)) {
            complain(in, "%s holds what an earlier version set: %s", file->path, file->text);
        }
    }
}

static int is_done_as_asked(const cJSON *change, const cJSON *records, const found_tree *tree) {
    const found_file *file = file_at(tree, runtime_entry_place(change));
    if (is_of(change, "directory")) {
        return runtime_probe_entry(runtime_json_text(change, "path")) == RUNTIME_ENTRY_DIRECTORY;
    }
    if (is_of(change, "json-key")) {
        return file == NULL ? !cJSON_HasObjectItem(change, "create") : has_member(file, change);
    }
    if (is_of(change, "profile-line")) {
        return holds(file, runtime_json_text(change, "line"));
    }
    const cJSON *record;
    cJSON_ArrayForEach(record, records) {
        int out_of_memory = 0;
        if (is_in_force(record) && runtime_change_repeats(record, change)) {
            return is_users_link(runtime_entry_place(record)) ||
                   !runtime_change_asks_new_content(record, change, &out_of_memory);
        }
    }
    return 0;
}

/** The second rule, and that the entry is what was asked for. */
static void expect_record_true(world *in, const cJSON *entry, const found_tree *tree) {
    cJSON *registration = registration_of(in);
    const cJSON *records = records_of(registration);
    const cJSON *each;
    cJSON_ArrayForEach(each, records) {
        if (is_in_force(each) && !is_only_remembered(in, entry, each) && !is_true_record(entry, each, tree)) {
            complain_of(in, "the record says what is not there", each, tree);
        }
    }
    cJSON_ArrayForEach(each, entry) {
        if (!is_done_as_asked(each, records, tree)) {
            complain_of(in, "the entry is not what was asked for", each, tree);
        }
    }
    expect_nothing_unrecorded(in, entry, records, tree);
    cJSON_Delete(registration);
}

/* The settles. */

/** The number of files and folders, what a stopped write left not among them, that are in other as they are in tree. */
static size_t found_in(const found_tree *tree, const found_tree *other, size_t *counted) {
    size_t same = 0;
    *counted = 0;
    for (size_t index = 0; index < tree->count; index++) {
        const found_file *file = &tree->files[index];
        if (strstr(file->path, ".tmp") == NULL) {
            const found_file *there = file_at(other, file->path);
            const char *text = file->text == NULL ? "" : file->text;
            (*counted)++;
            same += there != NULL && strcmp(there->text == NULL ? "" : there->text, text) == 0;
        }
    }
    return same;
}

static void expect_as_it_was(world *in, const found_tree *before, const char *record_before, const found_tree *after,
                             const changes_result *settled) {
    size_t counted_before = 0;
    size_t counted_after = 0;
    char *record_after = stored_registration(&in->place);
    size_t same = found_in(before, after, &counted_before);
    found_in(after, before, &counted_after);
    if (settled->status != SPISOR_REFUSED || same != counted_before || same != counted_after ||
        strcmp(record_before, record_after) != 0) {
        complain(in, "a settle refused with %d changed the entry or its record from\n%s\nto\n%s", (int)settled->status,
                 record_before, record_after);
    }
    spisor_memory_release(record_after);
}

static void expect_repeat_changes_nothing(world *in, const cJSON *entry) {
    char *before = tree_snapshot(in->place.directory, NULL);
    changes_result again = settle(&in->place, cJSON_Duplicate(entry, 1));
    char *after = tree_snapshot(in->place.directory, NULL);
    if (again.status != SPISOR_OK || strcmp(before, after) != 0) {
        complain(in, "the same entry again answered %d (%s) and left\n%s\ninstead of\n%s", (int)again.status,
                 again.detail, after, before);
    }
    cJSON_Delete(again.tree);
    spisor_memory_release(after);
    spisor_memory_release(before);
}

static void settle_here(world *in, const cJSON *entry) {
    found_tree *before = tree_of(in);
    cJSON *registration_before = registration_of(in);
    char *record_before = stored_registration(&in->place);
    changes_result settled = settle(&in->place, cJSON_Duplicate(entry, 1));
    found_tree *after = tree_of(in);
    tell(in, "  answered %d %s", (int)settled.status, settled.detail);
    expect_linked_files_alone(in, after);
    if (settled.status == SPISOR_OK) {
        settles_done++;
        expect_user_text_kept(in, before, after, settled.tree);
        expect_replaced_values_kept(in, records_of(registration_before), after, settled.tree);
        expect_record_true(in, entry, after);
        expect_repeat_changes_nothing(in, entry);
    } else {
        settles_refused++;
        expect_as_it_was(in, before, record_before, after, &settled);
    }
    cJSON_Delete(settled.tree);
    cJSON_Delete(registration_before);
    release_tree(after);
    release_tree(before);
    spisor_memory_release(record_before);
}

static int exit_code_of(child_process *child) {
#if defined(_WIN32)
    DWORD code = 1;
    WaitForSingleObject(child->handle, 60000);
    GetExitCodeProcess(child->handle, &code);
    release_child(child);
    return (int)code;
#else
    int status = 0;
    waitpid((pid_t)child->pid, &status, 0);
    release_child(child);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}

/** Settles entry in a process that ends at the given allocation, so nothing after that is done; how it ended. */
static int settle_until(const world *in, const cJSON *entry, unsigned attempt) {
    char written[2048];
    char number[16];
    path_below(in->place.directory, "entry.json", written);
    char *text = cJSON_PrintUnformatted(entry);
    write_text(written, text);
    cJSON_free(text);
    snprintf(number, sizeof number, "%u", attempt);
    const char *const arguments[] = {"stopped", in->place.state, in->place.root, written, number};
    child_process child = start_child(in->program, arguments, 5, 0, NULL);
    int code = exit_code_of(&child);
    CHECK(remove(written) == 0);
    return code;
}

static void settle_stopped(world *in, const cJSON *entry) {
    unsigned attempt = 1 + below(in, MOST_ALLOCATIONS);
    found_tree *before = tree_of(in);
    int code = settle_until(in, entry, attempt);
    found_tree *after = tree_of(in);
    tell(in, "  in a process stopped at allocation %u: %d", attempt, code);
    settles_stopped += code == SPISOR_MEMORY_STOPPED;
    if (code != 0 && code != SPISOR_MEMORY_STOPPED) {
        complain(in, "the process to be stopped ended with %d", code);
    }
    expect_user_text_kept(in, before, after, NULL);
    release_tree(after);
    release_tree(before);
}

static int be_stopped(char **arguments) {
    char *text = read_text(arguments[4]);
    cJSON *entry = cJSON_Parse(text);
    spisor_memory_stop_at(strtoull(arguments[5], NULL, 10));
    changes_result settled = changes_settle_call(arguments[2], HOST, arguments[3], entry);
    spisor_memory_fail_at(0);
    int is_answered = settled.status == SPISOR_OK || settled.status == SPISOR_REFUSED;
    cJSON_Delete(settled.tree);
    spisor_memory_release(text);
    return is_answered ? 0 : 1;
}

/** Once the host is removed nothing it wrote is left but what the user wrote into, and what the user wrote is. */
static void expect_removed(world *in) {
    tell(in, "  removed");
    found_tree *before = tree_of(in);
    cJSON *registration_before = registration_of(in);
    changes_result removed = changes_reverse_call(in->place.state, HOST);
    found_tree *after = tree_of(in);
    if (removed.status != SPISOR_OK) {
        complain(in, "the removal answered %d (%s)", (int)removed.status, removed.detail);
    }
    for (size_t index = 0; index < after->count; index++) {
        if (holds(&after->files[index], HOST_WORD) && !holds(&after->files[index], USER)) {
            complain(in, "%s stays after the removal: %s", after->files[index].path, after->files[index].text);
        }
    }
    expect_user_text_kept(in, before, after, NULL);
    expect_replaced_values_kept(in, records_of(registration_before), after, NULL);
    cJSON_Delete(removed.tree);
    cJSON_Delete(registration_before);
    release_tree(after);
    release_tree(before);
}

static void take_step(world *in) {
    cJSON *entry = in->step == STEPS ? cJSON_CreateArray() : invented_entry(in);
    char *text = cJSON_PrintUnformatted(entry);
    tell(in, "step %d", in->step);
    user_acts(in);
    tell(in, "  settles %s", text);
    cJSON_free(text);
    if (in->step < STEPS && below(in, 4) == 0) {
        settle_stopped(in, entry);
    } else {
        settle_here(in, entry);
    }
    cJSON_Delete(entry);
}

static void run_world(const char *program, unsigned seed) {
    world in;
    memset(&in, 0, sizeof in);
    in.seed = seed;
    in.random = (uint64_t)seed * 0x9E3779B97F4A7C15u + 1;
    in.program = program;
    spisor_text_start(&in.story);
    start_scratch(&in.place, "invented");
    for (in.step = 0; in.step <= STEPS && !in.is_broken; in.step++) {
        take_step(&in);
    }
    if (!in.is_broken) {
        expect_removed(&in);
    }
    finish_scratch(&in.place);
    spisor_memory_release(spisor_text_finish(&in.story));
}

/** Settles entry, which takes the place of a value of the user's and so has it to name. */
static void settle_naming(const scratch *place, cJSON *entry) {
    changes_result settled = settle(place, entry);
    CHECK(settled.status == SPISOR_OK && cJSON_GetArraySize(settled.tree) <= 1);
    cJSON_Delete(settled.tree);
}

/** Sets a member the user had, has a stopped process take it back, and wants it again; whether that one was stopped. */
static int is_set_again_after(const char *program, unsigned attempt) {
    world in;
    char path[2048];
    memset(&in, 0, sizeof in);
    in.program = program;
    start_scratch(&in.place, "given-back");
    path_below(in.place.root, "conf.json", path);
    write_text(path, "{\"editor\":\"" USER "0000\"}");
    cJSON *entry = cJSON_CreateArray();
    cJSON *none = cJSON_CreateArray();
    add_setting(entry, in.place.root, "conf.json", "editor");
    settle_naming(&in.place, cJSON_Duplicate(entry, 1));
    int code = settle_until(&in, none, attempt);
    settle_naming(&in.place, entry);
    CHECK(file_is(in.place.root, "conf.json", "{\"editor\":\"quill\"}"));
    cJSON_Delete(none);
    finish_scratch(&in.place);
    return code == SPISOR_MEMORY_STOPPED;
}

/** @implNote A value given back looks like one the user set, so only the record can say that the host did it. */
static void a_setting_stopped_on_its_way_back_is_set_again(const char *program) {
    unsigned attempt = 1;
    while (is_set_again_after(program, attempt)) {
        attempt += STOPS_APART;
    }
    CHECK(attempt > 10 * STOPS_APART);
}

int main(int count, char **arguments) {
    if (count == 6 && strcmp(arguments[1], "stopped") == 0) {
        return be_stopped(arguments);
    }
    unsigned first = count > 1 ? (unsigned)strtoul(arguments[1], NULL, 10) : FIRST_SEED;
    unsigned runs = count > 2 ? (unsigned)strtoul(arguments[2], NULL, 10) : RUNS;
    for (unsigned run = 0; run < runs && check_failures < 5; run++) {
        run_world(arguments[0], first + run);
    }
    if (count == 1) {
        a_setting_stopped_on_its_way_back_is_set_again(arguments[0]);
    }
    printf("%d settles done, %d refused, %d stopped, %d links\n", settles_done, settles_refused, settles_stopped,
           links_made);
    CHECK(count > 1 || (settles_done > settles_refused && settles_stopped > 100));
    return check_summary("changes_invented_test");
}
