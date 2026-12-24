#ifndef RUNTIME_SESSION_ENTRY_H
#define RUNTIME_SESSION_ENTRY_H

#include "cJSON.h"

#define RUNTIME_ENTRY_DIGITS 64
#define RUNTIME_EARLIER_ENTRIES 8

/**
 * @file
 * The secret that lets a session's own windows in at a front door that asks for one: 64 random hexadecimal digits in
 * `<state>/wire/<host_id>.entry`, which only the user may read (runtime_make_users_folder). It is one for all windows of a
 * session, since they share a front door, and stays through every start of that one. `<state>/wire/<host_id>.entries-before`
 * holds those of the last sessions, one after the other, the latest first. Neither states a format: what is no such run of
 * digits is taken for none and written over, so a secret of another form needs a file of another name.
 *
 * @implNote Never kept in the ready record, which is no private file, nor printed: who needs the address for people reads
 * it without the secret.
 */

/** The secret, freed with runtime_free_entry; NULL for none, or with *out_of_memory set. */
char *runtime_read_entry(const char *state, const char *host_id, int *out_of_memory);

/** The secrets of one loader's last sessions. */
typedef struct runtime_earlier_entries {
    char secrets[RUNTIME_EARLIER_ENTRIES][RUNTIME_ENTRY_DIGITS + 1];
    size_t count;
} runtime_earlier_entries;

/** Reads the secrets of the sessions before, none when the file is not what it should be; 0 when memory runs out. */
int runtime_read_earlier_entries(const char *state, const char *host_id, runtime_earlier_entries *earlier);

/** Deletes every secret of the host; 0 with *refusal set when one stays, or out of memory. */
int runtime_remove_entries(const char *state, const char *host_id, cJSON **refusal);

/** Draws the secret when there is none; 0 with *refusal set when it cannot be drawn or written, or out of memory. */
int runtime_make_entry(const char *state, const char *host_id, cJSON **refusal);

/**
 * Draws another in place of the one there is, which is kept among the earlier ones, as a new session begins, and none where
 * there is none; 0 as above.
 */
int runtime_renew_entry(const char *state, const char *host_id, cJSON **refusal);

/**
 * The address the session's windows are handed, freed with runtime_free_entry: address with the secret as the first part of
 * its path; NULL when memory runs out. Everything a person reads, and every record but an application's environment, holds
 * the address without it.
 */
char *runtime_address_with_entry(const char *address, const char *secret);

/** Overwrites the secret and frees it; NULL does nothing. */
void runtime_free_entry(char *secret);

#endif
