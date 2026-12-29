#ifndef RUNTIME_CHANGES_H
#define RUNTIME_CHANGES_H

#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "change_kinds.h"
#include "registry_snapshot.h"

typedef enum runtime_changes_answer {
    RUNTIME_CHANGES_RECORDED,
    RUNTIME_CHANGES_UNNEEDED,
    RUNTIME_CHANGES_REFUSED,
    RUNTIME_CHANGES_FAILED,
    RUNTIME_CHANGES_OUT_OF_MEMORY
} runtime_changes_answer;

typedef struct runtime_changes_outcome {
    runtime_changes_answer answer;
    long sequence;
    char reason[1024];
    /** What to do about the reason where that is no matter of the change's own places, static text; else NULL. */
    const char *fix;
} runtime_changes_outcome;

/**
 * Performs change for host and appends it to the host's "changes" in state/hosts/host.json with the
 * next sequence and "reversed": false. RECORDED carries that sequence. UNNEEDED when the disk already
 * holds what was asked and no host holds it (a directory or profile line the user made), so nothing
 * is changed or recorded; UNNEEDED with the existing sequence when this host already holds an
 * unreversed record of the same change (runtime_change_repeats), which is then answered, not repeated;
 * a file this host already holds that is asked for with new content is rewritten in place under that
 * record and answered the same way. REFUSED and FAILED carry the reason, and then nothing is changed
 * or recorded; OUT_OF_MEMORY changes nothing either, though once the pending record was stored the
 * number it took is not handed out again; with one exception: when a child of a family (a profile-line
 * of a path-entry) cannot be performed, the children already performed are undone, and a child whose
 * undo also failed stays recorded as applied, under its new parent, so the line it left on disk is
 * still reversible.
 * state must be absolute and host must be registered. Paths are stored in the normal form of
 * runtime_change_normalized. The whole apply holds runtime_hosts_lock, so the caller must not hold it.
 * A path-entry on Windows that names no place writes the user's Path value under HKCU\Environment, the one
 * change made outside the files a change names (see path_entry_windows.c).
 *
 * @implNote The record is stored with "state": "pending" before the disk is touched and marked
 * "applied" after, so a crash in between leaves a record of a change that may have happened, never a
 * change with no record. Every apply and reverse first settles pending records against the disk:
 * one whose effect is there becomes applied, any other is dropped.
 */
runtime_changes_outcome runtime_changes_apply(const char *state, const char *host, const cJSON *change);

/** runtime_changes_apply for a caller that already holds runtime_hosts_lock, which is not taken again. */
runtime_changes_outcome runtime_changes_apply_held(const char *state, const char *host, const cJSON *change);

/**
 * Reverses, newest first, every unreversed change of host among the count sequences listed, as the reverse request
 * does, for a caller that already holds runtime_hosts_lock. Answers 1 once none is left, 0 when one could not be
 * reversed or memory ran out, the rest then left recorded; *out_of_memory set when memory ran out.
 */
int runtime_changes_reverse_listed_held(const char *state, const char *host, const double *sequences, size_t count,
                                        int *out_of_memory);

typedef struct runtime_changes_kept runtime_changes_kept;

/**
 * What takes back every change one call records while it holds runtime_hosts_lock from its first apply to its last:
 * the host's registration as the call found it, and each change's undo, prepared before the change was performed, so
 * a call that fails is taken back without allocating (prepared_undo.h). A zeroed journal is an empty one.
 */
typedef struct runtime_changes_journal {
    runtime_registry_snapshot registration;
    runtime_changes_kept *kept;
    double *sequences;
    size_t count;
    size_t capacity;
    int begun;
    int whole;
    /** Whether the call names each file a link of the user's stands in for, and so leaves it instead of refusing. */
    int names_links;
    /** Whether the user asked for each value the call sets, so that one of theirs it replaces is not told to them. */
    int is_asked_for;
} runtime_changes_journal;

/** runtime_changes_apply_held, keeping in journal the undo of each change it records. */
runtime_changes_outcome runtime_changes_apply_journaled(const char *state, const char *host, const cJSON *change,
                                                        runtime_changes_journal *journal);

/** What a call has to name to the user, two arrays of its owner's. */
typedef struct runtime_changes_named {
    /** The path of each file that keeps what the user made of one written anew. */
    cJSON *asides;
    /** {path, reason, fix} of each other thing. */
    cJSON *told;
} runtime_changes_named;

/**
 * Begins a call that applies every one of changes, a host's whole entry, through journal, as runtime_entry_step_of
 * decides with root, NULL for none: what is gone leaves the record, and what the user made of a file that is written
 * anew is kept beside it. named gets each such file, also of an earlier call's, which stays until the user deletes
 * it, and each file that is left to a link of theirs. UNNEEDED, or REFUSED, FAILED or OUT_OF_MEMORY as an apply
 * answers, what was done by then being for the journal to undo.
 */
runtime_changes_outcome runtime_changes_begin(const char *state, const char *host, const cJSON *changes,
                                              const char *root, runtime_changes_journal *journal,
                                              runtime_changes_named *named);

/**
 * Adds {path, reason, fix} to told, an array, for each member of a JSON file that had a value the host did not set
 * until a journaled apply replaced it, once for each; the value itself is never named, since it may be a secret. 0
 * when memory runs out.
 *
 * @implNote The record says that it is untold until this has read it, so a call stopped before is made up for by the
 * next one.
 */
int runtime_changes_tell_replaced(const char *state, const char *host, cJSON *told);

/** What undoing a journal came to. Whatever stayed, the record never says more than what is on the disk. */
typedef enum runtime_changes_undoing {
    RUNTIME_CHANGES_UNDONE,
    /** Something stayed, and the registration still records every change, a rewritten file with its new content. */
    RUNTIME_CHANGES_STILL_RECORDED,
    /** The registration is as before, but a rewritten file still has its new content. */
    RUNTIME_CHANGES_REWRITTEN_ANEW
} runtime_changes_undoing;

/**
 * Undoes, newest first, every change journal kept, and writes the registration back as the call found it, allocating
 * nothing, under runtime_hosts_lock still held since the call's first apply.
 *
 * @implNote The sequences the undone changes took are handed out again, since no answer ever named them. It stops at
 * an undo that fails, and writes nothing back when one of the call's changes stayed on the disk unkept, since that
 * would drop the record of what stayed. A rewritten file gets its earlier bytes only once the registration has its
 * earlier digest: the other way round a stop in between would leave old bytes the record calls new, which nothing
 * would ever write again.
 */
runtime_changes_undoing runtime_changes_undo_journal(runtime_changes_journal *journal);

/**
 * runtime_changes_undo_journal, and when changes are still recorded, every one journal kept reversed through its
 * record, which allocates: 1 when the call left nothing; *out_of_memory set when memory ran out, the rest then left
 * recorded. Defined in change_reversal.c.
 */
int runtime_changes_take_back(const char *state, const char *host, runtime_changes_journal *journal,
                              int *out_of_memory);

/**
 * Has the registration trust no content of a file journal could not give its earlier bytes. 0 when memory runs out,
 * the record then as before the call, as also when it cannot be written, so that only an apply asking for other content
 * than that writes the file.
 */
int runtime_changes_distrust_rewritten(const char *state, const char *host, const runtime_changes_journal *journal);

/** Whether journal kept a file the call rewrote. */
int runtime_changes_has_rewritten(const runtime_changes_journal *journal);

/** The paths of what runtime_changes_take_back left changed, an array of texts; NULL when memory runs out. */
cJSON *runtime_changes_left_by(const char *state, const char *host, const runtime_changes_journal *journal);

/** Releases what journal holds, the changes it kept staying as they are; it is empty again afterwards. */
void runtime_changes_end_journal(runtime_changes_journal *journal);

/**
 * Reverses entry, one unreversed record in registration of host, held when another unreversed
 * record of its target exists (a registration that cannot be read counts as one), and marks it
 * reversed, and drifted when it drifted, in registration, which the caller stores. The caller holds
 * runtime_hosts_lock. On NOT_REVERSED note says why and nothing is marked; failed is set when memory
 * ran out.
 */
runtime_change_reversal runtime_changes_reverse_entry(const char *state, const char *host, cJSON *registration,
                                                      cJSON *entry, runtime_change_note *note, int *failed);

/**
 * Has the oldest record in force about the file entry was put into say that the host made it, as entry, on its way out,
 * did, so that the file goes with the last of them; 0 when memory runs out.
 */
int runtime_changes_hand_over_created(cJSON *registration, const cJSON *entry);

/**
 * Has entry, about to be reversed, say that what it records may or may not be on the disk, so that a stop in between is
 * settled by the disk; 0 when memory runs out.
 */
int runtime_changes_note_reversing(cJSON *entry);

/** Takes back what runtime_changes_note_reversing had entry say, allocating nothing. */
void runtime_changes_end_reversing(cJSON *entry);

/**
 * Settles every pending record in registration against the disk, under runtime_hosts_lock held by
 * the caller. Answers 1 when it changed anything; when memory runs out it sets *out_of_memory and
 * answers 0, the registration then to be discarded rather than stored.
 */
int runtime_changes_settle_pending(cJSON *registration, int *out_of_memory);

typedef struct runtime_changes_holders {
    cJSON *holder;
    int unreadable;
    int failed;
} runtime_changes_holders;

/**
 * Another unreversed record of record's target, for a shared kind: in registration itself (record
 * excluded) or in any other registration under state/hosts. holder is a copy freed with cJSON_Delete.
 * unreadable is set when some other registration could not be read, failed when memory ran out.
 * The caller holds runtime_hosts_lock, so no registration changes between this check and the act.
 */
runtime_changes_holders runtime_changes_find_holder(const char *state, const char *host, const cJSON *registration,
                                                    const cJSON *record);

/**
 * Whether changes, host's next entry with root, want another kind of thing at a path than its records have there,
 * without writing anything: REFUSED as runtime_changes_begin answers then, UNNEEDED when none does, OUT_OF_MEMORY. The
 * caller holds runtime_hosts_lock.
 */
runtime_changes_outcome runtime_changes_look_at_kinds(const char *state, const char *host, const cJSON *changes,
                                                      const char *root);

/**
 * Whether change, which runtime_change_defect accepted, could be made as the disk stands, without writing anything:
 * REFUSED or FAILED as an apply answers before it writes, else UNNEEDED, or OUT_OF_MEMORY. A change host already holds
 * is not looked at, and a host with no registration that can be read holds none. The caller holds runtime_hosts_lock.
 */
runtime_changes_outcome runtime_changes_look_at(const char *state, const char *host, const cJSON *change);

/**
 * The {message, fix} refusal a REFUSED or FAILED outcome of applying change answers, whose fix says what to do about
 * the place that is in the way; NULL for any other outcome, or when memory runs out. change is one
 * runtime_change_defect accepted, or NULL when the outcome is about no single one. Defined in changes_refusal.c.
 */
cJSON *runtime_changes_refusal(const runtime_changes_outcome *outcome, const cJSON *change);

/**
 * Reverses, newest first, every unreversed change `host` recorded in `state`: { reversed, drifted }, or NULL with
 * *refusal set, or with it NULL when memory ran out. Defined in change_reversal.c.
 */
cJSON *runtime_changes_reverse(const char *state, const char *host, cJSON **refusal);

#endif
