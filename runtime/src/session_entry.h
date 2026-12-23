#ifndef RUNTIME_SESSION_ENTRY_H
#define RUNTIME_SESSION_ENTRY_H

#include "cJSON.h"

#define RUNTIME_ENTRY_DIGITS 64

/**
 * @file
 * The secret that lets a session's own windows in at a front door that asks for one: 64 random hexadecimal digits in
 * `<state>/wire/<host_id>.entry`, which only the user may read (runtime_make_users_folder). It is one for all windows of a
 * session, since they share a front door, and stays through every start of that one.
 *
 * @implNote Never kept in the ready record, which is no private file, nor printed: who needs the address for people reads
 * it without the secret.
 */

/** The secret, freed with runtime_free_entry; NULL for none, or with *out_of_memory set. */
char *runtime_read_entry(const char *state, const char *host_id, int *out_of_memory);

/** Draws the secret when there is none; 0 with *refusal set when it cannot be drawn or written, or out of memory. */
int runtime_make_entry(const char *state, const char *host_id, cJSON **refusal);

/** Draws another in place of the one there is, as a new session begins, and none where there is none; 0 as above. */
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
