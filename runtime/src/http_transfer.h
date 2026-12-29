#ifndef RUNTIME_HTTP_TRANSFER_H
#define RUNTIME_HTTP_TRANSFER_H

#include <stddef.h>
#include <stdint.h>

#include "runtime/http.h"
#include "spisor/status.h"

/**
 * One response's transfer: intisy/download streaming it on a thread of its own, its `bytes` callback handing each
 * chunk over and waiting until a read took it, but no longer than the request's deadline and idle limit allow, so the
 * transfer holds no more than one chunk and no thread past its limits. Every refusal it words names the url's origin
 * alone, never its path or query. Every function but the free may be called from any thread.
 */
typedef struct runtime_http_transfer runtime_http_transfer;

/** What is said of a url a redirect leads to: followed, or refused by the plugin's access or for the route it would pass. */
typedef enum runtime_http_hop {
    RUNTIME_HTTP_HOP_FOLLOWED,
    RUNTIME_HTTP_HOP_NOT_NAMED,
    RUNTIME_HTTP_HOP_PAST_ROUTE
} runtime_http_hop;

/** Judges a url a redirect leads to; asked on the transfer's thread. */
typedef runtime_http_hop (*runtime_http_reachable)(void *context, const char *url);

/**
 * Copies a request whose shape was checked, all of it, so everything after reads the copy and never the caller's
 * memory again. NULL when memory ran out.
 */
runtime_http_transfer *runtime_http_transfer_prepare(const runtime_http_request *request);

/**
 * Sends a prepared transfer through `proxy`, with `proxy_user` and `proxy_password` when given, each copied, as a request
 * naming them would. Whether it did; 0 when memory ran out, the transfer left as it was.
 */
int runtime_http_transfer_route_through(runtime_http_transfer *transfer, const char *proxy, const char *proxy_user,
                                        const char *proxy_password);

/**
 * Whether a transfer that ended before its head failed on the network or at its proxy, rather than being cancelled,
 * ended by its scope, stopped at a redirect, or running out of memory.
 */
int runtime_http_transfer_failed(runtime_http_transfer *transfer);

/** The copied url, and the copied proxy or NULL, which the transfer sends exactly as they are. */
const char *runtime_http_transfer_url(const runtime_http_transfer *transfer);
const char *runtime_http_transfer_proxy(const runtime_http_transfer *transfer);

/**
 * Starts a prepared transfer on a thread of its own and waits for the response's head; every redirect is followed
 * only where `reachable` says so. The copied cancel, when the request named one, serves this transfer until it is freed.
 *
 * @return OK with the transfer running; MALFORMED for a cancel serving another transfer; REFUSED for a cancel already
 * cancelled or cancelled while waiting, saying so, for a transfer ended before or while it waited, and for one that
 * ended before its head; OUT_OF_MEMORY. The transfer stays the caller's to free whatever the answer.
 */
spisor_status runtime_http_transfer_start(runtime_http_transfer *transfer, runtime_http_reachable reachable,
                                          void *context, spisor_refusal *refusal);

int64_t runtime_http_transfer_status(const runtime_http_transfer *transfer);

/** The headers the request asked for, in its order, each `value` NULL when the response sent none. */
const runtime_http_header *runtime_http_transfer_headers(const runtime_http_transfer *transfer, size_t *count);

/** Every header the response sent, asked for or not, the repeats of a name in the order sent. */
const runtime_http_header *runtime_http_transfer_all_headers(const runtime_http_transfer *transfer, size_t *count);

/**
 * Takes the next chunk, waiting until it arrived: `*bytes` of `*length`, freed by the caller.
 *
 * @return OK; NONE at the end of the body; REFUSED once cancelled or ended, and for a transfer that ended on a
 * failure or passed its limits; OUT_OF_MEMORY.
 */
spisor_status runtime_http_transfer_read(runtime_http_transfer *transfer, uint8_t **bytes, size_t *length,
                                         spisor_refusal *refusal);

/**
 * Ends a transfer for good, as the release of its scope does, without waiting: a start not yet begun never begins, an
 * open waiting for its head and a read waiting on the body, and every later one, answer REFUSED. Its memory stays
 * until runtime_http_transfer_free.
 */
void runtime_http_transfer_end(runtime_http_transfer *transfer);

/** Waits until an ended transfer's thread has finished; a transfer that never started one returns at once. */
void runtime_http_transfer_wait(runtime_http_transfer *transfer);

/** A new cancel, not cancelled and serving nothing; NULL when memory ran out. */
runtime_http_cancel *runtime_http_cancel_create(void);

/**
 * Cancels from any thread, and stops the transfer the cancel serves: a wait for its head, or a read waiting on it and
 * every later one, answers REFUSED saying it was cancelled.
 */
void runtime_http_cancel_stop(runtime_http_cancel *cancel);

/** Frees a cancel; a transfer it still serves goes on without it. NULL does nothing. */
void runtime_http_cancel_free(runtime_http_cancel *cancel);

/**
 * Stops a transfer still running, waits until no read is inside it and its thread ended, and frees it. NULL does
 * nothing.
 */
void runtime_http_transfer_free(runtime_http_transfer *transfer);

#endif
