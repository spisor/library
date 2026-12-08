#ifndef RUNTIME_HTTP_TRANSFER_H
#define RUNTIME_HTTP_TRANSFER_H

#include <stddef.h>
#include <stdint.h>

#include "runtime/http.h"
#include "spisor/status.h"

/**
 * One response's transfer: intisy/download streaming it on a thread of its own, its `bytes` callback handing each
 * chunk over and waiting until a read took it, so the transfer holds no more than one chunk. Every function but the
 * free may be called from any thread.
 */
typedef struct runtime_http_transfer runtime_http_transfer;

/**
 * Starts a checked request on a thread of its own, copying all of it, and waits for the response's head. The request's
 * cancel, when it names one, serves this transfer until it is freed.
 *
 * @return OK with `*transfer` running; MALFORMED for a cancel serving another transfer; REFUSED for a cancel already
 * cancelled or cancelled while waiting, saying so; REFUSED with intisy/download's detail and fix for a transfer that
 * ended before its head; OUT_OF_MEMORY. `*transfer` is NULL unless the answer is OK, and then nothing of it runs.
 */
spisor_status runtime_http_transfer_open(const runtime_http_request *request, runtime_http_transfer **transfer,
                                         spisor_refusal *refusal);

int64_t runtime_http_transfer_status(const runtime_http_transfer *transfer);

/** The headers the request asked for, in its order, each `value` NULL when the response sent none. */
const runtime_http_header *runtime_http_transfer_headers(const runtime_http_transfer *transfer, size_t *count);

/**
 * Takes the next chunk, waiting until it arrived: `*bytes` of `*length`, freed by the caller.
 *
 * @return OK; NONE at the end of the body; REFUSED once cancelled, and for a transfer that ended on a failure, with
 * intisy/download's detail and fix; OUT_OF_MEMORY.
 */
spisor_status runtime_http_transfer_read(runtime_http_transfer *transfer, uint8_t **bytes, size_t *length,
                                         spisor_refusal *refusal);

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
