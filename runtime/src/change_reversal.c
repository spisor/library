#include <stdio.h>
#include <string.h>

#include "abandoned_writes.h"
#include "change_kinds.h"
#include "changes.h"
#include "hosts_lock.h"
#include "json_members.h"
#include "json_service.h"
#include "lock_wait.h"
#include "registry.h"
#include "spisor/file.h"

#ifdef SPISOR_CHANGES_TEST_HOOKS
#include "change_reversal_hooks.h"

static long reversals_allowed = -1;

void runtime_changes_allow_reversals(long count) {
    reversals_allowed = count;
}

static int may_reverse_another(void) {
    if (reversals_allowed < 0) {
        return 1;
    }
    if (reversals_allowed == 0) {
        return 0;
    }
    reversals_allowed--;
    return 1;
}
#else
static int may_reverse_another(void) {
    return 1;
}
#endif

typedef struct reversal_session {
    const char *state;
    const char *host;
    cJSON *registration;
    cJSON *drifted;
    double above;
    const double *listed;
    size_t listed_count;
    int lock_held;
    int reversed;
    int finished;
    int is_cleared;
} reversal_session;

/** A step's stop for memory running out: 0, with no refusal. */
static int out_of_memory(cJSON **refusal) {
    *refusal = NULL;
    return 0;
}

/** A step's stop with a refusal, which is NULL when memory ran out building it: 0. */
static int fail(const char *message, const char *fix, cJSON **refusal) {
    *refusal = runtime_refusal(message, fix);
    return 0;
}

static double sequence_of(const cJSON *entry) {
    const cJSON *sequence = cJSON_GetObjectItemCaseSensitive(entry, "sequence");
    return cJSON_IsNumber(sequence) ? sequence->valuedouble : 0;
}

/** Whether the session may reverse entry: one of its listed sequences when it lists any, else any above `above`. */
static int is_selected(const reversal_session *session, const cJSON *entry) {
    double sequence = sequence_of(entry);
    if (session->listed == NULL) {
        return sequence > session->above;
    }
    for (size_t index = 0; index < session->listed_count; index++) {
        if (session->listed[index] == sequence) {
            return 1;
        }
    }
    return 0;
}

static cJSON *newest_unreversed(const reversal_session *session) {
    cJSON *newest = NULL;
    cJSON *entry;
    cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(session->registration, "changes")) {
        int unreversed = !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "reversed"));
        if (unreversed && is_selected(session, entry) &&
            (newest == NULL || sequence_of(entry) > sequence_of(newest))) {
            newest = entry;
        }
    }
    return newest;
}

static int add_drift(cJSON *drifted, const cJSON *entry, const char *detail) {
    cJSON *report = cJSON_CreateObject();
    int complete = report != NULL && cJSON_AddNumberToObject(report, "sequence", sequence_of(entry)) != NULL &&
                   cJSON_AddStringToObject(report, "kind",
                                           cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "kind"))) !=
                       NULL &&
                   cJSON_AddStringToObject(report, "detail", detail) != NULL;
    if (complete && cJSON_AddItemToArray(drifted, report)) {
        return 1;
    }
    cJSON_Delete(report);
    return 0;
}

static int refuse_unwritable(const reversal_session *session, cJSON **refusal) {
    char message[1024];
    snprintf(message, sizeof message, "the registration of host %s could not be written under %s", session->host,
             session->state);
    return fail(message, "make the registry writable and reverse again; what was reversed stays marked", refusal);
}

static int refuse_stuck(const cJSON *entry, const char *detail, cJSON **refusal) {
    char message[1400];
    snprintf(message, sizeof message, "change %.0f could not be reversed: %s", sequence_of(entry), detail);
    return fail(message, "fix the cause and reverse again; the newer changes stay reversed and none is reversed twice",
                refusal);
}

static int store(const reversal_session *session, cJSON **refusal) {
    runtime_registry_answer stored = runtime_registry_store(session->state, session->registration);
    if (stored == RUNTIME_REGISTRY_OK) {
        return 1;
    }
    return stored == RUNTIME_REGISTRY_OUT_OF_MEMORY ? out_of_memory(refusal) : refuse_unwritable(session, refusal);
}

/**
 * Reverses one change and stores its mark; answers 1 to go on, 0 to stop with *refusal set or not.
 *
 * @implNote It is stored pending first, so a stop after the disk was changed leaves a record the next call settles by
 * the disk, and not one that says what is no longer there.
 */
static int reverse_with_lock(reversal_session *session, cJSON *entry, cJSON **refusal) {
    int failed = 0;
    runtime_change_note note = {""};
    if (!runtime_changes_note_reversing(entry)) {
        return out_of_memory(refusal);
    }
    if (!store(session, refusal)) {
        return 0;
    }
    runtime_changes_end_reversing(entry);
    runtime_change_reversal reversal =
        runtime_changes_reverse_entry(session->state, session->host, session->registration, entry, &note, &failed);
    if (failed) {
        return out_of_memory(refusal);
    }
    if (reversal == RUNTIME_CHANGE_NOT_REVERSED) {
        return store(session, refusal) && refuse_stuck(entry, note.detail, refusal);
    }
    if (!runtime_changes_hand_over_created(session->registration, entry)) {
        return out_of_memory(refusal);
    }
    if (reversal == RUNTIME_CHANGE_DRIFTED && !add_drift(session->drifted, entry, note.detail)) {
        return out_of_memory(refusal);
    }
    if (!store(session, refusal)) {
        return 0;
    }
    session->reversed++;
    return 1;
}

/**
 * Takes the lock file entry names, which the other writers of its file take, in *guard, NULL for one that names none or
 * whose lock file is gone.
 *
 * @implNote A caller that holds the registry lock takes back its own changes, and holds the lock file from making them.
 */
static spisor_status lock_file_of(const reversal_session *session, const cJSON *entry, spisor_lock **guard) {
    const runtime_lock_wait wait = runtime_wait_for_locks(NULL);
    const char *lock = session->lock_held ? NULL : runtime_json_text(entry, "lock");
    spisor_file_presence presence = lock == NULL ? SPISOR_FILE_MISSING : spisor_probe_file(lock);
    *guard = NULL;
    if (presence == SPISOR_FILE_OUT_OF_MEMORY) {
        return SPISOR_OUT_OF_MEMORY;
    }
    return presence == SPISOR_FILE_MISSING ? SPISOR_OK : runtime_take_lock(lock, &wait, guard);
}

static int refuse_unlockable(const cJSON *entry, cJSON **refusal) {
    char detail[1200];
    snprintf(detail, sizeof detail, "its lock file %s could not be opened and locked, so it may be denied to you",
             runtime_json_text(entry, "lock"));
    return refuse_stuck(entry, detail, refusal);
}

static int reverse_one(reversal_session *session, cJSON *entry, cJSON **refusal) {
    spisor_lock *guard;
    spisor_status locked = lock_file_of(session, entry, &guard);
    if (locked == SPISOR_NONE) {
        *refusal = runtime_held_lock_refusal(runtime_json_text(entry, "lock"), "the settings folder");
        return 0;
    }
    if (locked != SPISOR_OK) {
        return locked == SPISOR_OUT_OF_MEMORY ? out_of_memory(refusal)
                                              : refuse_unlockable(entry, refusal);
    }
    int is_going_on = reverse_with_lock(session, entry, refusal);
    spisor_unlock(guard);
    return is_going_on;
}

static int refuse_unreadable(const char *host, cJSON **refusal) {
    char message[512];
    snprintf(message, sizeof message, "the registration of host %s is not readable", host);
    return fail(message, "repair or restore it; nothing more was reversed", refusal);
}

static int refuse_load(runtime_registry_answer loaded, const char *host, cJSON **refusal) {
    if (loaded == RUNTIME_REGISTRY_INVALID) {
        return fail("the host id is not a portable path segment", "send the id the host registered with", refusal);
    }
    if (loaded == RUNTIME_REGISTRY_UNREADABLE) {
        return refuse_unreadable(host, refusal);
    }
    return out_of_memory(refusal);
}

static int finish(reversal_session *session, int settled, cJSON **refusal) {
    session->finished = 1;
    return !settled || store(session, refusal);
}

/**
 * Deletes, once in a removal, what stopped writes left beside the files the host's changes are about; 0 out of memory.
 *
 * @implNote Before the records are settled, as one that was stopped in its first write is dropped then, and nothing
 * names its file any more. What stayed would also keep its folder from going.
 */
static int clear_abandoned(reversal_session *session) {
    if (!session->is_cleared && session->listed == NULL) {
        session->is_cleared = runtime_remove_abandoned_writes_of(
            cJSON_GetObjectItemCaseSensitive(session->registration, "changes"));
        return session->is_cleared;
    }
    return 1;
}

/** One step under the lock: read the registration afresh, settle it, reverse its newest change and store. */
static int reverse_step(reversal_session *session, cJSON **refusal) {
    int out_of_memory_settling = 0;
    runtime_registry_answer loaded = runtime_registry_load(session->state, session->host, &session->registration);
    if (loaded == RUNTIME_REGISTRY_ABSENT) {
        session->finished = 1;
        return 1;
    }
    if (loaded != RUNTIME_REGISTRY_OK) {
        return refuse_load(loaded, session->host, refusal);
    }
    if (!clear_abandoned(session)) {
        return out_of_memory(refusal);
    }
    int settled = runtime_changes_settle_pending(session->registration, &out_of_memory_settling);
    if (out_of_memory_settling) {
        return out_of_memory(refusal);
    }
    cJSON *entry = newest_unreversed(session);
    if (entry == NULL || !may_reverse_another()) {
        return finish(session, settled, refusal);
    }
    return reverse_one(session, entry, refusal);
}

static int refuse_unlocked(const char *state, cJSON **refusal) {
    char fix[2048];
    snprintf(fix, sizeof fix, "check that %s/hosts/.lock can be created, opened and locked", state);
    return fail("the registry lock could not be taken", fix, refusal);
}

/**
 * @implNote Unless the caller holds it, the lock is taken per change, not across the removal, so another host can
 * apply or reverse between two steps; each step reads every registration afresh under the lock, so its holder check,
 * its act on the disk and its store are one atomic step.
 */
static int reverse_steps(reversal_session *session, cJSON **refusal) {
    int going_on = 1;
    while (going_on && !session->finished) {
        spisor_lock *guard = NULL;
        spisor_status locked = session->lock_held ? SPISOR_OK : runtime_hosts_lock(session->state, &guard);
        if (locked == SPISOR_OUT_OF_MEMORY) {
            return out_of_memory(refusal);
        }
        if (locked != SPISOR_OK) {
            return refuse_unlocked(session->state, refusal);
        }
        going_on = reverse_step(session, refusal);
        spisor_unlock(guard);
        cJSON_Delete(session->registration);
        session->registration = NULL;
    }
    return going_on;
}

static int reverse_all(reversal_session *session, cJSON *result, cJSON **refusal) {
    if (!reverse_steps(session, refusal)) {
        return 0;
    }
    return cJSON_AddNumberToObject(result, "reversed", session->reversed) != NULL || out_of_memory(refusal);
}

/** Reverses as the session selects, under the caller's lock; *out_of_memory set when memory stopped it. */
static int reverse_held(reversal_session *session, int *out_of_memory) {
    cJSON *refusal = NULL;
    session->drifted = cJSON_CreateArray();
    int reversed = session->drifted != NULL && reverse_steps(session, &refusal);
    *out_of_memory = !reversed && refusal == NULL;
    cJSON_Delete(refusal);
    cJSON_Delete(session->drifted);
    return reversed;
}

int runtime_changes_reverse_listed_held(const char *state, const char *host, const double *sequences, size_t count,
                                        int *out_of_memory) {
    reversal_session session = {state, host, NULL, NULL, 0, sequences, count, 1, 0, 0, 0};
    return reverse_held(&session, out_of_memory);
}

/** @implNote A rewritten file is not the call's record to reverse, so it stays new, as the registration says. */
int runtime_changes_take_back(const char *state, const char *host, runtime_changes_journal *journal,
                              int *out_of_memory) {
    *out_of_memory = 0;
    runtime_changes_undoing undoing = runtime_changes_undo_journal(journal);
    if (undoing == RUNTIME_CHANGES_UNDONE) {
        return 1;
    }
    if (undoing == RUNTIME_CHANGES_REWRITTEN_ANEW) {
        *out_of_memory = !runtime_changes_distrust_rewritten(state, host, journal);
        return 0;
    }
    return runtime_changes_reverse_listed_held(state, host, journal->sequences, journal->count, out_of_memory) &&
           !runtime_changes_has_rewritten(journal);
}

cJSON *runtime_changes_reverse(const char *state, const char *host, cJSON **refusal) {
    reversal_session session = {state, host, NULL, NULL, -1, NULL, 0, 0, 0, 0, 0};
    cJSON *result = cJSON_CreateObject();
    *refusal = NULL;
    session.drifted = result == NULL ? NULL : cJSON_AddArrayToObject(result, "drifted");
    if (session.drifted == NULL || !reverse_all(&session, result, refusal)) {
        cJSON_Delete(result);
        return NULL;
    }
    return result;
}
