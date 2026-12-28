#ifndef RUNTIME_OWN_SETTINGS_H
#define RUNTIME_OWN_SETTINGS_H

#include "cJSON.h"
#include "changes_settle.h"
#include "hosts_lock.h"
#include "lock_wait.h"

/** The settings in the home of the registered host `host`, which no other host reads. */
typedef struct runtime_own_settings {
    const char *state;
    const char *host;
    const char *home;
} runtime_own_settings;

/** What an enabling writes: the folder of the settings, the lock every writer of them takes, and their file. */
typedef struct runtime_own_places {
    char *folder;
    char *lock;
    char *file;
} runtime_own_places;

/** Settings no other writer can change; the caller zeroes it and reads none of it. */
typedef struct runtime_held_settings {
    runtime_own_settings settings;
    runtime_own_places places;
    cJSON *making;
    runtime_changes_settling made;
    int is_made;
    int is_used;
    spisor_lock *guard;
} runtime_held_settings;

/**
 * Makes what is missing of the folders and the lock file of settings, recording each as a change of the host, and takes
 * the lock as wait says: 1, or 0 with *refusal set, or with it NULL when memory runs out. The caller holds
 * runtime_hosts_lock until after runtime_let_go_of_own_settings, which it calls whatever this answers.
 */
int runtime_hold_own_settings(const runtime_own_settings *settings, const runtime_lock_wait *wait,
                              runtime_held_settings *held, cJSON **refusal);

/** runtime_enable_in_own_settings for settings that are held. */
int runtime_enable_in_held_settings(runtime_held_settings *held, const cJSON *ids, cJSON **refusal);

/**
 * Takes back the folders and the lock file when nothing was enabled and nothing of a refused enabling had to stay;
 * *refusal then as runtime_changes_settle_undo.
 */
void runtime_let_go_of_own_settings(runtime_held_settings *held, cJSON **refusal);

/**
 * Enables every plugin of ids, an array of strings, in the application layer of settings, all of them or none,
 * recording each and the folders and lock file made for it as changes of the host, so that removing the host takes back
 * what the user left as it was: 1, or 0 with *refusal set, or with it NULL when memory runs out. Nothing is done unless
 * condition, which may be NULL, is met. The caller must not hold runtime_hosts_lock.
 */
int runtime_enable_in_own_settings(const runtime_own_settings *settings, const cJSON *ids,
                                   const runtime_lock_condition *condition, cJSON **refusal);

#endif
