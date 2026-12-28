#ifndef RUNTIME_PUBLIC_CHANGES_H
#define RUNTIME_PUBLIC_CHANGES_H

/**
 * @file
 * runtime's `changes` service: the changes a registered host makes outside its own folders, each recorded in the
 * host's registration before it is made, so every one can be reversed. A size-prefixed struct is read only up to its
 * `size`. Text the caller hands in is NUL-terminated UTF-8 borrowed for the call; what an answer or a refusal points at
 * is the provider's until the release for its kind. A place is an absolute directory, as places' `resolve` answers it.
 */

#include <stddef.h>
#include <stdint.h>

#include "runtime/definition.h"
#include "spisor/status.h"
#include "spisor/value.h"

#ifdef __cplusplus
extern "C" {
#endif

/** What a change makes. Append-only: a published value keeps its number. */
typedef enum runtime_change_kind {
    /** A file at `path` holding `content`, or a copy of the file `source`, made runnable when `executable` is 1. */
    RUNTIME_CHANGE_KIND_FILE = 1,
    /** A directory at `path`. */
    RUNTIME_CHANGE_KIND_DIRECTORY = 2,
    /**
     * The member at `key`, a path of `key_count` member names, in the JSON file `file` set to `value`; `create` 1
     * makes the file when it is missing.
     */
    RUNTIME_CHANGE_KIND_JSON_KEY = 3,
    /** The one line `line` in the shell profile `file`; `create` 1 makes the profile when it is missing. */
    RUNTIME_CHANGE_KIND_PROFILE_LINE = 4,
    /**
     * The directory `directory` on the user's PATH: on Windows in the user's Path value, elsewhere as a line in each
     * profile under `home`, with `shell` naming the login shell or NULL. A `place`, an existing folder, stands in for
     * the user's PATH: on Windows the entry goes into the Path text of its file `Path`, elsewhere into the profiles in
     * it, and nothing of the user's is touched.
     */
    RUNTIME_CHANGE_KIND_PATH_ENTRY = 5
} runtime_change_kind;

/**
 * One change: `kind` a runtime_change_kind, and the fields that kind names, every other one NULL or 0. Paths are
 * absolute. `value` is data whose shape belongs to the file's owner. First shape ends at `shell`; `place` is read when
 * the size reaches it, and is NULL otherwise.
 */
typedef struct runtime_change {
    uint32_t size;
    uint32_t kind;
    const char *path;
    const char *content;
    uint32_t executable;
    const char *file;
    const char *const *key;
    size_t key_count;
    const spisor_value *value;
    uint32_t create;
    const char *line;
    const char *directory;
    const char *home;
    const char *source;
    const char *shell;
    const char *place;
} runtime_change;

/** A change for the registered host `host`, recorded in the `state` place. First shape ends at `change`. */
typedef struct runtime_changes_apply_argument {
    uint32_t size;
    const char *state;
    const char *host;
    const runtime_change *change;
} runtime_changes_apply_argument;

/**
 * Whether the change was recorded: `recorded` 1 for a new record numbered `sequence`; 0 when nothing was recorded,
 * either because the disk already held what was asked and no host holds it, `sequence` then 0, or because this host
 * already holds the same change, numbered `sequence`. It owns nothing. First shape ends at `sequence`.
 */
typedef struct runtime_changes_apply_answer {
    uint32_t size;
    uint32_t recorded;
    uint64_t sequence;
} runtime_changes_apply_answer;

/** Every change the host `host` recorded in the `state` place. First shape ends at `host`. */
typedef struct runtime_changes_reverse_argument {
    uint32_t size;
    const char *state;
    const char *host;
} runtime_changes_reverse_argument;

/**
 * A reversed change whose target no longer held what the host made, left as found: its sequence, its kind as the
 * record names it, and what drifted. An element of an array, so it has no size.
 */
typedef struct runtime_change_drift {
    uint64_t sequence;
    const char *kind;
    const char *detail;
} runtime_change_drift;

/** How many changes were reversed, and those of them that had drifted. First shape ends at `storage`. */
typedef struct runtime_changes_reverse_answer {
    uint32_t size;
    uint64_t reversed;
    const runtime_change_drift *drifted;
    size_t drifted_count;
    void *storage;
} runtime_changes_reverse_answer;

/** One change of an entry. An element of an array, so it has no size; the change it points at carries its own. */
typedef struct runtime_settled_change {
    const runtime_change *change;
} runtime_settled_change;

/**
 * The whole entry of the host `host` in an application: its `change_count` changes in the order they are made. `root`
 * is the absolute folder that belongs to the entry alone, where what an earlier entry put and this one no longer
 * names is taken back; NULL takes nothing back. `cache` is the absolute place of the set in use, where a native
 * host's registration is noted as finished, and `version` the version of the host that is calling, which has to be
 * the one in use there; both NULL for a host no install stored, which a program that lies in a native host's bundle
 * is not: it is refused without them. First shape ends at `version`.
 */
typedef struct runtime_changes_settle_argument {
    uint32_t size;
    const char *state;
    const char *host;
    const char *root;
    const runtime_settled_change *changes;
    size_t change_count;
    const char *cache;
    const char *version;
} runtime_changes_settle_argument;

/**
 * Something in the files the user has to be told of: its path, why, and what to do about it, both ready to be shown.
 * It is what of an earlier entry was not taken back, what they made of a file that was written anew, or a file in
 * which a setting of theirs was replaced, the setting named and never its value, or a file a link of theirs stands in
 * for. An element of an array, so it has no size.
 */
typedef struct runtime_change_left {
    const char *path;
    const char *reason;
    const char *fix;
} runtime_change_left;

/** What the user has to be told of once the entry stands. First shape ends at `storage`. */
typedef struct runtime_changes_settle_answer {
    uint32_t size;
    const runtime_change_left *left;
    size_t left_count;
    void *storage;
} runtime_changes_settle_answer;

/**
 * The changes service. The answer arguments are required and the refusal may be NULL for none. First shape ends at
 * `release_refusal`; `settle`, its release and `look` are there when the size reaches them.
 *
 * @revision 2
 */
typedef struct runtime_changes_definition {
    uint32_t size;
    void *context;
    /**
     * Records the change as pending, makes it, then marks it applied, so an interruption leaves a record of a change
     * that may have happened, never a change with no record; the next apply or reverse settles it against the disk.
     * A file this host already holds that is asked for with new content is rewritten under its record.
     *
     * @return OK; MALFORMED for a place that is not absolute, no host, or a change without the fields its kind needs;
     * REFUSED when the host is not registered, its registration is not readable, the change cannot be made or its
     * record cannot be written, nothing then changed or recorded; OUT_OF_MEMORY, nothing changed either, though once
     * the pending record was written its number is not handed out again.
     */
    spisor_status (*apply)(void *context, const runtime_changes_apply_argument *argument,
                           runtime_changes_apply_answer *answer, spisor_refusal *refusal);
    /**
     * Reverses the host's changes, newest first, each under the registry lock and stored as reversed before the next,
     * so an interruption leaves every change either reversed or still recorded. A change another host also holds is
     * left in place, and so is a file the user changed since, which is among the drifted.
     *
     * @return OK, also for a host with no registration; MALFORMED for a place that is not absolute or no host; REFUSED
     * when a change cannot be reversed or the registration cannot be read or written, the newer ones staying
     * reversed; OUT_OF_MEMORY, the change it was reversing left as recorded.
     */
    spisor_status (*reverse)(void *context, const runtime_changes_reverse_argument *argument,
                             runtime_changes_reverse_answer *answer, spisor_refusal *refusal);
    void (*release_reverse_answer)(void *context, runtime_changes_reverse_answer *answer);
    void (*release_refusal)(void *context, spisor_refusal *refusal);
    /**
     * Makes an entry what `changes` say, under the registry lock from the first change to the last: each is applied as
     * `apply` does, and either all of them stand or none, a file rewritten on the way getting its earlier bytes back.
     * Then what the host recorded at or beneath `root` and no change names is taken back: files, folders, members of a
     * JSON file and profile lines, but no PATH entry. What the user changed since, a folder holding such a file or one
     * no record names, what lies behind a link and what is held open is left, named in the answer, stays recorded, and
     * is looked at again by the next settle. The same entry again records nothing. A file, a folder or a JSON file of
     * the entry that is gone is made anew, so a deleted entry comes back whole, and a member or line taken out of its
     * file is set again. What the user changed stays until the entry asks for something else there: a file is then kept
     * beside the new one as `<name>.yours`, and a member's value in the record until the host is removed, both named in
     * the answer. A path stays what it is, a file written whole, members of one, lines in one, or a folder: an entry
     * that wants another kind there than the last had is refused. CONTENT.md has the whole table, "An entry from one
     * version to the next".
     *
     * An entry is the last a host's registration needs, so with a `cache` its registration is no longer left to do for
     * whoever starts next. A `version` that an update replaced meanwhile writes nothing over the newer entry: it is
     * refused, with "start it again", before anything is changed.
     *
     * @return OK, also with something left; MALFORMED for a place or a root that is not absolute, no host, a cache
     * without a version, or a change without the fields its kind needs, or two that want different things at one
     * path, nothing then changed; REFUSED when the version is not the one in use or not the one registered, the
     * registration is not readable, or a change cannot be made or recorded, the entry then as it was, but for what
     * the disk did not let be undone, which the refusal names and the next settle puts right, or when the host's row
     * of an unfinished install cannot be taken out, the entry then as `changes` say; OUT_OF_MEMORY, the entry as it
     * was, or, when it was taking back what is left over, as `changes` say with the rest still recorded.
     */
    spisor_status (*settle)(void *context, const runtime_changes_settle_argument *argument,
                            runtime_changes_settle_answer *answer, spisor_refusal *refusal);
    void (*release_settle_answer)(void *context, runtime_changes_settle_answer *answer);
    /**
     * Whether `settle` with the same argument could make its changes as the disk stands now, for a host to ask before
     * it registers. It changes nothing, asks for no registration, and does not compare `version`. What only shows in
     * writing is not found: a file that cannot be written, a full disk, and whatever changes before `settle` is called.
     *
     * @return OK when nothing stands in the way; REFUSED with the reason and the fix `settle` would refuse with;
     * MALFORMED as `settle`; OUT_OF_MEMORY.
     */
    spisor_status (*look)(void *context, const runtime_changes_settle_argument *argument, spisor_refusal *refusal);
} runtime_changes_definition;

/** The static runtime_changes_definition, living until the library is unloaded. */
RUNTIME_DEFINITION_API const void *runtime_changes_definition_of(void);

#ifdef __cplusplus
}
#endif

#endif
