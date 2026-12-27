#include "changes.h"
#include "allocation.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "abandoned_writes.h"
#include "change_kinds.h"
#include "directory_listing.h"
#include "directory_tree.h"
#include "entry_places.h"
#include "hosts_lock.h"
#include "json_service.h"
#include "json_key_change.h"
#include "kept_beside.h"
#include "lock_file_removal.h"
#include "path_entry.h"
#include "paths.h"
#include "prepared_undo.h"
#include "registry.h"
#include "spisor/file.h"
#include "spisor/path.h"
#include "json_members.h"

#define REGISTRATION_SUFFIX ".json"
#define REGISTRATION_SUFFIX_LENGTH 5
#define NO_SEQUENCE (-1.0)
#define ANOTHER_KIND_FIX "take another path for it in the entry, or remove the host first and install it again"
#define PLACE_FIX "pass the state place as an absolute path, and the id the host registered with"
/** The member of a record whose previous value nobody was told of yet. */
#define UNTOLD "untold"
#define REPLACED_FIX "set yours in that file again if you want it to stand; it stays until a version sets another"
#define LINKED_REASON                                                                                                \
    "a link of yours stands in the place of this file, so neither it nor what it points to was changed for this version"
#define LINKED_FIX "delete the link and install again to get the file, or keep yours"
/** The member of a pending record that is on its way out, not in. */
#define REVERSING "reversing"
#define LONGEST_ASIDE 4096
/** Shorter than any digest and none, so it takes the place of one without allocating. */
#define NO_DIGEST "unknown"

typedef enum undo_kind {
    UNDO_BY_REVERSAL,
    UNDO_BY_REMOVING_FILE,
    UNDO_BY_REMOVING_LOCK_FILE,
    UNDO_BY_REMOVING_DIRECTORY,
    UNDO_BY_RESTORING_FILE,
    UNDO_BY_TRUNCATING_FILE,
    UNDO_BY_RESTORING_PATH
} undo_kind;

/**
 * What undoing a change about to be performed needs, prepared before it is performed; see prepared_undo.h. A json-key
 * edit is undone by writing back the bytes it replaced, a profile line by cutting its file back to the length it had,
 * a path-entry by putting the user's PATH, or its place's Path file, back; only a change no preparation covers is undone by its reversal.
 */
typedef struct prepared_undo {
    undo_kind kind;
    spisor_prepared_path removal;
    spisor_prepared_replacement restoration;
    uint8_t *previous;
    size_t previous_length;
    runtime_path_entry_undo path;
} prepared_undo;

/** What a call does, in the order it is undone in. */
typedef enum kept_part {
    /** Made or set anew, with a record of its own. */
    PART_MADE,
    /** A file the host recorded before, written anew. */
    PART_REWRITTEN,
    /** What the user made of such a file, kept beside it. */
    PART_SET_ASIDE
} kept_part;

/**
 * A change a journal keeps: its undo, whether another record held its target, so it changed nothing shared, what part
 * of the call it is, and whether it is undone by now.
 */
struct runtime_changes_kept {
    prepared_undo undo;
    int held;
    kept_part part;
    int is_undone;
};

typedef struct prepared_child {
    const cJSON *change;
    cJSON *record;
    cJSON *entry;
    prepared_undo undo;
    int held;
    int undo_failed;
} prepared_child;

typedef struct prepared_children {
    prepared_child *items;
    size_t count;
} prepared_children;

typedef struct apply_session {
    const char *state;
    const char *host;
    const cJSON *change;
    cJSON *registration;
    runtime_changes_journal *journal;
    runtime_changes_outcome outcome;
} apply_session;

static cJSON *changes_of(const cJSON *registration) {
    return cJSON_GetObjectItemCaseSensitive(registration, "changes");
}

static int is_unreversed(const cJSON *entry) {
    return !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "reversed"));
}

static int is_pending(const cJSON *entry) {
    const char *state = runtime_json_text(entry, "state");
    return state != NULL && strcmp(state, "pending") == 0;
}

/**
 * Marks an entry applied in place.
 *
 * @implNote "applied" is as long as the "pending" it overwrites, so cJSON_SetValuestring copies it into the same
 * buffer and allocates nothing: an apply that has written its pending record cannot then run out of memory marking it.
 */
static void mark_applied(cJSON *entry) {
    cJSON_SetValuestring(cJSON_GetObjectItemCaseSensitive(entry, "state"), "applied");
}

int runtime_changes_note_reversing(cJSON *entry) {
    cJSON *state = cJSON_GetObjectItemCaseSensitive(entry, "state");
    if (!cJSON_IsString(state) || cJSON_AddTrueToObject(entry, REVERSING) == NULL) {
        return !cJSON_IsString(state);
    }
    cJSON_SetValuestring(state, "pending");
    return 1;
}

void runtime_changes_end_reversing(cJSON *entry) {
    if (is_pending(entry)) {
        mark_applied(entry);
    }
    cJSON_DeleteItemFromObjectCaseSensitive(entry, REVERSING);
}

static int mark_reversed(cJSON *entry, int drifted) {
    cJSON *flag = cJSON_CreateTrue();
    int marked = flag != NULL && (cJSON_GetObjectItemCaseSensitive(entry, "reversed") != NULL
                                      ? cJSON_ReplaceItemInObjectCaseSensitive(entry, "reversed", flag)
                                      : cJSON_AddItemToObject(entry, "reversed", flag));
    if (flag != NULL && !marked) {
        cJSON_Delete(flag);
    }
    return marked && (!drifted || cJSON_AddTrueToObject(entry, "drifted") != NULL);
}

int runtime_changes_hand_over_created(cJSON *registration, const cJSON *entry) {
    const char *file = runtime_json_text(entry, "file");
    cJSON *heir;
    if (file == NULL || !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "created"))) {
        return 1;
    }
    cJSON_ArrayForEach(heir, changes_of(registration)) {
        const char *other = runtime_json_text(heir, "file");
        if (heir != entry && other != NULL && is_unreversed(heir) && runtime_change_paths_equal(file, other)) {
            cJSON *after = cJSON_GetObjectItemCaseSensitive(heir, "after");
            if (cJSON_IsString(after)) {
                cJSON_SetValuestring(after, NO_DIGEST);
            }
            return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(heir, "created")) ||
                   cJSON_AddTrueToObject(heir, "created") != NULL;
        }
    }
    return 1;
}

/** Has a file record whose file holds other bytes than it says count as half written; 0 when memory runs out. */
static int distrust_half_written(cJSON *entry) {
    int out_of_memory = 0;
    const char *digest = runtime_json_text(entry, "digest");
    return digest == NULL || runtime_change_is_as_written(entry, &out_of_memory) ||
           (!out_of_memory && runtime_change_note_writing(entry, digest));
}

/** Settles entry, a pending one, by what is on the disk; 0 when memory runs out. */
static int settle_one_pending(cJSON *registration, cJSON *entry) {
    runtime_change_presence presence = runtime_change_is_on_disk(entry);
    if (presence == RUNTIME_CHANGE_PRESENCE_OUT_OF_MEMORY) {
        return 0;
    }
    if (presence == RUNTIME_CHANGE_PRESENT) {
        runtime_changes_end_reversing(entry);
        return distrust_half_written(entry);
    }
    if (presence != RUNTIME_CHANGE_ABSENT) {
        return 1;
    }
    if (!runtime_changes_hand_over_created(registration, entry)) {
        return 0;
    }
    if (cJSON_HasObjectItem(entry, REVERSING)) {
        runtime_changes_end_reversing(entry);
        return mark_reversed(entry, 0);
    }
    cJSON_Delete(cJSON_DetachItemViaPointer(changes_of(registration), entry));
    return 1;
}

int runtime_changes_settle_pending(cJSON *registration, int *out_of_memory) {
    cJSON *changes = changes_of(registration);
    int changed = 0;
    cJSON *entry = changes == NULL ? NULL : changes->child;
    *out_of_memory = 0;
    while (entry != NULL && !*out_of_memory) {
        cJSON *next = entry->next;
        if (is_pending(entry)) {
            *out_of_memory = !settle_one_pending(registration, entry);
            changed = !*out_of_memory;
        }
        entry = next;
    }
    return changed;
}

static const cJSON *holder_in(const cJSON *registration, const cJSON *record) {
    const cJSON *entry;
    cJSON_ArrayForEach(entry, changes_of(registration)) {
        if (entry != record && is_unreversed(entry) && runtime_change_same_target(entry, record)) {
            return entry;
        }
    }
    return NULL;
}

static int is_registration_of_another(const spisor_directory_entry *entry, const char *host) {
    size_t length = strlen(entry->name);
    return !entry->is_directory && length > REGISTRATION_SUFFIX_LENGTH &&
           strcmp(entry->name + length - REGISTRATION_SUFFIX_LENGTH, REGISTRATION_SUFFIX) == 0 &&
           !(length - REGISTRATION_SUFFIX_LENGTH == strlen(host) &&
             strncmp(entry->name, host, length - REGISTRATION_SUFFIX_LENGTH) == 0);
}

static void search_registration(const char *state, const char *file_name, const cJSON *record,
                                runtime_changes_holders *holders) {
    size_t id_length = strlen(file_name) - REGISTRATION_SUFFIX_LENGTH;
    char *id = spisor_memory_allocate(id_length + 1);
    if (id == NULL) {
        holders->failed = 1;
        return;
    }
    memcpy(id, file_name, id_length);
    id[id_length] = '\0';
    cJSON *registration = NULL;
    runtime_registry_answer loaded = runtime_registry_load(state, id, &registration);
    spisor_memory_release(id);
    if (loaded == RUNTIME_REGISTRY_UNREADABLE) {
        holders->unreadable = 1;
    } else if (loaded == RUNTIME_REGISTRY_OUT_OF_MEMORY) {
        holders->failed = 1;
    } else if (loaded == RUNTIME_REGISTRY_OK && holder_in(registration, record) != NULL) {
        holders->holder = cJSON_Duplicate(holder_in(registration, record), 1);
        holders->failed = holders->holder == NULL;
    }
    cJSON_Delete(registration);
}

static void search_other_registrations(const char *state, const char *host, const cJSON *record,
                                       runtime_changes_holders *holders) {
    const char *segments[2] = {state, "hosts"};
    char *directory = spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, 2);
    spisor_directory_listing listing = {NULL, 0};
    spisor_status listed = directory == NULL ? SPISOR_OUT_OF_MEMORY : spisor_list_directory(directory, &listing);
    if (listed != SPISOR_OK) {
        spisor_memory_release(directory);
        holders->failed = listed == SPISOR_OUT_OF_MEMORY;
        holders->unreadable = !holders->failed;
        return;
    }
    spisor_memory_release(directory);
    for (size_t index = 0; index < listing.count && holders->holder == NULL && !holders->failed; index++) {
        if (is_registration_of_another(&listing.entries[index], host)) {
            search_registration(state, listing.entries[index].name, record, holders);
        }
    }
    spisor_free_directory_listing(&listing);
}

runtime_changes_holders runtime_changes_find_holder(const char *state, const char *host, const cJSON *registration,
                                                    const cJSON *record) {
    runtime_changes_holders holders = {NULL, 0, 0};
    if (!runtime_change_is_shared(runtime_json_text(record, "kind"))) {
        return holders;
    }
    const cJSON *own = holder_in(registration, record);
    if (own != NULL) {
        holders.holder = cJSON_Duplicate(own, 1);
        holders.failed = holders.holder == NULL;
        return holders;
    }
    search_other_registrations(state, host, record, &holders);
    return holders;
}

static runtime_changes_outcome outcome_of(runtime_changes_answer answer, const char *reason) {
    runtime_changes_outcome outcome;
    outcome.answer = answer;
    outcome.sequence = 0;
    outcome.fix = NULL;
    snprintf(outcome.reason, sizeof outcome.reason, "%s", reason);
    return outcome;
}

static runtime_changes_outcome refused_with(const char *reason, const char *fix) {
    runtime_changes_outcome outcome = outcome_of(RUNTIME_CHANGES_REFUSED, reason);
    outcome.fix = fix;
    return outcome;
}

static void conclude(apply_session *session, runtime_changes_answer answer, const char *reason) {
    session->outcome = outcome_of(answer, reason);
}

static runtime_changes_outcome refusal_of_load(runtime_registry_answer loaded, const char *host) {
    char reason[1024];
    switch (loaded) {
    case RUNTIME_REGISTRY_ABSENT:
        snprintf(reason, sizeof reason, "the host %s is not registered, so its change could not be recorded", host);
        return refused_with(reason, "register the host, then make the change again");
    case RUNTIME_REGISTRY_UNREADABLE:
        snprintf(reason, sizeof reason, "the registration of host %s is not readable; it was left unchanged", host);
        return refused_with(reason, "repair or restore the registration, then try again");
    case RUNTIME_REGISTRY_INVALID:
        return refused_with("the host id is not a portable path segment", "send the id the host registered with");
    default:
        return outcome_of(RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
    }
}

/**
 * @implNote The registration's nextSequence counter outlives the entries, so the number of a
 * withdrawn or dropped record is never handed out again; the highest stored sequence still counts
 * for a registration written before the counter existed.
 */
static long next_sequence(const cJSON *registration) {
    const cJSON *counter = cJSON_GetObjectItemCaseSensitive(registration, "nextSequence");
    long highest = cJSON_IsNumber(counter) ? (long)counter->valuedouble - 1 : 0;
    const cJSON *entry;
    cJSON_ArrayForEach(entry, changes_of(registration)) {
        const cJSON *sequence = cJSON_GetObjectItemCaseSensitive(entry, "sequence");
        if (cJSON_IsNumber(sequence) && (long)sequence->valuedouble > highest) {
            highest = (long)sequence->valuedouble;
        }
    }
    return highest + 1;
}

static int move_members(cJSON *target, cJSON *source) {
    while (source->child != NULL) {
        cJSON *member = cJSON_DetachItemViaPointer(source, source->child);
        if (!cJSON_AddItemToObject(target, member->string, member)) {
            cJSON_Delete(member);
            return 0;
        }
    }
    return 1;
}

static cJSON *pending_entry(long sequence, const char *kind, cJSON *record) {
    cJSON *entry = cJSON_CreateObject();
    int complete = entry != NULL && cJSON_AddNumberToObject(entry, "sequence", (double)sequence) != NULL &&
                   cJSON_AddStringToObject(entry, "kind", kind) != NULL &&
                   cJSON_AddStringToObject(entry, "state", "pending") != NULL &&
                   cJSON_AddFalseToObject(entry, "reversed") != NULL && move_members(entry, record);
    cJSON_Delete(record);
    if (!complete) {
        cJSON_Delete(entry);
        return NULL;
    }
    return entry;
}

static runtime_registry_answer store(apply_session *session) {
    return runtime_registry_store(session->state, session->registration);
}

static void conclude_unwritable(apply_session *session) {
    char reason[1024];
    snprintf(reason, sizeof reason, "the registration of host %s could not be written under %s; nothing was changed",
             session->host, session->state);
    conclude(session, RUNTIME_CHANGES_FAILED, reason);
}

/** Stores the registration; 0 having concluded the session when it could not be written or memory ran out. */
static int stored(apply_session *session) {
    runtime_registry_answer answer = store(session);
    if (answer == RUNTIME_REGISTRY_OUT_OF_MEMORY) {
        conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
    } else if (answer != RUNTIME_REGISTRY_OK) {
        conclude_unwritable(session);
    }
    return answer == RUNTIME_REGISTRY_OK;
}

static runtime_changes_answer answer_of_step(runtime_change_step step) {
    if (step == RUNTIME_CHANGE_REFUSED) {
        return RUNTIME_CHANGES_REFUSED;
    }
    return step == RUNTIME_CHANGE_OUT_OF_MEMORY ? RUNTIME_CHANGES_OUT_OF_MEMORY : RUNTIME_CHANGES_FAILED;
}

/** Concludes with answer, or with OUT_OF_MEMORY when memory ran out storing what came before it. */
static void conclude_stored(apply_session *session, runtime_registry_answer stored, runtime_changes_answer answer,
                            const char *reason) {
    if (stored == RUNTIME_REGISTRY_OUT_OF_MEMORY) {
        conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
    } else {
        conclude(session, answer, reason);
    }
}

static void withdraw(apply_session *session, cJSON *entry, runtime_change_step step, const char *reason) {
    cJSON_Delete(cJSON_DetachItemViaPointer(changes_of(session->registration), entry));
    conclude_stored(session, store(session), answer_of_step(step), reason);
}

static int is_created_json_file(const cJSON *entry) {
    return strcmp(runtime_json_text(entry, "kind"), "json-key") == 0 &&
           cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "created"));
}

static void release_undo(prepared_undo *undo) {
    spisor_release_prepared_path(&undo->removal);
    spisor_release_prepared_replacement(&undo->restoration);
    spisor_memory_release(undo->previous);
    undo->previous = NULL;
    if (undo->kind == UNDO_BY_RESTORING_PATH) {
        runtime_path_entry_release_undo(&undo->path);
    }
}

/** Prepares undoing an edit of the file at path, which `kind` names when the file is there, removal when it is not. */
static spisor_status prepare_file_undo(const char *path, undo_kind kind, prepared_undo *undo) {
    spisor_file_presence presence = spisor_probe_file(path);
    if (presence == SPISOR_FILE_OUT_OF_MEMORY) {
        return SPISOR_OUT_OF_MEMORY;
    }
    if (presence != SPISOR_FILE_PRESENT) {
        undo->kind = UNDO_BY_REMOVING_FILE;
        return spisor_prepare_path(path, &undo->removal);
    }
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    undo->previous = spisor_read_file_reporting(path, &undo->previous_length, &outcome);
    if (undo->previous == NULL) {
        return outcome == SPISOR_READ_OUT_OF_MEMORY ? SPISOR_OUT_OF_MEMORY : SPISOR_REFUSED;
    }
    undo->kind = kind;
    if (kind == UNDO_BY_RESTORING_FILE) {
        return spisor_prepare_replacement(path, &undo->restoration);
    }
    spisor_memory_release(undo->previous);
    undo->previous = NULL;
    return spisor_prepare_path(path, &undo->removal);
}

/** A path-entry kept in a place is undone as its Path file, one kept in the user's own PATH by putting that back. */
static spisor_status prepare_path_entry_undo(const cJSON *entry, prepared_undo *undo) {
    char *file = NULL;
    if (!runtime_path_entry_place_file(entry, &file)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    if (file != NULL) {
        spisor_status prepared = prepare_file_undo(file, UNDO_BY_RESTORING_FILE, undo);
        spisor_memory_release(file);
        return prepared;
    }
    undo->kind = UNDO_BY_RESTORING_PATH;
    return runtime_path_entry_prepare_undo(&undo->path);
}

static spisor_status prepare_kind_undo(const cJSON *entry, prepared_undo *undo) {
    const char *kind = runtime_json_text(entry, "kind");
    if (strcmp(kind, "file") == 0 || strcmp(kind, "directory") == 0) {
        undo->kind = runtime_change_is_lock_file(entry) ? UNDO_BY_REMOVING_LOCK_FILE
                     : strcmp(kind, "file") == 0        ? UNDO_BY_REMOVING_FILE
                                                        : UNDO_BY_REMOVING_DIRECTORY;
        return spisor_prepare_path(runtime_json_text(entry, "path"), &undo->removal);
    }
    if (is_created_json_file(entry)) {
        undo->kind = UNDO_BY_REMOVING_FILE;
        return spisor_prepare_path(runtime_json_text(entry, "file"), &undo->removal);
    }
    if (strcmp(kind, "json-key") == 0 || strcmp(kind, "profile-line") == 0) {
        undo_kind edit = strcmp(kind, "json-key") == 0 ? UNDO_BY_RESTORING_FILE : UNDO_BY_TRUNCATING_FILE;
        return prepare_file_undo(runtime_json_text(entry, "file"), edit, undo);
    }
    if (strcmp(kind, "path-entry") == 0) {
        return prepare_path_entry_undo(entry, undo);
    }
    return SPISOR_OK;
}

/** @implNote What cannot be prepared (a target that is not UTF-8, a Path that is no string) is left to its reversal. */
static spisor_status prepare_undo(const cJSON *entry, prepared_undo *undo) {
    memset(undo, 0, sizeof *undo);
    undo->kind = UNDO_BY_REVERSAL;
    spisor_status prepared = prepare_kind_undo(entry, undo);
    if (prepared != SPISOR_OK) {
        release_undo(undo);
        memset(undo, 0, sizeof *undo);
        undo->kind = UNDO_BY_REVERSAL;
    }
    return prepared == SPISOR_REFUSED ? SPISOR_OK : prepared;
}

static int is_undone_as_prepared(const prepared_undo *undo) {
    switch (undo->kind) {
    case UNDO_BY_REMOVING_FILE:
        return spisor_remove_prepared_file(&undo->removal);
    case UNDO_BY_REMOVING_LOCK_FILE:
        return runtime_remove_lock_file(&undo->removal) == SPISOR_LOCK_REMOVED;
    case UNDO_BY_REMOVING_DIRECTORY:
        return spisor_remove_prepared_directory(&undo->removal);
    case UNDO_BY_RESTORING_FILE:
        return spisor_replace_prepared(&undo->restoration, undo->previous, undo->previous_length);
    case UNDO_BY_TRUNCATING_FILE:
        return spisor_truncate_prepared_file(&undo->removal, undo->previous_length);
    case UNDO_BY_RESTORING_PATH:
        return runtime_path_entry_restore(&undo->path);
    default:
        return 0;
    }
}

/** Whether entry, just performed, is undone; a change another record held changed nothing shared, so it has none. */
static int is_undone(const cJSON *entry, const prepared_undo *undo, int held) {
    if (held) {
        return 1;
    }
    if (undo->kind != UNDO_BY_REVERSAL) {
        return is_undone_as_prepared(undo);
    }
    runtime_change_note ignored = {""};
    return runtime_change_reverse(entry, 0, &ignored) == RUNTIME_CHANGE_REVERSED;
}

/** Marks that a change of the call stayed on the disk with a record the journal did not keep. */
static void journal_left_a_change(runtime_changes_journal *journal) {
    if (journal != NULL) {
        journal->whole = 0;
    }
}

/** Whether journal has room for more changes, so keeping them later allocates nothing; always with no journal. */
static int journal_has_room(runtime_changes_journal *journal, size_t more) {
    if (journal == NULL || journal->count + more <= journal->capacity) {
        return 1;
    }
    size_t capacity = (journal->count + more) * 2;
    runtime_changes_kept *kept = spisor_memory_reallocate(journal->kept, capacity * sizeof *kept);
    if (kept == NULL) {
        return 0;
    }
    journal->kept = kept;
    double *sequences = spisor_memory_reallocate(journal->sequences, capacity * sizeof *sequences);
    if (sequences == NULL) {
        return 0;
    }
    journal->sequences = sequences;
    journal->capacity = capacity;
    return 1;
}

/** Moves undo into journal, which has room, leaving it empty; with no journal it stays its owner's to release. */
static void keep_undo(runtime_changes_journal *journal, const cJSON *entry, prepared_undo *undo, int held) {
    if (journal == NULL) {
        return;
    }
    runtime_changes_kept kept = {*undo, held, PART_MADE, 0};
    journal->kept[journal->count] = kept;
    journal->sequences[journal->count] = cJSON_GetObjectItemCaseSensitive(entry, "sequence")->valuedouble;
    journal->count++;
    memset(undo, 0, sizeof *undo);
    undo->kind = UNDO_BY_REVERSAL;
}

/**
 * Undoes a change whose applied record memory ran out storing, so the answer of out of memory changed nothing; a
 * change that cannot be undone keeps its pending record on the disk, which the next apply or reverse completes.
 */
static void undo_unstored(apply_session *session, cJSON *entry, const prepared_undo *undo, int held) {
    if (is_undone(entry, undo, held)) {
        cJSON_Delete(cJSON_DetachItemViaPointer(changes_of(session->registration), entry));
        store(session);
    } else {
        journal_left_a_change(session->journal);
    }
    conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
}

/**
 * Performs the change and stores it applied, undoing it with what undo prepared when memory runs out storing it:
 * whether it was recorded.
 */
static int performed_prepared(apply_session *session, cJSON *entry, const prepared_undo *undo, int held) {
    runtime_change_note note = {""};
    runtime_change_step step = runtime_change_perform(session->change, entry, &note);
    if (step != RUNTIME_CHANGE_DONE) {
        withdraw(session, entry, step, note.detail);
        return 0;
    }
    mark_applied(entry);
    if (store(session) == RUNTIME_REGISTRY_OUT_OF_MEMORY) {
        undo_unstored(session, entry, undo, held);
        return 0;
    }
    conclude(session, RUNTIME_CHANGES_RECORDED, "");
    session->outcome.sequence = (long)cJSON_GetObjectItemCaseSensitive(entry, "sequence")->valuedouble;
    return 1;
}

/**
 * @implNote A record marked applied that could not be stored stays pending on the disk, and the next
 * apply or reverse completes it from the disk, so the change is answered RECORDED either way, unless
 * memory ran out storing it.
 */
static void perform_recorded(apply_session *session, cJSON *entry, int held) {
    prepared_undo undo;
    if (prepare_undo(entry, &undo) == SPISOR_OUT_OF_MEMORY || !journal_has_room(session->journal, 1)) {
        release_undo(&undo);
        withdraw(session, entry, RUNTIME_CHANGE_OUT_OF_MEMORY, "memory ran out");
        return;
    }
    if (performed_prepared(session, entry, &undo, held)) {
        keep_undo(session->journal, entry, &undo, held);
    }
    release_undo(&undo);
}

static int set_counter(cJSON *registration, long next) {
    cJSON *counter = cJSON_GetObjectItemCaseSensitive(registration, "nextSequence");
    if (counter != NULL) {
        cJSON_SetNumberValue(counter, (double)next);
        return 1;
    }
    return cJSON_AddNumberToObject(registration, "nextSequence", (double)next) != NULL;
}

static void record_and_perform(apply_session *session, cJSON *record, int held) {
    long sequence = next_sequence(session->registration);
    cJSON *entry = pending_entry(sequence, runtime_json_text(session->change, "kind"), record);
    if (entry == NULL || !set_counter(session->registration, sequence + 1) ||
        !cJSON_AddItemToArray(changes_of(session->registration), entry)) {
        cJSON_Delete(entry);
        conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
        return;
    }
    if (!stored(session)) {
        return;
    }
    perform_recorded(session, entry, held);
}

static int ensure_changes_list(cJSON *registration) {
    return cJSON_IsArray(changes_of(registration)) || cJSON_AddArrayToObject(registration, "changes") != NULL;
}

static void conclude_step(apply_session *session, runtime_change_step step, const char *reason) {
    conclude(session, answer_of_step(step), reason);
}

static long sequence_of(const cJSON *entry) {
    return (long)cJSON_GetObjectItemCaseSensitive(entry, "sequence")->valuedouble;
}

/** Whether both set the same member of the same file, to whatever value. */
static int sets_same_member(const cJSON *entry, const cJSON *change) {
    const cJSON *key = cJSON_GetObjectItemCaseSensitive(change, "key");
    const char *file = runtime_json_text(entry, "file");
    return key != NULL && file != NULL && cJSON_Compare(key, cJSON_GetObjectItemCaseSensitive(entry, "key"), 1) &&
           runtime_change_paths_equal(file, runtime_json_text(change, "file"));
}

/**
 * This host's own unreversed record of what change asks for, or NULL. Of the records that set one member only the
 * newest says what the host set there last, so a value set before that one is asked for anew.
 *
 * @implNote A host re-applies its changes on every start, so a repeat must answer the record it
 * already has; recording it again as held would grow the registration without bound.
 */
static cJSON *own_record_of(cJSON *registration, const cJSON *change) {
    cJSON *own = NULL;
    cJSON *entry;
    cJSON_ArrayForEach(entry, changes_of(registration)) {
        int is_newer = is_unreversed(entry) && (own == NULL || sets_same_member(entry, change));
        if (is_newer && (runtime_change_repeats(entry, change) || sets_same_member(entry, change))) {
            own = runtime_change_repeats(entry, change) ? entry : NULL;
        }
    }
    return own;
}

static void conclude_held_already(apply_session *session, const cJSON *own) {
    conclude(session, RUNTIME_CHANGES_UNNEEDED, "");
    session->outcome.sequence = sequence_of(own);
}

static void discard_prepared(prepared_children *prepared) {
    for (size_t index = 0; index < prepared->count; index++) {
        cJSON_Delete(prepared->items[index].record);
        release_undo(&prepared->items[index].undo);
    }
    spisor_memory_release(prepared->items);
}

static runtime_change_step prepare_child(apply_session *session, const cJSON *child, prepared_children *prepared,
                                         runtime_change_note *note) {
    runtime_changes_holders holders =
        runtime_changes_find_holder(session->state, session->host, session->registration, child);
    if (holders.failed) {
        snprintf(note->detail, sizeof note->detail, "memory ran out");
        return RUNTIME_CHANGE_OUT_OF_MEMORY;
    }
    cJSON *record = NULL;
    runtime_change_step step = runtime_change_prepare(child, holders.holder, &record, note);
    if (step == RUNTIME_CHANGE_DONE) {
        prepared_child *item = &prepared->items[prepared->count++];
        item->change = child;
        item->record = record;
        item->entry = NULL;
        memset(&item->undo, 0, sizeof item->undo);
        item->undo.kind = UNDO_BY_REVERSAL;
        item->held = holders.holder != NULL;
        item->undo_failed = 0;
    }
    cJSON_Delete(holders.holder);
    return step;
}

/**
 * Prepares every child this host does not already hold; answers 1 when none refused or failed, else
 * concludes the session and answers 0.
 */
static int prepare_children(apply_session *session, const cJSON *children, prepared_children *prepared) {
    prepared->count = 0;
    prepared->items = spisor_memory_allocate_zeroed((size_t)cJSON_GetArraySize(children) + 1, sizeof *prepared->items);
    if (prepared->items == NULL) {
        conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
        return 0;
    }
    const cJSON *child;
    cJSON_ArrayForEach(child, children) {
        if (own_record_of(session->registration, child) != NULL) {
            continue;
        }
        runtime_change_note note = {""};
        runtime_change_step step = prepare_child(session, child, prepared, &note);
        if (step != RUNTIME_CHANGE_DONE && step != RUNTIME_CHANGE_UNNEEDED) {
            conclude_step(session, step, note.detail);
            return 0;
        }
    }
    return 1;
}

static int add_child_entries(apply_session *session, long parent_sequence, long first_sequence,
                             prepared_children *prepared) {
    cJSON *changes = changes_of(session->registration);
    for (size_t index = 0; index < prepared->count; index++) {
        prepared_child *item = &prepared->items[index];
        item->entry =
            pending_entry(first_sequence + (long)index, runtime_json_text(item->change, "kind"), item->record);
        item->record = NULL;
        if (item->entry == NULL || cJSON_AddNumberToObject(item->entry, "parent", (double)parent_sequence) == NULL ||
            !cJSON_AddItemToArray(changes, item->entry)) {
            cJSON_Delete(item->entry);
            item->entry = NULL;
            return 0;
        }
    }
    return 1;
}

/** Withdraws the family, but keeps, as applied, every child whose undo failed and then its new parent. */
static runtime_registry_answer withdraw_family(apply_session *session, cJSON *new_parent,
                                               prepared_children *prepared) {
    cJSON *changes = changes_of(session->registration);
    int kept = 0;
    for (size_t index = 0; index < prepared->count; index++) {
        prepared_child *item = &prepared->items[index];
        if (item->entry != NULL && item->undo_failed) {
            mark_applied(item->entry);
            journal_left_a_change(session->journal);
            kept = 1;
        } else if (item->entry != NULL) {
            cJSON_Delete(cJSON_DetachItemViaPointer(changes, item->entry));
        }
        item->entry = NULL;
    }
    if (new_parent != NULL && kept) {
        mark_applied(new_parent);
    } else if (new_parent != NULL) {
        cJSON_Delete(cJSON_DetachItemViaPointer(changes, new_parent));
    }
    return store(session);
}

/**
 * @implNote A child that cannot be performed undoes the children performed before it, under the same
 * lock and with what was prepared for each, so a failed apply leaves neither a line nor a record
 * behind; a child whose undo fails is marked, so its record is kept with its line.
 */
static void undo_performed(prepared_children *prepared, size_t performed) {
    for (size_t index = performed; index > 0; index--) {
        prepared_child *item = &prepared->items[index - 1];
        item->undo_failed = !is_undone(item->entry, &item->undo, item->held);
    }
}

/** Prepares the undo of every child and of the new parent, and room to keep them: whether memory sufficed. */
static int prepared_family_undos(apply_session *session, cJSON *new_parent, prepared_children *prepared,
                                 prepared_undo *parent_undo) {
    spisor_status status = new_parent == NULL ? SPISOR_OK : prepare_undo(new_parent, parent_undo);
    for (size_t index = 0; index < prepared->count && status != SPISOR_OUT_OF_MEMORY; index++) {
        status = prepare_undo(prepared->items[index].entry, &prepared->items[index].undo);
    }
    return status != SPISOR_OUT_OF_MEMORY && journal_has_room(session->journal, prepared->count + 1);
}

static void keep_family(runtime_changes_journal *journal, cJSON *new_parent, prepared_children *prepared,
                        prepared_undo *parent_undo) {
    for (size_t index = 0; index < prepared->count; index++) {
        keep_undo(journal, prepared->items[index].entry, &prepared->items[index].undo, prepared->items[index].held);
    }
    if (new_parent != NULL) {
        keep_undo(journal, new_parent, parent_undo, 0);
    }
}

static void mark_family_applied(cJSON *new_parent, prepared_children *prepared) {
    if (new_parent != NULL) {
        mark_applied(new_parent);
    }
    for (size_t index = 0; index < prepared->count; index++) {
        mark_applied(prepared->items[index].entry);
    }
}

static void perform_prepared_family(apply_session *session, cJSON *new_parent, long parent_sequence,
                                    prepared_children *prepared, prepared_undo *parent_undo) {
    runtime_change_note note = {""};
    runtime_change_step step = RUNTIME_CHANGE_DONE;
    size_t performed = 0;
    while (step == RUNTIME_CHANGE_DONE && performed < prepared->count) {
        step = runtime_change_perform(prepared->items[performed].change, prepared->items[performed].entry, &note);
        performed += step == RUNTIME_CHANGE_DONE;
    }
    if (step == RUNTIME_CHANGE_DONE && new_parent != NULL) {
        step = runtime_change_perform(session->change, new_parent, &note);
    }
    if (step != RUNTIME_CHANGE_DONE) {
        undo_performed(prepared, performed);
        if (withdraw_family(session, new_parent, prepared) == RUNTIME_REGISTRY_OUT_OF_MEMORY) {
            conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
        } else {
            conclude_step(session, step, note.detail);
        }
        return;
    }
    mark_family_applied(new_parent, prepared);
    keep_family(session->journal, new_parent, prepared, parent_undo);
    conclude_stored(session, store(session), RUNTIME_CHANGES_RECORDED, "");
    session->outcome.sequence = parent_sequence;
}

static void perform_family(apply_session *session, cJSON *new_parent, long parent_sequence,
                           prepared_children *prepared) {
    prepared_undo parent_undo;
    memset(&parent_undo, 0, sizeof parent_undo);
    parent_undo.kind = UNDO_BY_REVERSAL;
    if (!prepared_family_undos(session, new_parent, prepared, &parent_undo)) {
        conclude_stored(session, withdraw_family(session, new_parent, prepared), RUNTIME_CHANGES_OUT_OF_MEMORY,
                        "memory ran out");
    } else {
        perform_prepared_family(session, new_parent, parent_sequence, prepared, &parent_undo);
    }
    release_undo(&parent_undo);
}

/** Records the children, under a new parent made from parent_record, or under existing_parent when it is NULL. */
static void record_family(apply_session *session, cJSON *parent_record, long existing_parent,
                          prepared_children *prepared) {
    long next = next_sequence(session->registration);
    long parent_sequence = parent_record != NULL ? next : existing_parent;
    long first_child = parent_record != NULL ? next + 1 : next;
    cJSON *new_parent = NULL;
    if (parent_record != NULL) {
        new_parent = pending_entry(next, runtime_json_text(session->change, "kind"), parent_record);
        if (new_parent == NULL || !cJSON_AddItemToArray(changes_of(session->registration), new_parent)) {
            cJSON_Delete(new_parent);
            conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
            return;
        }
    }
    if (!add_child_entries(session, parent_sequence, first_child, prepared) ||
        !set_counter(session->registration, first_child + (long)prepared->count)) {
        conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
        return;
    }
    if (!stored(session)) {
        return;
    }
    perform_family(session, new_parent, parent_sequence, prepared);
}

static void record_new_family(apply_session *session, prepared_children *prepared) {
    cJSON *parent_record = NULL;
    runtime_change_note note = {""};
    runtime_change_step step = runtime_change_prepare(session->change, NULL, &parent_record, &note);
    if (step == RUNTIME_CHANGE_DONE) {
        record_family(session, parent_record, 0, prepared);
    } else if (step == RUNTIME_CHANGE_UNNEEDED) {
        conclude(session, RUNTIME_CHANGES_UNNEEDED, "");
    } else {
        conclude_step(session, step, note.detail);
    }
}

/**
 * @implNote The change and its children are stored pending together before any is performed, and
 * marked applied together after, so settling pending records treats each of them as it treats a
 * single change. Nothing is recorded when every child is already the user's or this host's; a child
 * new since this host's earlier apply joins that apply's parent.
 */
static void apply_with_children(apply_session *session, const cJSON *children) {
    cJSON *own = own_record_of(session->registration, session->change);
    prepared_children prepared;
    if (!prepare_children(session, children, &prepared)) {
        discard_prepared(&prepared);
        return;
    }
    if (prepared.count == 0 && own != NULL) {
        conclude_held_already(session, own);
    } else if (prepared.count == 0) {
        conclude(session, RUNTIME_CHANGES_UNNEEDED, "");
    } else if (own != NULL) {
        record_family(session, NULL, sequence_of(own), &prepared);
    } else {
        record_new_family(session, &prepared);
    }
    discard_prepared(&prepared);
}

/** Keeps the undo of what has no record of the call's own, and so is never reversed by one. */
static void keep_unrecorded(runtime_changes_journal *journal, const cJSON *own, prepared_undo *undo, kept_part part) {
    keep_undo(journal, own, undo, 0);
    if (journal != NULL) {
        journal->sequences[journal->count - 1] = NO_SEQUENCE;
        journal->kept[journal->count - 1].part = part;
    }
}

/** Rewrites the file own records, noting before what is written and after that it was: whether all of it was done. */
static int rewritten(apply_session *session, cJSON *own) {
    runtime_change_note note = {""};
    runtime_change_step step = runtime_change_begin_rewrite(session->change, own, &note);
    if (step == RUNTIME_CHANGE_DONE && !stored(session)) {
        return 0;
    }
    if (step == RUNTIME_CHANGE_DONE) {
        step = runtime_change_rewrite(session->change, own, &note);
    }
    if (step != RUNTIME_CHANGE_DONE) {
        conclude_step(session, step, note.detail);
        return 0;
    }
    return stored(session);
}

/** Rewrites as rewritten, putting the registration as it was and then the file back when it cannot. */
static int rewritten_or_put_back(apply_session *session, cJSON *own, const prepared_undo *undo) {
    runtime_registry_snapshot before;
    runtime_registry_answer taken = runtime_registry_take_snapshot(session->state, session->host, &before);
    if (taken == RUNTIME_REGISTRY_OUT_OF_MEMORY) {
        conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
        return 0;
    }
    int is_rewritten = rewritten(session, own);
    if (is_rewritten) {
        conclude_held_already(session, own);
    } else if (!is_undone_as_prepared(undo) || !runtime_registry_put_back(&before)) {
        journal_left_a_change(session->journal);
    }
    runtime_registry_release_snapshot(&before);
    return is_rewritten;
}

/**
 * @implNote What is written is noted in the record before, so a stop in between leaves both contents known as the
 * host's, and the next apply writes the file whatever it asks for. A file that cannot be read could not be given back,
 * so a call that may be taken back leaves it.
 */
static void rewrite_own_file(apply_session *session, cJSON *own) {
    prepared_undo undo;
    memset(&undo, 0, sizeof undo);
    spisor_status prepared = prepare_file_undo(runtime_json_text(own, "path"), UNDO_BY_RESTORING_FILE, &undo);
    if (prepared == SPISOR_OUT_OF_MEMORY || !journal_has_room(session->journal, 1)) {
        conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
    } else if (prepared != SPISOR_OK && session->journal != NULL) {
        char reason[1024];
        snprintf(reason, sizeof reason, "the host's file cannot be read, so it was not rewritten: %s",
                 runtime_json_text(own, "path"));
        conclude(session, RUNTIME_CHANGES_FAILED, reason);
    } else if (rewritten_or_put_back(session, own, &undo)) {
        keep_unrecorded(session->journal, own, &undo, PART_REWRITTEN);
    }
    release_undo(&undo);
}

/** Removes what a replace set aside for a running image own records, once it has exited; 0 when memory runs out. */
static int remove_set_aside(const cJSON *own) {
    const cJSON *kind = cJSON_GetObjectItemCaseSensitive(own, "kind");
    const cJSON *path = cJSON_GetObjectItemCaseSensitive(own, "path");
    int is_file = cJSON_IsString(kind) && strcmp(kind->valuestring, "file") == 0 && cJSON_IsString(path);
    return !is_file || spisor_remove_set_aside(path->valuestring) >= 0;
}

/**
 * Leaves a link the user put in the place of own's file, which a settle names and any other call refuses.
 *
 * @implNote Before anything is prepared, since giving back a file read through the link would replace the link.
 */
static void leave_link(apply_session *session, const cJSON *own) {
    char reason[1024];
    if (session->journal != NULL && session->journal->names_links) {
        conclude_held_already(session, own);
        return;
    }
    snprintf(reason, sizeof reason, "a link now stands where the host's file was; it was left unchanged: %s",
             runtime_entry_place(own));
    conclude(session, RUNTIME_CHANGES_REFUSED, reason);
}

/** Answers a change the host already holds, rewriting its file first when it asks for other content. */
static void apply_held_already(apply_session *session, cJSON *own) {
    int out_of_memory = !remove_set_aside(own);
    int is_new_content = !out_of_memory && runtime_change_asks_new_content(own, session->change, &out_of_memory);
    int is_linked = is_new_content && !out_of_memory && spisor_is_link(runtime_entry_place(own), &out_of_memory);
    if (out_of_memory) {
        conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
    } else if (is_linked) {
        leave_link(session, own);
    } else if (is_new_content) {
        rewrite_own_file(session, own);
    } else {
        conclude_held_already(session, own);
    }
}

/** The value the host's own newest record in force set where change sets one; NULL for none. */
static const cJSON *own_value_before(const cJSON *registration, const cJSON *change) {
    const cJSON *value = NULL;
    const cJSON *entry;
    cJSON_ArrayForEach(entry, changes_of(registration)) {
        if (is_unreversed(entry) && sets_same_member(entry, change)) {
            value = cJSON_GetObjectItemCaseSensitive(entry, "value");
        }
    }
    return value;
}

/** Has record, of a call that names what it replaced, say so when that is no value of the host's; 0 out of memory. */
static int note_replaced(const apply_session *session, cJSON *record) {
    const cJSON *previous = cJSON_GetObjectItemCaseSensitive(record, "previous");
    int is_named = session->journal != NULL && !session->journal->is_asked_for && previous != NULL &&
                   !cJSON_Compare(previous, own_value_before(session->registration, session->change), 1);
    return !is_named || cJSON_AddTrueToObject(record, UNTOLD) != NULL;
}

static void apply_single(apply_session *session) {
    cJSON *own = own_record_of(session->registration, session->change);
    if (own != NULL) {
        apply_held_already(session, own);
        return;
    }
    runtime_changes_holders holders =
        runtime_changes_find_holder(session->state, session->host, session->registration, session->change);
    if (holders.failed) {
        conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
        return;
    }
    cJSON *record = NULL;
    runtime_change_note note = {""};
    runtime_change_step step = runtime_change_prepare(session->change, holders.holder, &record, &note);
    int held = holders.holder != NULL;
    cJSON_Delete(holders.holder);
    if (step == RUNTIME_CHANGE_DONE && !note_replaced(session, record)) {
        cJSON_Delete(record);
        conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
    } else if (step == RUNTIME_CHANGE_DONE) {
        record_and_perform(session, record, held);
    } else if (step == RUNTIME_CHANGE_UNNEEDED) {
        conclude(session, RUNTIME_CHANGES_UNNEEDED, "");
    } else {
        conclude_step(session, step, note.detail);
    }
}

static void prepare_and_apply(apply_session *session) {
    cJSON *children = NULL;
    runtime_change_note note = {""};
    runtime_change_step step = runtime_change_children(session->change, &children, &note);
    if (step != RUNTIME_CHANGE_DONE) {
        conclude_step(session, step, note.detail);
    } else if (children != NULL) {
        apply_with_children(session, children);
    } else {
        apply_single(session);
    }
    cJSON_Delete(children);
}

/**
 * Takes the registration as the call found it into the session's journal before the call's first write; 0 having
 * concluded the session when memory ran out. One that cannot be taken leaves the journal unable to write it back.
 */
static int began_journal(apply_session *session) {
    runtime_changes_journal *journal = session->journal;
    if (journal == NULL || journal->begun) {
        return 1;
    }
    runtime_registry_answer taken =
        runtime_registry_take_snapshot(session->state, session->host, &journal->registration);
    if (taken == RUNTIME_REGISTRY_OUT_OF_MEMORY) {
        conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
        return 0;
    }
    journal->begun = 1;
    journal->whole = taken == RUNTIME_REGISTRY_OK;
    return 1;
}

/** Settles what an interrupted call left pending, storing it: whether that was done, the session else concluded. */
static int settled_pending(apply_session *session) {
    int out_of_memory = 0;
    int is_changed = runtime_changes_settle_pending(session->registration, &out_of_memory);
    if (out_of_memory) {
        conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
    }
    return !out_of_memory && (!is_changed || stored(session));
}

/** Deletes what stopped writes of the files changes are about left beside them; 0 having concluded the session. */
static int removed_abandoned(apply_session *session, const cJSON *changes) {
    const cJSON *change;
    cJSON_ArrayForEach(change, changes) {
        const char *place = runtime_entry_place(change);
        if (place != NULL && !runtime_remove_abandoned_writes(place)) {
            conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
            return 0;
        }
    }
    return 1;
}

static runtime_changes_outcome apply_locked(const char *state, const char *host, const cJSON *change,
                                            runtime_changes_journal *journal) {
    apply_session session = {state, host, change, NULL, journal, {RUNTIME_CHANGES_FAILED, 0, "", NULL}};
    runtime_registry_answer loaded = runtime_registry_load(state, host, &session.registration);
    if (loaded != RUNTIME_REGISTRY_OK) {
        return refusal_of_load(loaded, host);
    }
    if (!began_journal(&session)) {
        cJSON_Delete(session.registration);
        return session.outcome;
    }
    if (!ensure_changes_list(session.registration)) {
        conclude(&session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
    } else if (settled_pending(&session)) {
        prepare_and_apply(&session);
    }
    cJSON_Delete(session.registration);
    return session.outcome;
}

static int is_usable_state(const char *state, const char *host) {
    return state != NULL && spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, state) && host != NULL;
}

static runtime_changes_outcome apply_normalized(const char *state, const char *host, const cJSON *change,
                                                runtime_changes_journal *journal) {
    if (!is_usable_state(state, host)) {
        return refused_with("the state place must be an absolute path and the host named", PLACE_FIX);
    }
    const char *defect = runtime_change_defect(change);
    if (defect != NULL) {
        return refused_with(defect, "name a kind of change and what that kind needs");
    }
    cJSON *normal = runtime_change_normalized(change);
    if (normal == NULL) {
        return outcome_of(RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
    }
    runtime_changes_outcome outcome = apply_locked(state, host, normal, journal);
    cJSON_Delete(normal);
    return outcome;
}

runtime_changes_outcome runtime_changes_apply_held(const char *state, const char *host, const cJSON *change) {
    return apply_normalized(state, host, change, NULL);
}

runtime_changes_outcome runtime_changes_apply_journaled(const char *state, const char *host, const cJSON *change,
                                                        runtime_changes_journal *journal) {
    return apply_normalized(state, host, change, journal);
}

/** Undoes, newest first, what journal keeps of one part, up to the first that fails: whether none did. */
static int undo_kept(runtime_changes_journal *journal, kept_part part) {
    int undone = 1;
    for (size_t left = journal->count; left > 0 && undone; left--) {
        runtime_changes_kept *kept = &journal->kept[left - 1];
        if (kept->part == part && !kept->is_undone) {
            kept->is_undone = kept->held || is_undone_as_prepared(&kept->undo);
            undone = kept->is_undone;
        }
    }
    return undone;
}

/** @implNote What the user made of a file goes from beside it last, so it is there still when the file is not back. */
runtime_changes_undoing runtime_changes_undo_journal(runtime_changes_journal *journal) {
    if (!journal->begun) {
        return RUNTIME_CHANGES_UNDONE;
    }
    if (!undo_kept(journal, PART_MADE) || !journal->whole || !runtime_registry_put_back(&journal->registration)) {
        return RUNTIME_CHANGES_STILL_RECORDED;
    }
    return undo_kept(journal, PART_REWRITTEN) && undo_kept(journal, PART_SET_ASIDE) ? RUNTIME_CHANGES_UNDONE
                                                                                    : RUNTIME_CHANGES_REWRITTEN_ANEW;
}

/** Whether the change numbered sequence is no longer in force by what registration says. */
static int is_reversed_in(const cJSON *registration, double sequence) {
    const cJSON *entry;
    cJSON_ArrayForEach(entry, changes_of(registration)) {
        const cJSON *number = cJSON_GetObjectItemCaseSensitive(entry, "sequence");
        if (cJSON_IsNumber(number) && number->valuedouble == sequence) {
            return !is_unreversed(entry);
        }
    }
    return 1;
}

static const char *path_of_kept(const runtime_changes_kept *kept) {
    const char *path = kept->undo.kind == UNDO_BY_RESTORING_FILE ? kept->undo.restoration.target.path
                                                                 : kept->undo.removal.path;
    return path == NULL ? "an entry on the user's PATH" : path;
}

/** The digest of what the file at path holds now, NO_DIGEST for one that cannot be read; 0 when memory runs out. */
static int digest_now(const char *path, char digest[RUNTIME_CHANGE_DIGEST_SIZE]) {
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    uint8_t *bytes = spisor_read_file_reporting(path, &length, &outcome);
    snprintf(digest, RUNTIME_CHANGE_DIGEST_SIZE, "%s", NO_DIGEST);
    if (bytes != NULL) {
        runtime_change_digest(bytes, length, digest);
    }
    spisor_memory_release(bytes);
    return outcome != SPISOR_READ_OUT_OF_MEMORY;
}

/** Has the record of the file at path say that what it holds now was being written; 0 when memory runs out. */
static int note_unfinished(cJSON *registration, const char *path) {
    char digest[RUNTIME_CHANGE_DIGEST_SIZE];
    cJSON *entry;
    if (!digest_now(path, digest)) {
        return 0;
    }
    cJSON_ArrayForEach(entry, changes_of(registration)) {
        const char *recorded = runtime_json_text(entry, "path");
        if (runtime_json_text(entry, "digest") != NULL && recorded != NULL && is_unreversed(entry) &&
            runtime_change_paths_equal(recorded, path)) {
            return runtime_change_note_writing(entry, digest);
        }
    }
    return 1;
}

int runtime_changes_distrust_rewritten(const char *state, const char *host, const runtime_changes_journal *journal) {
    cJSON *registration = NULL;
    runtime_registry_answer answer = runtime_registry_load(state, host, &registration);
    for (size_t index = 0; answer == RUNTIME_REGISTRY_OK && index < journal->count; index++) {
        const runtime_changes_kept *kept = &journal->kept[index];
        if (kept->part == PART_REWRITTEN && !kept->is_undone &&
            !note_unfinished(registration, path_of_kept(kept))) {
            answer = RUNTIME_REGISTRY_OUT_OF_MEMORY;
        }
    }
    answer = answer == RUNTIME_REGISTRY_OK ? runtime_registry_store(state, registration) : answer;
    cJSON_Delete(registration);
    return answer != RUNTIME_REGISTRY_OUT_OF_MEMORY;
}

int runtime_changes_has_rewritten(const runtime_changes_journal *journal) {
    for (size_t index = 0; index < journal->count; index++) {
        if (journal->kept[index].part != PART_MADE) {
            return 1;
        }
    }
    return 0;
}

cJSON *runtime_changes_left_by(const char *state, const char *host, const runtime_changes_journal *journal) {
    cJSON *paths = cJSON_CreateArray();
    cJSON *registration = NULL;
    int complete = paths != NULL && runtime_registry_load(state, host, &registration) != RUNTIME_REGISTRY_OUT_OF_MEMORY;
    for (size_t index = 0; complete && index < journal->count; index++) {
        const runtime_changes_kept *kept = &journal->kept[index];
        if (!kept->is_undone && (kept->part != PART_MADE || !is_reversed_in(registration, journal->sequences[index]))) {
            cJSON *path = cJSON_CreateString(path_of_kept(kept));
            complete = path != NULL && cJSON_AddItemToArray(paths, path);
        }
    }
    cJSON_Delete(registration);
    if (!complete) {
        cJSON_Delete(paths);
        return NULL;
    }
    return paths;
}

/** Whether the file at path holds bytes; 0 also with *out_of_memory set. */
static int holds_bytes(const char *path, const uint8_t *bytes, size_t length, int *out_of_memory) {
    size_t found = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    uint8_t *held = spisor_read_file_reporting(path, &found, &outcome);
    int is_same = held != NULL && found == length && memcmp(held, bytes, length) == 0;
    *out_of_memory = outcome == SPISOR_READ_OUT_OF_MEMORY;
    spisor_memory_release(held);
    return is_same;
}

/** Creates a file of bytes at path with the rights of the one record made, keeping its removal in journal. */
static runtime_entry_outcome create_aside(apply_session *session, const cJSON *record, const char *path,
                                          const uint8_t *bytes, size_t length) {
    prepared_undo undo;
    memset(&undo, 0, sizeof undo);
    undo.kind = UNDO_BY_REMOVING_FILE;
    int is_ready = spisor_prepare_path(path, &undo.removal) == SPISOR_OK && journal_has_room(session->journal, 1);
    runtime_entry_outcome created = is_ready
                                        ? runtime_create_file_like(path, bytes, length, runtime_entry_place(record))
                                        : RUNTIME_ENTRY_OUT_OF_MEMORY;
    if (created == RUNTIME_ENTRY_DONE) {
        keep_unrecorded(session->journal, record, &undo, PART_SET_ASIDE);
    }
    release_undo(&undo);
    return created;
}

/** Keeps bytes beside the file record made, in a file that holds them already or a new one. */
static runtime_entry_outcome keep_aside(apply_session *session, const cJSON *record, const uint8_t *bytes,
                                        size_t length) {
    char aside[LONGEST_ASIDE];
    runtime_entry_outcome kept = RUNTIME_ENTRY_EXISTS;
    for (int number = 1; number <= RUNTIME_MOST_KEPT_BESIDE && kept == RUNTIME_ENTRY_EXISTS; number++) {
        int out_of_memory = 0;
        if (!runtime_kept_beside_path(runtime_entry_place(record), number, aside, sizeof aside)) {
            return RUNTIME_ENTRY_FAILED;
        }
        if (holds_bytes(aside, bytes, length, &out_of_memory)) {
            return RUNTIME_ENTRY_DONE;
        }
        kept = out_of_memory ? RUNTIME_ENTRY_OUT_OF_MEMORY : create_aside(session, record, aside, bytes, length);
    }
    return kept;
}

/** Concludes that what the user made of the file record made could not be kept: 0. */
static int conclude_not_kept(apply_session *session, const cJSON *record, runtime_entry_outcome kept) {
    char reason[1024];
    if (kept == RUNTIME_ENTRY_OUT_OF_MEMORY) {
        conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
        return 0;
    }
    snprintf(reason, sizeof reason, "you changed this file, and your version could not be kept beside it: %s",
             runtime_entry_place(record));
    conclude(session, RUNTIME_CHANGES_FAILED, reason);
    return 0;
}

/** Keeps what the user made of the file record made; 0 having concluded the session. */
static int set_aside(apply_session *session, const cJSON *record) {
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    uint8_t *bytes = spisor_read_file_reporting(runtime_entry_place(record), &length, &outcome);
    runtime_entry_outcome kept = RUNTIME_ENTRY_FAILED;
    if (bytes != NULL) {
        kept = keep_aside(session, record, bytes, length);
    } else if (outcome == SPISOR_READ_OUT_OF_MEMORY) {
        kept = RUNTIME_ENTRY_OUT_OF_MEMORY;
    }
    spisor_memory_release(bytes);
    return kept == RUNTIME_ENTRY_DONE || conclude_not_kept(session, record, kept);
}

/** What the next entry makes of each record in force, in their order; NULL when memory runs out. */
static runtime_entry_step *decided_steps(const cJSON *registration, const cJSON *changes, const char *root) {
    const cJSON *records = changes_of(registration);
    runtime_entry_step *steps = spisor_memory_allocate(((size_t)cJSON_GetArraySize(records) + 1) * sizeof *steps);
    size_t index = 0;
    const cJSON *record;
    cJSON_ArrayForEach(record, records) {
        if (steps != NULL && !runtime_entry_step_of(records, record, changes, root, &steps[index++])) {
            spisor_memory_release(steps);
            steps = NULL;
        }
    }
    return steps;
}

/** Concludes the session as refused when the new entry wants another kind of thing at the place of a record. */
static int is_of_one_kind(apply_session *session, const runtime_entry_step *steps) {
    char reason[1024];
    size_t index = 0;
    const cJSON *record;
    cJSON_ArrayForEach(record, changes_of(session->registration)) {
        if (steps[index++] == RUNTIME_ENTRY_REFUSED) {
            snprintf(reason, sizeof reason,
                     "a path stays of one kind, a file written whole, members or lines set in one, or a folder, and "
                     "the version before had another kind here, or a member around or within one of these: %s",
                     runtime_entry_place(record));
            session->outcome = refused_with(reason, ANOTHER_KIND_FIX);
            return 0;
        }
    }
    return 1;
}

/** Whether record is of a file written whole, in force and so having what the user made of it named each time. */
static int may_have_asides(const cJSON *record) {
    return is_unreversed(record) && runtime_json_text(record, "digest") != NULL;
}

/** Adds {path, reason, fix} about the file of record to told; 0 when memory runs out. */
static int tell(const cJSON *record, const char *reason, const char *fix, cJSON *told) {
    cJSON *item = cJSON_CreateObject();
    if (item == NULL || !runtime_json_add_text(item, "path", runtime_entry_place(record)) ||
        !runtime_json_add_text(item, "reason", reason) || !runtime_json_add_text(item, "fix", fix) ||
        !cJSON_AddItemToArray(told, item)) {
        cJSON_Delete(item);
        return 0;
    }
    return 1;
}

/** Deletes the emptied file record was set in, for journal to give back; 0 having concluded the session. */
static int took_emptied_away(apply_session *session, const cJSON *record) {
    const char *path = runtime_entry_place(record);
    prepared_undo undo;
    memset(&undo, 0, sizeof undo);
    spisor_status prepared = prepare_file_undo(path, UNDO_BY_RESTORING_FILE, &undo);
    int is_ready = prepared == SPISOR_OK && journal_has_room(session->journal, 1);
    runtime_entry_outcome removed = is_ready ? runtime_remove_file_entry(path) : RUNTIME_ENTRY_OUT_OF_MEMORY;
    if (removed == RUNTIME_ENTRY_DONE) {
        keep_unrecorded(session->journal, record, &undo, PART_REWRITTEN);
    } else if (removed == RUNTIME_ENTRY_OUT_OF_MEMORY && prepared != SPISOR_REFUSED) {
        conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
    } else {
        char reason[1024];
        snprintf(reason, sizeof reason, "the emptied file could not be deleted: %s", path);
        conclude(session, RUNTIME_CHANGES_FAILED, reason);
    }
    release_undo(&undo);
    return removed == RUNTIME_ENTRY_DONE;
}

/** Drops record, whose change is no longer on the disk; 0 when memory runs out. */
static int forget(cJSON *registration, cJSON *record) {
    if (!remove_set_aside(record) || !runtime_changes_hand_over_created(registration, record)) {
        return 0;
    }
    cJSON_Delete(cJSON_DetachItemViaPointer(changes_of(registration), record));
    return 1;
}

/** Whether no record in force after this one sets the member it set. */
static int is_newest_of_member(const cJSON *record) {
    for (const cJSON *later = record->next; later != NULL; later = later->next) {
        if (is_unreversed(later) && sets_same_member(later, record)) {
            return 0;
        }
    }
    return 1;
}

/** Puts the member record set back into its file, for journal to undo; 0 having concluded the session. */
static int set_again(apply_session *session, const cJSON *record) {
    prepared_undo undo;
    runtime_change_note note = {""};
    memset(&undo, 0, sizeof undo);
    spisor_status prepared = prepare_file_undo(runtime_entry_place(record), UNDO_BY_RESTORING_FILE, &undo);
    runtime_change_step step = prepared == SPISOR_OUT_OF_MEMORY || !journal_has_room(session->journal, 1)
                                   ? runtime_change_out_of_memory(&note)
                                   : runtime_change_set_again(record, &note);
    if (step == RUNTIME_CHANGE_DONE) {
        keep_unrecorded(session->journal, record, &undo, PART_REWRITTEN);
    } else {
        conclude_step(session, step, note.detail);
    }
    release_undo(&undo);
    return step == RUNTIME_CHANGE_DONE;
}

/** Does step for record, naming what is kept beside its file; 0 having concluded the session. */
static int go_one_on(apply_session *session, cJSON *record, runtime_entry_step step,
                     runtime_changes_named *named) {
    if ((step == RUNTIME_ENTRY_SET_ASIDE && !set_aside(session, record)) ||
        (step == RUNTIME_ENTRY_SET_AGAIN && is_newest_of_member(record) && !set_again(session, record)) ||
        (step == RUNTIME_ENTRY_EMPTIED && !took_emptied_away(session, record))) {
        return 0;
    }
    int is_forgotten = step == RUNTIME_ENTRY_FORGOTTEN || step == RUNTIME_ENTRY_EMPTIED;
    if ((may_have_asides(record) && !runtime_name_kept_beside(runtime_entry_place(record), named->asides)) ||
        (step == RUNTIME_ENTRY_LINKED && !tell(record, LINKED_REASON, LINKED_FIX, named->told)) ||
        (is_forgotten && !forget(session->registration, record))) {
        conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
        return 0;
    }
    return 1;
}

/** Does steps, one for each record, and stores what is left of them. */
static void go_on_by(apply_session *session, const runtime_entry_step *steps, runtime_changes_named *named) {
    cJSON *changes = changes_of(session->registration);
    cJSON *record = changes == NULL ? NULL : changes->child;
    int before = cJSON_GetArraySize(changes);
    for (size_t index = 0; record != NULL; index++) {
        cJSON *next = record->next;
        if (!go_one_on(session, record, steps[index], named)) {
            return;
        }
        record = next;
    }
    if (cJSON_GetArraySize(changes) < before) {
        stored(session);
    }
}

/** @implNote The sweep does the rest of the table, once the new entry stands. */
static void go_on_from_the_last(apply_session *session, const cJSON *changes, const char *root,
                                runtime_changes_named *named) {
    runtime_entry_step *steps = decided_steps(session->registration, changes, root);
    if (steps == NULL) {
        conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
    } else if (is_of_one_kind(session, steps)) {
        go_on_by(session, steps, named);
    }
    spisor_memory_release(steps);
}

runtime_changes_outcome runtime_changes_begin(const char *state, const char *host, const cJSON *changes,
                                              const char *root, runtime_changes_journal *journal,
                                              runtime_changes_named *named) {
    char *normal_root = root == NULL ? NULL : runtime_change_normal_path(root);
    if (root != NULL && normal_root == NULL) {
        return outcome_of(RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
    }
    apply_session session = {state, host, NULL, NULL, journal, {RUNTIME_CHANGES_UNNEEDED, 0, "", NULL}};
    runtime_registry_answer loaded = runtime_registry_load(state, host, &session.registration);
    if (loaded != RUNTIME_REGISTRY_OK) {
        spisor_memory_release(normal_root);
        return refusal_of_load(loaded, host);
    }
    if (began_journal(&session) && removed_abandoned(&session, changes_of(session.registration)) &&
        removed_abandoned(&session, changes) && settled_pending(&session)) {
        go_on_from_the_last(&session, changes, normal_root, named);
    }
    spisor_memory_release(normal_root);
    cJSON_Delete(session.registration);
    return session.outcome;
}

/** The session of a look at host's registration, one with no change in it while host has none that can be read. */
static int open_look(apply_session *session) {
    runtime_registry_answer loaded = runtime_registry_load(session->state, session->host, &session->registration);
    if (loaded != RUNTIME_REGISTRY_OK) {
        cJSON_Delete(session->registration);
        session->registration = loaded == RUNTIME_REGISTRY_OUT_OF_MEMORY ? NULL : cJSON_CreateObject();
    }
    if (session->registration == NULL || !ensure_changes_list(session->registration)) {
        conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
        return 0;
    }
    return 1;
}

runtime_changes_outcome runtime_changes_look_at_kinds(const char *state, const char *host, const cJSON *changes,
                                                      const char *root) {
    char *normal_root = root == NULL ? NULL : runtime_change_normal_path(root);
    if (root != NULL && normal_root == NULL) {
        return outcome_of(RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
    }
    apply_session session = {state, host, NULL, NULL, NULL, {RUNTIME_CHANGES_UNNEEDED, 0, "", NULL}};
    if (open_look(&session)) {
        runtime_entry_step *steps = decided_steps(session.registration, changes, normal_root);
        if (steps == NULL) {
            conclude(&session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
        } else {
            is_of_one_kind(&session, steps);
        }
        spisor_memory_release(steps);
    }
    spisor_memory_release(normal_root);
    cJSON_Delete(session.registration);
    return session.outcome;
}

/** Concludes the session when change, which has no children, cannot be made as the disk stands. */
static void look_at_single(apply_session *session, const cJSON *change) {
    if (own_record_of(session->registration, change) != NULL) {
        return;
    }
    runtime_changes_holders holders =
        runtime_changes_find_holder(session->state, session->host, session->registration, change);
    if (holders.failed) {
        conclude(session, RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
        return;
    }
    cJSON *record = NULL;
    runtime_change_note note = {""};
    runtime_change_step step = runtime_change_prepare(change, holders.holder, &record, &note);
    cJSON_Delete(record);
    cJSON_Delete(holders.holder);
    if (step != RUNTIME_CHANGE_DONE && step != RUNTIME_CHANGE_UNNEEDED) {
        conclude_step(session, step, note.detail);
    }
}

static void look_at_every_part(apply_session *session) {
    cJSON *children = NULL;
    runtime_change_note note = {""};
    runtime_change_step step = runtime_change_children(session->change, &children, &note);
    if (step != RUNTIME_CHANGE_DONE) {
        conclude_step(session, step, note.detail);
    } else if (children == NULL) {
        look_at_single(session, session->change);
    }
    const cJSON *child;
    cJSON_ArrayForEach(child, children) {
        if (session->outcome.answer == RUNTIME_CHANGES_UNNEEDED) {
            look_at_single(session, child);
        }
    }
    cJSON_Delete(children);
}

runtime_changes_outcome runtime_changes_look_at(const char *state, const char *host, const cJSON *change) {
    cJSON *normal = runtime_change_normalized(change);
    if (normal == NULL) {
        return outcome_of(RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out");
    }
    apply_session session = {state, host, normal, NULL, NULL, {RUNTIME_CHANGES_UNNEEDED, 0, "", NULL}};
    if (open_look(&session)) {
        look_at_every_part(&session);
    }
    cJSON_Delete(session.registration);
    cJSON_Delete(normal);
    return session.outcome;
}

static int tell_of_replaced(const cJSON *record, cJSON *told) {
    char key[256];
    char reason[512];
    runtime_json_key_name(record, key, sizeof key);
    snprintf(reason, sizeof reason,
             "%s had another value here, which this version replaced; it is kept and comes back when the host is "
             "removed", key);
    return tell(record, reason, REPLACED_FIX, told);
}

int runtime_changes_tell_replaced(const char *state, const char *host, cJSON *told) {
    int is_changed = 0;
    cJSON *registration = NULL;
    runtime_registry_answer answer = runtime_registry_load(state, host, &registration);
    int complete = answer != RUNTIME_REGISTRY_OUT_OF_MEMORY;
    cJSON *record;
    cJSON_ArrayForEach(record, changes_of(registration)) {
        if (complete && cJSON_HasObjectItem(record, UNTOLD)) {
            complete = !is_unreversed(record) || tell_of_replaced(record, told);
            is_changed = 1;
            cJSON_DeleteItemFromObjectCaseSensitive(record, UNTOLD);
        }
    }
    if (complete && is_changed) {
        complete = runtime_registry_store(state, registration) != RUNTIME_REGISTRY_OUT_OF_MEMORY;
    }
    cJSON_Delete(registration);
    return complete;
}

void runtime_changes_end_journal(runtime_changes_journal *journal) {
    for (size_t index = 0; index < journal->count; index++) {
        release_undo(&journal->kept[index].undo);
    }
    spisor_memory_release(journal->kept);
    spisor_memory_release(journal->sequences);
    runtime_registry_release_snapshot(&journal->registration);
    memset(journal, 0, sizeof *journal);
}

runtime_changes_outcome runtime_changes_apply(const char *state, const char *host, const cJSON *change) {
    if (!is_usable_state(state, host)) {
        return refused_with("the state place must be an absolute path and the host named", PLACE_FIX);
    }
    spisor_lock *guard;
    spisor_status locked = runtime_hosts_lock(state, &guard);
    runtime_changes_outcome outcome =
        locked == SPISOR_OUT_OF_MEMORY ? outcome_of(RUNTIME_CHANGES_OUT_OF_MEMORY, "memory ran out")
        : locked != SPISOR_OK
            ? outcome_of(RUNTIME_CHANGES_FAILED, "the registry lock under the state place could not be taken")
            : runtime_changes_apply_held(state, host, change);
    spisor_unlock(guard);
    return outcome;
}

runtime_change_reversal runtime_changes_reverse_entry(const char *state, const char *host, cJSON *registration,
                                                      cJSON *entry, runtime_change_note *note, int *failed) {
    runtime_changes_holders holders = runtime_changes_find_holder(state, host, registration, entry);
    int held = holders.holder != NULL || holders.unreadable;
    cJSON_Delete(holders.holder);
    *failed = holders.failed;
    if (*failed) {
        snprintf(note->detail, sizeof note->detail, "memory ran out");
        return RUNTIME_CHANGE_NOT_REVERSED;
    }
    runtime_change_reversal reversal = runtime_change_reverse(entry, held, note);
    if (reversal == RUNTIME_CHANGE_REVERSAL_OUT_OF_MEMORY) {
        *failed = 1;
        return RUNTIME_CHANGE_NOT_REVERSED;
    }
    if (reversal != RUNTIME_CHANGE_NOT_REVERSED && !mark_reversed(entry, reversal == RUNTIME_CHANGE_DRIFTED)) {
        *failed = 1;
        snprintf(note->detail, sizeof note->detail, "memory ran out");
        return RUNTIME_CHANGE_NOT_REVERSED;
    }
    return reversal;
}
