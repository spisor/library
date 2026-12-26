#ifndef RUNTIME_FETCH_MANY_H
#define RUNTIME_FETCH_MANY_H

#include <stddef.h>
#include <stdint.h>

#include "download/cancel.h"
#include "runtime/fetch.h"

#define RUNTIME_FAILING_SERVERS_KEPT 16

/**
 * The servers whose tries one file of a call used up, so that each further file asks them only once
 * until they answer again. Begins as {0}, is
 * used by one thread at a time and holds nothing to free.
 *
 * @implNote A server is kept by the hash of its scheme, name and port, and the one kept longest makes room, so keeping
 * one never runs out of memory.
 */
typedef struct runtime_failing_servers {
    uint64_t hashes[RUNTIME_FAILING_SERVERS_KEPT];
    size_t count;
} runtime_failing_servers;

/** Keeps the server of url in servers; nothing for NULL. */
void runtime_keep_failing_server(runtime_failing_servers *servers, const char *url);

/** Takes the server of url out of servers, as one that answered has all its tries again; nothing for NULL. */
void runtime_forget_failing_server(runtime_failing_servers *servers, const char *url);

/** Whether the server of url is kept; 0 for NULL. */
int runtime_is_failing_server(const runtime_failing_servers *servers, const char *url);

/**
 * runtime_fetch_stoppable for one of the files a call fetches, which knows the servers that failed for a file before it;
 * NULL for a file fetched alone.
 */
spisor_status runtime_fetch_one_of_many(const runtime_fetch_get_argument *argument, download_cancel *stop,
                                        runtime_failing_servers *servers, runtime_fetch_get_answer *answer,
                                        spisor_refusal *refusal);

#endif
