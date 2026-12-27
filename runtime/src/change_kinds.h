#ifndef RUNTIME_CHANGE_KINDS_H
#define RUNTIME_CHANGE_KINDS_H

#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"

typedef enum runtime_change_step {
    RUNTIME_CHANGE_DONE,
    RUNTIME_CHANGE_UNNEEDED,
    RUNTIME_CHANGE_REFUSED,
    RUNTIME_CHANGE_FAILED,
    RUNTIME_CHANGE_OUT_OF_MEMORY
} runtime_change_step;

typedef enum runtime_change_reversal {
    RUNTIME_CHANGE_REVERSED,
    RUNTIME_CHANGE_DRIFTED,
    RUNTIME_CHANGE_NOT_REVERSED,
    RUNTIME_CHANGE_REVERSAL_OUT_OF_MEMORY
} runtime_change_reversal;

/** Whether a record's effect is on the disk, or memory ran out finding out. */
typedef enum runtime_change_presence {
    RUNTIME_CHANGE_ABSENT,
    RUNTIME_CHANGE_PRESENT,
    RUNTIME_CHANGE_PRESENCE_OUT_OF_MEMORY
} runtime_change_presence;

/** Why a step refused or failed, or what drifted; static text or a message written into detail. */
typedef struct runtime_change_note {
    char detail[1024];
} runtime_change_note;

runtime_change_step runtime_change_out_of_memory(runtime_change_note *note);

/**
 * Why change cannot be recorded, or NULL when it can. Every path a change names must be absolute,
 * so nothing depends on the current directory.
 *
 * @implNote A kind runtime does not know is refused here, before anything is written, because a
 * change that cannot be recorded is never applied.
 */
const char *runtime_change_defect(const cJSON *change);

/**
 * A copy of change, freed with cJSON_Delete, whose path or file is in normal form: joined as Node's
 * path.join does for the host OS (one separator form, "." and ".." resolved, repeats collapsed) and
 * with no trailing separator except on a root. NULL when memory runs out. Call it only on a change
 * runtime_change_defect accepted; the record stores what it answers.
 */
cJSON *runtime_change_normalized(const cJSON *change);

/** An absolute path in the normal form a record stores, freed; NULL when memory runs out. */
char *runtime_change_normal_path(const char *path);

/**
 * Whether two paths name one target: equal in normal form, compared ignoring ASCII case on Windows.
 *
 * @implNote Only ASCII letters are folded, so two Windows spellings differing in the case of a
 * non-ASCII letter still count as two targets. Links are not resolved: two paths reaching one file
 * through a link are two targets.
 */
int runtime_change_paths_equal(const char *left, const char *right);

/**
 * Whether reversing a change of this kind must wait for every other unreversed record of the same
 * target, across every registration: a directory, a profile line and a PATH entry can be wanted by
 * several hosts.
 */
int runtime_change_is_shared(const char *kind);

/**
 * Whether two records of a shared kind name one target: the same kind, path by
 * runtime_change_paths_equal, and line; a path-entry's directory and place, and on POSIX also its home.
 */
int runtime_change_same_target(const cJSON *left, const cJSON *right);

/**
 * Whether record already holds what change asks for: a file at the same path, a json-key setting the
 * same value at the same key of the same file, or the same target of a shared kind.
 */
int runtime_change_repeats(const cJSON *record, const cJSON *change);

/** The member of a file change, true for a lock file, which is deleted only under its own lock. */
#define RUNTIME_CHANGE_IS_LOCK "isLock"

int runtime_change_is_lock_file(const cJSON *change);

#define RUNTIME_CHANGE_DIGEST_SIZE 32

/**
 * The digest a record keeps of bytes it wrote, as "fnv1a64:" and 16 hex digits.
 *
 * @implNote It only tells the bytes a host wrote from bytes written since, which nobody chooses to
 * collide, so a 64-bit FNV-1a is enough and keeps the library free of a cryptographic hash.
 */
void runtime_change_digest(const uint8_t *bytes, size_t length, char digest[RUNTIME_CHANGE_DIGEST_SIZE]);

/** A new record holding a copy of each of change's members, freed with cJSON_Delete; NULL when one is missing. */
cJSON *runtime_change_record_with(const cJSON *change, const char *const *members, size_t count);

/**
 * Whether change asks the file record holds for content, or on POSIX for a right to run it, other than it was last
 * written with, by the "digest" and "executable" the record keeps; one with no digest, or with "writing", the digest of
 * what a rewrite that never came to its end was writing, counts as asking. 0 with *out_of_memory set when memory ran
 * out.
 *
 * @implNote A source that is there but cannot be read now, held by another process, counts as asking
 * nothing new: the file stands as it was last written. A source that is gone counts as asking, so the
 * rewrite reports it in the request's answer.
 */
int runtime_change_asks_new_content(const cJSON *record, const cJSON *change, int *out_of_memory);

/** runtime_change_asks_new_content for the content alone, whoever may run the file. */
int runtime_change_asks_other_bytes(const cJSON *record, const cJSON *change, int *out_of_memory);

/**
 * Whether the file at the record's path holds what the host wrote: the bytes of its "digest", or of its "writing".
 * 0 for a file that cannot be read, and with *out_of_memory set when memory ran out.
 */
int runtime_change_is_as_written(const cJSON *record, int *out_of_memory);

/** Has record say that the bytes digest names are being written to its file; 0 when memory runs out. */
int runtime_change_note_writing(cJSON *record, const char *digest);

/** runtime_change_note_writing with what change asks for; the answer as runtime_change_rewrite's. */
runtime_change_step runtime_change_begin_rewrite(const cJSON *change, cJSON *record, runtime_change_note *note);

/**
 * Writes change's content over the host's own file at record's path, creating it again when it is gone, sets the
 * right to run it when that is another than before, and puts the new digest into record, which is of no more use
 * unless the answer is DONE. Any other answer leaves the disk unchanged; REFUSED when a directory or a link now
 * stands there.
 *
 * @implNote A link is refused rather than followed, so rewriting a shim can never write through to
 * the program the link points at.
 */
runtime_change_step runtime_change_rewrite(const cJSON *change, cJSON *record, runtime_change_note *note);

/**
 * The changes a change is applied as, recorded after it as its children, each an entry of its own with
 * "parent" set to the change's sequence: an array freed with cJSON_Delete, or NULL for a kind that has
 * none. A POSIX path-entry is one profile-line per profile that exists, so each line keeps its own
 * reference count and reversal.
 */
runtime_change_step runtime_change_children(const cJSON *change, cJSON **children, runtime_change_note *note);

/**
 * The record to store for change, without sequence, state or reversed, read from the disk before
 * anything is changed. holder is an unreversed record of the same target another change already
 * holds, or NULL. UNNEEDED when the disk already is as asked and no host holds it, so the thing
 * belongs to the user and nothing is recorded; a json-key already holding its value is UNNEEDED too.
 */
runtime_change_step runtime_change_prepare(const cJSON *change, const cJSON *holder, cJSON **record,
                                           runtime_change_note *note);

/** Performs change on the disk; record is the stored record, which may be refined with what was found. */
runtime_change_step runtime_change_perform(const cJSON *change, cJSON *record, runtime_change_note *note);

/**
 * Whether the member or line the record put into its file is no longer there, whatever a member now is; 0 for a file
 * that is gone or cannot be read as one of its kind, and with *out_of_memory set when memory ran out.
 */
int runtime_change_is_taken_out(const cJSON *record, int *out_of_memory);

/** Puts the member record set back into its file, which is there, leaving record as it is. */
runtime_change_step runtime_change_set_again(const cJSON *record, runtime_change_note *note);

/** Whether a record left pending by an interrupted apply has its effect on the disk. */
runtime_change_presence runtime_change_is_on_disk(const cJSON *record);

/**
 * Undoes record. held is non-zero while another unreversed record holds the same target, and the
 * shared thing is then left. DRIFTED when the target no longer holds what the host made, or a
 * directory the host created still holds something, which is left; note says what.
 *
 * @implNote Reversal is idempotent, so a record whose reversal reached the disk but whose
 * "reversed" mark was not stored is reversed again harmlessly: a json-key already holding its
 * previous value counts as reversed, not drifted.
 */
runtime_change_reversal runtime_change_reverse(const cJSON *record, int held, runtime_change_note *note);

#endif
