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
 * alone, never its path or query. Every function but the free may be called from any thread, and none but the start,
 * the read and the join waits.
 */
typedef struct runtime_http_transfer runtime_http_transfer;

/** What is said of a url a redirect leads to: followed, or refused by the plugin's access or for the route it would pass. */
typedef enum runtime_http_hop {
    RUNTIME_HTTP_HOP_FOLLOWED,
    RUNTIME_HTTP_HOP_NOT_NAMED,
    RUNTIME_HTTP_HOP_PAST_ROUTE
} runtime_http_hop;

/**
 * What a transfer asks and tells whoever started it, on its own thread: `reachable` judges a url a redirect leads to,
 * and `finished` hears that the transfer is over and its thread about to return, which only a join is left to wait for.
 * The transfer reads nothing of its own after it, so `finished` may have it freed once that join returned.
 * `cancelled` hears on the canceller's thread that the request's cancel was cancelled; it calls nothing of the cancel.
 */
typedef struct runtime_http_listener {
    runtime_http_hop (*reachable)(void *context, const char *url);
    void (*finished)(void *context);
    void (*cancelled)(void *context);
    void *context;
} runtime_http_listener;

/**
 * Copies a request whose shape was checked, all of it, so everything after reads the copy and never the caller's
 * memory again. NULL when memory ran out.
 */
runtime_http_transfer *runtime_http_transfer_prepare(const runtime_http_request *request);

/**
 * Sends a prepared transfer through `proxy`, with `proxy_user` and `proxy_password` when given, each copied, as a
 * request naming them would. Whether it did; 0 when memory ran out, the transfer left as it was.
 */
int runtime_http_transfer_route_through(runtime_http_transfer *transfer, const char *proxy, const char *proxy_user,
                                        const char *proxy_password);

/**
 * Whether a transfer that ended before its head failed on the network or at its proxy, rather than being cancelled,
 * ended by its scope, stopped at a redirect, refused for the size of its head or for a certificate, or running out of
 * memory or of files.
 */
int runtime_http_transfer_failed(runtime_http_transfer *transfer);

/** The copied url, and the copied proxy or NULL, which the transfer sends exactly as they are. */
const char *runtime_http_transfer_url(const runtime_http_transfer *transfer);
const char *runtime_http_transfer_proxy(const runtime_http_transfer *transfer);

/**
 * Has `listener` hear of a prepared transfer, and the cancel its request named, when it named one, serve it until it is
 * let go, so it can be cancelled before it starts.
 *
 * @return OK; MALFORMED for a cancel serving another transfer; REFUSED for one already cancelled.
 */
spisor_status runtime_http_transfer_listen(runtime_http_transfer *transfer, const runtime_http_listener *listener,
                                           spisor_refusal *refusal);

/**
 * When a transfer that has its listener passes its deadline, on runtime_clock_milliseconds, below 0 for one without; it
 * counts from the listening on, so a wait before the start takes from it.
 */
double runtime_http_transfer_deadline(const runtime_http_transfer *transfer);

/** OK for a transfer nobody cancelled or ended, else REFUSED saying which. */
spisor_status runtime_http_transfer_check(runtime_http_transfer *transfer, spisor_refusal *refusal);

/**
 * Starts a transfer that has its listener on a thread of its own and waits for the response's head. `*started` says
 * whether a thread runs, which then tells `finished` and is to be joined, whatever the answer.
 *
 * @return OK with the transfer running; REFUSED for a transfer cancelled or ended before or while it waited, at once
 * even when its thread hears of it late, and for one that ended before its head; OUT_OF_MEMORY. The transfer stays the
 * caller's to free whatever the answer.
 */
spisor_status runtime_http_transfer_start(runtime_http_transfer *transfer, int *started, spisor_refusal *refusal);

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
 * open waiting for its head and a read waiting on the body, and every later one, answer REFUSED.
 */
void runtime_http_transfer_end(runtime_http_transfer *transfer);

/**
 * Asks a transfer nobody reads any more to stop, without waiting: its cancel is free for another request, and a read
 * still waiting on it answers REFUSED.
 */
void runtime_http_transfer_let_go(runtime_http_transfer *transfer);

/** Waits until the thread of a started transfer returned; called exactly once for each. */
void runtime_http_transfer_join(runtime_http_transfer *transfer);

/** A new cancel, not cancelled and serving nothing; NULL when memory ran out. */
runtime_http_cancel *runtime_http_cancel_create(void);

/**
 * Cancels from any thread, and stops the transfer the cancel serves: a wait for its head, or a read waiting on it and
 * every later one, answers REFUSED saying it was cancelled.
 */
void runtime_http_cancel_stop(runtime_http_cancel *cancel);

/** Frees a cancel; a transfer it still serves goes on without it. NULL does nothing. */
void runtime_http_cancel_free(runtime_http_cancel *cancel);

/** Frees a transfer whose thread was joined or never started, and which no read is inside. NULL does nothing. */
void runtime_http_transfer_free(runtime_http_transfer *transfer);

#endif
