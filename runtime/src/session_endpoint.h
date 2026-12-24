#ifndef RUNTIME_SESSION_ENDPOINT_H
#define RUNTIME_SESSION_ENDPOINT_H

#include <stddef.h>

#include "cJSON.h"

/** The digits of an endpoint's random name; a socket, whose folder is the user's alone, takes the first 16. */
#define RUNTIME_ENDPOINT_NAME_LENGTH 32

/**
 * Makes folder when it is missing and holds it to its user: 1 once only the user can read what it holds; 0 with
 * *refusal set when it is a link, another user's or cannot be made so, or with it NULL when memory runs out.
 *
 * @implNote POSIX: mode 0700, as the wire's endpoint requires of a socket's folder (weivel/wire_endpoint.h). Windows: an
 * access list naming the user alone, inheriting nothing from its parent and inherited by every file in it, so a state
 * folder on a drive any user may write is no weaker than one in the user's profile; a drive that keeps no access lists
 * is refused.
 */
int runtime_make_users_folder(const char *folder, cJSON **refusal);

/**
 * The endpoint named by name, RUNTIME_ENDPOINT_NAME_LENGTH random digits: `\\.\pipe\spisor-<name>` on Windows, elsewhere
 * a socket in folder, or, where that path is longer than the system's socket address holds, in a short folder only the
 * user can enter: `$XDG_RUNTIME_DIR/spisor` when environment names one that is the user's alone, else `spisor-<user>` in
 * the system's temporary folder. NULL with *refusal set when the short folder is not the user's alone or the path does
 * not fit there either, or with it NULL when memory runs out.
 */
char *runtime_new_endpoint(const char *folder, const cJSON *environment, const char *name, cJSON **refusal);

/** runtime_new_endpoint on a system whose socket address holds at most longest bytes; no Windows pipe reads longest. */
char *runtime_new_endpoint_within(const char *folder, const cJSON *environment, const char *name, size_t longest,
                                  cJSON **refusal);

/** Whether a program listens at endpoint, as far as its socket or pipe standing there tells. */
int runtime_is_endpoint_open(const char *endpoint);

/**
 * Removes what a program killed while it listened at endpoint left, its socket and lock, only ever ones named as
 * runtime_new_endpoint names them in a folder that is the user's alone; a pipe leaves nothing.
 */
void runtime_remove_endpoint(const char *endpoint);

#endif
