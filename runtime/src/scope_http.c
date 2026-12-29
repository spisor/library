#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "atomic.h"
#include "access_note.h"
#include "definition_support.h"
#include "download/origin.h"
#include "http_access.h"
#include "http_transfer.h"
#include "own_contracts.h"
#include "plugin_scope.h"
#include "scope_routes.h"
#include "spisor/definition.h"
#include "standard_refusal.h"
#include "thread.h"

#define REQUEST_SHAPE SPISOR_SHAPE_THROUGH(runtime_http_request, route_key)
#define RESPONSE_SHAPE SPISOR_SHAPE_THROUGH(runtime_http_response, storage)
#define WHOLE_RESPONSE_SHAPE SPISOR_SHAPE_THROUGH(runtime_http_response, all_header_count)
#define CHUNK_SHAPE SPISOR_SHAPE_THROUGH(runtime_http_chunk, storage)
#define REQUEST_HEADER "runtime/http.h's runtime_http_request"

/**
 * One response, from the moment its `open` starts. It holds a reference to its scope, so it is freed whole at its own
 * release even after the scope was released, and it is listed in the scope before its transfer starts, so the scope's
 * release ends it even while its `open` still waits. It is freed when its last reference drops: the one its `open`
 * took, which the response's release or a failed `open` gives back, and the one the scope's release holds while it
 * waits for the transfer to end. `way` is the way a route chose for it, empty when none did; `unrouted` is set for a
 * request no route was asked for that names no proxy of its own.
 */
struct runtime_scope_response {
    runtime_http_transfer *transfer;
    runtime_route_way way;
    int unrouted;
    runtime_plugin_scope *scope;
    int listed;
    struct runtime_scope_response *previous;
    struct runtime_scope_response *next;
    struct runtime_scope_response *ending_next;
    volatile long references;
};

static void drop_response(runtime_scope_response *response) {
    if (runtime_atomic_decrement(&response->references) > 0) {
        return;
    }
    runtime_http_transfer_free(response->transfer);
    runtime_route_way_free(&response->way);
    runtime_plugin_scope_release(response->scope);
    spisor_memory_release(response);
}

static spisor_status refuse_full(spisor_refusal *refusal) {
    char detail[160];
    snprintf(detail, sizeof detail, "the plugin already holds %d open responses, the most one scope holds",
             RUNTIME_HTTP_OPEN_RESPONSES);
    return spisor_refuse_as(refusal, SPISOR_REFUSED, detail, "release a response it no longer reads, then open again");
}

static spisor_status refuse_released_scope(spisor_refusal *refusal) {
    return spisor_refuse_as(refusal, SPISOR_REFUSED, "the plugin's scope was released",
                            "send the request through a scope that is open");
}

/** Takes one of the scope's open-response places, refusing when the scope was released or every place is taken. */
static spisor_status take_place(runtime_scope_responses *responses, spisor_refusal *refusal) {
    spisor_status status = SPISOR_OK;
    spisor_mutex_lock(&responses->lock);
    if (responses->ended) {
        status = refuse_released_scope(refusal);
    } else if (responses->count >= RUNTIME_HTTP_OPEN_RESPONSES) {
        status = refuse_full(refusal);
    } else {
        responses->count++;
    }
    spisor_mutex_unlock(&responses->lock);
    return status;
}

static void give_back_place(runtime_scope_responses *responses) {
    spisor_mutex_lock(&responses->lock);
    responses->count--;
    spisor_mutex_unlock(&responses->lock);
}

/** Lists a response unless the scope was released meanwhile; whether it was listed. */
static int list_response(runtime_scope_responses *responses, runtime_scope_response *response) {
    int listed;
    spisor_mutex_lock(&responses->lock);
    listed = !responses->ended;
    if (listed) {
        response->next = responses->first;
        if (responses->first != NULL) {
            responses->first->previous = response;
        }
        responses->first = response;
        response->listed = 1;
    }
    spisor_mutex_unlock(&responses->lock);
    return listed;
}

/** Unlists a response and gives its place back. */
static void unlist_response(runtime_scope_responses *responses, runtime_scope_response *response) {
    spisor_mutex_lock(&responses->lock);
    if (response->listed) {
        if (response->previous != NULL) {
            response->previous->next = response->next;
        } else {
            responses->first = response->next;
        }
        if (response->next != NULL) {
            response->next->previous = response->previous;
        }
        response->listed = 0;
    }
    responses->count--;
    spisor_mutex_unlock(&responses->lock);
}

/** The member a request carries unusably, or NULL for a request open can send. */
static const char *unusable_member(const runtime_http_request *request) {
    if (!runtime_is_text(request->url)) {
        return "url";
    }
    if (request->body == NULL && request->body_length > 0) {
        return "body";
    }
    if (!runtime_are_texts(request->header_lines, request->header_line_count, 0)) {
        return "header_lines";
    }
    if (!runtime_are_texts(request->secret_header_lines, request->secret_header_line_count, 0)) {
        return "secret_header_lines";
    }
    if (!runtime_are_texts(request->response_header_names, request->response_header_name_count, 0)) {
        return "response_header_names";
    }
    if (spisor_has_shape(request->size, SPISOR_SHAPE_THROUGH(runtime_http_request, redirects_answered)) &&
        request->redirects_answered > 1) {
        return "redirects_answered";
    }
    return request->limited > 1 ? "limited" : NULL;
}

static int takes_all_headers(const runtime_http_response *response) {
    return spisor_has_shape(response->size, WHOLE_RESPONSE_SHAPE);
}

static int is_empty_response(const runtime_http_response *response) {
    return SPISOR_IS_EMPTY_COUNTED_ANSWER(response, RESPONSE_SHAPE, response->header_count) &&
           response->headers == NULL &&
           (!takes_all_headers(response) || (response->all_headers == NULL && response->all_header_count == 0));
}

static spisor_status check_request(const runtime_http_request *request, runtime_http_response *response,
                                   spisor_refusal *refusal) {
    const char *member;
    if (request == NULL || !spisor_has_shape(request->size, REQUEST_SHAPE) ||
        !is_empty_response(response)) {
        return spisor_refuse_shape(refusal, "http's open");
    }
    member = unusable_member(request);
    return member == NULL ? SPISOR_OK : runtime_refuse_member(refusal, member, REQUEST_HEADER);
}

/**
 * The hop check every transfer of a scope follows: a redirect goes only to an origin the plugin's access names, and one
 * of a request no route was asked for only where none would be.
 */
static runtime_http_hop judge_hop(void *context, const char *url) {
    const runtime_scope_response *response = context;
    int allowed = 0;
    if (runtime_http_may_reach(response->scope, url, &allowed) != SPISOR_OK || !allowed) {
        return RUNTIME_HTTP_HOP_NOT_NAMED;
    }
    int passes_route = response->unrouted && runtime_routes_carry(url) && runtime_routes_apply(response->scope);
    return passes_route ? RUNTIME_HTTP_HOP_PAST_ROUTE : RUNTIME_HTTP_HOP_FOLLOWED;
}

/** A response holding `transfer` and a reference to `scope`, or NULL with the transfer freed when memory ran out. */
static runtime_scope_response *new_response(runtime_plugin_scope *scope, runtime_http_transfer *transfer) {
    runtime_scope_response *response = spisor_memory_allocate_zeroed(1, sizeof *response);
    if (response == NULL) {
        runtime_http_transfer_free(transfer);
        return NULL;
    }
    response->transfer = transfer;
    response->scope = scope;
    response->references = 1;
    runtime_plugin_scope_hold(scope);
    return response;
}

/**
 * Starts a prepared transfer the access check passed, in one of the scope's places, into `*opened`, setting `*failed`
 * when it failed on the network before its head. The response holds the scope and is listed before the transfer
 * starts, since the start waits on the network and the scope may be released meanwhile; the release then ends the
 * transfer and this open answers REFUSED.
 */
static spisor_status start_in_scope(runtime_plugin_scope *scope, runtime_http_transfer *transfer, int unrouted,
                                    runtime_scope_response **opened, int *failed, spisor_refusal *refusal) {
    spisor_status status = take_place(&scope->responses, refusal);
    if (status != SPISOR_OK) {
        runtime_http_transfer_free(transfer);
        return status;
    }
    *opened = new_response(scope, transfer);
    if (*opened == NULL) {
        give_back_place(&scope->responses);
        return SPISOR_OUT_OF_MEMORY;
    }
    (*opened)->unrouted = unrouted;
    if (!list_response(&scope->responses, *opened)) {
        status = refuse_released_scope(refusal);
    } else {
        status = runtime_http_transfer_start(transfer, judge_hop, *opened, refusal);
    }
    if (status != SPISOR_OK) {
        *failed = runtime_http_transfer_failed((*opened)->transfer);
        unlist_response(&scope->responses, *opened);
        drop_response(*opened);
        *opened = NULL;
    }
    return status;
}

/**
 * Asks the route which way a request naming no proxy of its own leaves, into `way`, and sends the transfer through the
 * proxy it chose; a request naming its own proxy is never routed, nor one that stays on this machine or goes in clear
 * to its network.
 */
static spisor_status route_transfer(const runtime_plugin_scope *scope, const runtime_http_request *request,
                                    runtime_http_transfer *transfer, runtime_route_way *way, spisor_refusal *refusal) {
    spisor_status status;
    if (runtime_http_transfer_proxy(transfer) != NULL || !runtime_routes_carry(runtime_http_transfer_url(transfer))) {
        return SPISOR_OK;
    }
    status = runtime_routes_choose(scope, runtime_http_transfer_url(transfer), request->route_key, way, refusal);
    if (status == SPISOR_NONE) {
        return SPISOR_OK;
    }
    if (status == SPISOR_OK && way->proxy != NULL &&
        !runtime_http_transfer_route_through(transfer, way->proxy, way->proxy_user, way->proxy_password)) {
        runtime_route_way_free(way);
        status = SPISOR_OUT_OF_MEMORY;
    }
    return status;
}

static uint64_t milliseconds_since(double started) {
    double elapsed = runtime_clock_milliseconds() - started;
    return elapsed > 0.0 ? (uint64_t)elapsed : 0;
}

/**
 * Starts the transfer and tells the route that chose its way, if one did, whether it reached its head, then hands the
 * way to the response, which keeps it for `limited`.
 */
static spisor_status start_routed(runtime_plugin_scope *scope, runtime_http_transfer *transfer, runtime_route_way *way,
                                  runtime_scope_response **opened, spisor_refusal *refusal) {
    double sent = runtime_clock_milliseconds();
    int failed = 0;
    int unrouted = way->route == NULL && runtime_http_transfer_proxy(transfer) == NULL;
    spisor_status status = start_in_scope(scope, transfer, unrouted, opened, &failed, refusal);
    if (status == SPISOR_OK) {
        runtime_routes_hear(way, RUNTIME_ROUTE_SUCCEEDED, milliseconds_since(sent));
        (*opened)->way = *way;
        memset(way, 0, sizeof *way);
    } else {
        if (failed) {
            runtime_routes_hear(way, RUNTIME_ROUTE_FAILED, 0);
        }
        runtime_route_way_free(way);
    }
    return status;
}

static void fill_response(runtime_http_response *response, runtime_scope_response *opened) {
    response->status = runtime_http_transfer_status(opened->transfer);
    response->headers = runtime_http_transfer_headers(opened->transfer, &response->header_count);
    response->storage = opened;
    if (takes_all_headers(response)) {
        response->all_headers = runtime_http_transfer_all_headers(opened->transfer, &response->all_header_count);
    }
    runtime_zero_beyond(response, sizeof *response);
}

/** The request is copied first and the copy checked and sent, so nothing the caller changes meanwhile is read. */
static spisor_status open_response(void *context, const runtime_http_request *request,
                                   runtime_http_response *response, spisor_refusal *refusal) {
    runtime_plugin_scope *scope = context;
    runtime_http_transfer *transfer = NULL;
    runtime_scope_response *opened = NULL;
    runtime_route_way way;
    spisor_status status = check_request(request, response, refusal);
    memset(&way, 0, sizeof way);
    if (status == SPISOR_OK) {
        transfer = runtime_http_transfer_prepare(request);
        status = transfer == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
    }
    if (status == SPISOR_OK) {
        status = runtime_http_check_access(scope, runtime_http_transfer_url(transfer),
                                           runtime_http_transfer_proxy(transfer), refusal);
    }
    if (status == SPISOR_OK) {
        status = route_transfer(scope, request, transfer, &way, refusal);
    }
    if (status != SPISOR_OK) {
        runtime_http_transfer_free(transfer);
    } else {
        status = start_routed(scope, transfer, &way, &opened, refusal);
    }
    if (status != SPISOR_OK) {
        return status;
    }
    fill_response(response, opened);
    return SPISOR_OK;
}

static int is_open(const runtime_http_response *response) {
    return response != NULL && spisor_has_shape(response->size, RESPONSE_SHAPE) && response->storage != NULL;
}

static spisor_status read_chunk(void *context, const runtime_http_response *response, runtime_http_chunk *chunk,
                                spisor_refusal *refusal) {
    const runtime_scope_response *opened;
    uint8_t *bytes = NULL;
    size_t length = 0;
    spisor_status status;
    (void)context;
    if (!is_open(response) || !SPISOR_IS_EMPTY_COUNTED_ANSWER(chunk, CHUNK_SHAPE, chunk->length) ||
        chunk->bytes != NULL) {
        return spisor_refuse_shape(refusal, "http's read");
    }
    opened = response->storage;
    status = runtime_http_transfer_read(opened->transfer, &bytes, &length, refusal);
    if (status == SPISOR_OK) {
        chunk->bytes = bytes;
        chunk->length = length;
        chunk->storage = bytes;
        runtime_zero_beyond(chunk, sizeof *chunk);
    }
    return status;
}

/** Tells the route that chose the response's way that the plugin judged it limited by the address it came from. */
static spisor_status report_limited(const runtime_http_response *response, spisor_refusal *refusal) {
    const runtime_scope_response *opened;
    if (!is_open(response)) {
        return spisor_refuse_shape(refusal, "http's limited");
    }
    opened = response->storage;
    if (opened->way.route == NULL) {
        return SPISOR_NONE;
    }
    runtime_routes_hear(&opened->way, RUNTIME_ROUTE_LIMITED, 0);
    return SPISOR_OK;
}

static spisor_status open_cancel(void *context, runtime_http_cancel **cancel, spisor_refusal *refusal) {
    (void)context;
    if (cancel == NULL) {
        return spisor_refuse_shape(refusal, "http's open_cancel");
    }
    *cancel = runtime_http_cancel_create();
    return *cancel == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
}

static spisor_status cancel_request(void *context, runtime_http_cancel *cancel, spisor_refusal *refusal) {
    (void)context;
    if (cancel == NULL) {
        return spisor_refuse_as(refusal, SPISOR_MALFORMED, "http's cancel was called without a cancel",
                                "pass the cancel open_cancel answered");
    }
    runtime_http_cancel_stop(cancel);
    return SPISOR_OK;
}

static void release_cancel(void *context, runtime_http_cancel *cancel) {
    runtime_http_cancel_free(cancel);
    runtime_plugin_scope_drop_answer(context, cancel);
}

/** Reads only the response, which holds its scope, never the context, so a response released late is freed whole. */
static void release_response(void *context, runtime_http_response *response) {
    runtime_scope_response *opened;
    (void)context;
    if (!is_open(response)) {
        return;
    }
    opened = response->storage;
    unlist_response(&opened->scope->responses, opened);
    drop_response(opened);
    SPISOR_CLEAR_ANSWER(response, takes_all_headers(response) ? WHOLE_RESPONSE_SHAPE : RESPONSE_SHAPE);
}

static void release_chunk(void *context, runtime_http_chunk *chunk) {
    void *storage;
    if (chunk == NULL || !spisor_has_shape(chunk->size, CHUNK_SHAPE)) {
        return;
    }
    storage = chunk->storage;
    spisor_memory_release(storage);
    SPISOR_CLEAR_ANSWER(chunk, CHUNK_SHAPE);
    runtime_plugin_scope_drop_answer(context, storage);
}

static spisor_status entered_open_response(void *context, const runtime_http_request *request,
                                           runtime_http_response *response, spisor_refusal *refusal) {
    spisor_status status = runtime_plugin_scope_enter(context, refusal);
    if (status == SPISOR_OK) {
        void *before = runtime_refusal_storage(refusal);
        status = open_response(context, request, response, refusal);
        runtime_plugin_scope_hold_spisor_answers(context, NULL, before, refusal);
        runtime_plugin_scope_leave(context);
    }
    return status;
}

static spisor_status entered_read_chunk(void *context, const runtime_http_response *response,
                                        runtime_http_chunk *chunk, spisor_refusal *refusal) {
    spisor_status status = runtime_plugin_scope_enter(context, refusal);
    if (status == SPISOR_OK) {
        void *before = runtime_refusal_storage(refusal);
        status = read_chunk(context, response, chunk, refusal);
        runtime_plugin_scope_hold_spisor_answers(context, status == SPISOR_OK ? chunk->storage : NULL, before, refusal);
        runtime_plugin_scope_leave(context);
    }
    return status;
}

static spisor_status entered_report_limited(void *context, const runtime_http_response *response,
                                            spisor_refusal *refusal) {
    spisor_status status = runtime_plugin_scope_enter(context, refusal);
    if (status == SPISOR_OK) {
        void *before = runtime_refusal_storage(refusal);
        status = report_limited(response, refusal);
        runtime_plugin_scope_hold_spisor_answers(context, NULL, before, refusal);
        runtime_plugin_scope_leave(context);
    }
    return status;
}

static spisor_status entered_open_cancel(void *context, runtime_http_cancel **cancel, spisor_refusal *refusal) {
    spisor_status status = runtime_plugin_scope_enter(context, refusal);
    if (status == SPISOR_OK) {
        void *before = runtime_refusal_storage(refusal);
        status = open_cancel(context, cancel, refusal);
        void *opened = status == SPISOR_OK ? (void *)*cancel : NULL;
        runtime_plugin_scope_hold_spisor_answers(context, opened, before, refusal);
        runtime_plugin_scope_leave(context);
    }
    return status;
}

static spisor_status entered_cancel_request(void *context, runtime_http_cancel *cancel, spisor_refusal *refusal) {
    spisor_status status = runtime_plugin_scope_enter(context, refusal);
    if (status == SPISOR_OK) {
        void *before = runtime_refusal_storage(refusal);
        status = cancel_request(context, cancel, refusal);
        runtime_plugin_scope_hold_spisor_answers(context, NULL, before, refusal);
        runtime_plugin_scope_leave(context);
    }
    return status;
}

static spisor_status judge_clear(const char *url, uint32_t *in_clear, spisor_refusal *refusal) {
    if (url == NULL || in_clear == NULL) {
        return spisor_refuse_as(refusal, SPISOR_MALFORMED, "http's travels_in_clear was called without a url or an answer",
                                "pass the url, and where to put whether it travels in clear");
    }
    *in_clear = download_travels_in_clear(url) ? 1 : 0;
    return SPISOR_OK;
}

static spisor_status entered_travels_in_clear(void *context, const char *url, uint32_t *in_clear,
                                              spisor_refusal *refusal) {
    spisor_status status = runtime_plugin_scope_enter(context, refusal);
    if (status == SPISOR_OK) {
        void *before = runtime_refusal_storage(refusal);
        status = judge_clear(url, in_clear, refusal);
        runtime_plugin_scope_hold_spisor_answers(context, NULL, before, refusal);
        runtime_plugin_scope_leave(context);
    }
    return status;
}

static spisor_status judge_note(const char *url, const char **note, spisor_refusal *refusal) {
    if (url == NULL || note == NULL) {
        return spisor_refuse_as(refusal, SPISOR_MALFORMED, "http's clear_note was called without a url or an answer",
                                "pass the url, and where to put what the user is told");
    }
    *note = download_travels_in_clear(url) ? runtime_in_clear_note : NULL;
    return *note == NULL ? SPISOR_NONE : SPISOR_OK;
}

static spisor_status entered_clear_note(void *context, const char *url, const char **note, spisor_refusal *refusal) {
    spisor_status status = runtime_plugin_scope_enter(context, refusal);
    if (status == SPISOR_OK) {
        void *before = runtime_refusal_storage(refusal);
        status = judge_note(url, note, refusal);
        runtime_plugin_scope_hold_spisor_answers(context, NULL, before, refusal);
        runtime_plugin_scope_leave(context);
    }
    return status;
}

void runtime_scope_http_fill(runtime_plugin_scope *scope) {
    static const spisor_mutex unlocked = SPISOR_MUTEX_INIT;
    runtime_http *http = &scope->http;
    scope->responses.lock = unlocked;
    scope->responses.first = NULL;
    scope->responses.count = 0;
    scope->responses.ended = 0;
    http->size = (uint32_t)sizeof *http;
    http->context = scope;
    http->open = entered_open_response;
    http->read = entered_read_chunk;
    http->open_cancel = entered_open_cancel;
    http->cancel = entered_cancel_request;
    http->release_response = release_response;
    http->release_chunk = release_chunk;
    http->release_cancel = release_cancel;
    http->release_refusal = runtime_plugin_scope_release_spisor_refusal;
    http->limited = entered_report_limited;
    http->travels_in_clear = entered_travels_in_clear;
    http->clear_note = entered_clear_note;
    scope->services[0].id = RUNTIME_HTTP_SERVICE;
    scope->services[0].definition = http;
    scope->services[0].description = runtime_own_description(RUNTIME_HTTP_SERVICE);
    scope->service_count = 1;
}

/**
 * Ends every listed transfer under the lock, holding a reference to each, and waits for them only once the lock is
 * given back, so every transfer stops at once and no release waits behind another transfer's end.
 */
void runtime_scope_http_end(runtime_plugin_scope *scope) {
    runtime_scope_response *ending = NULL;
    if (scope == NULL) {
        return;
    }
    spisor_mutex_lock(&scope->responses.lock);
    scope->responses.ended = 1;
    for (runtime_scope_response *response = scope->responses.first; response != NULL; response = response->next) {
        runtime_atomic_increment(&response->references);
        runtime_http_transfer_end(response->transfer);
        response->ending_next = ending;
        ending = response;
    }
    spisor_mutex_unlock(&scope->responses.lock);
    while (ending != NULL) {
        runtime_scope_response *next = ending->ending_next;
        runtime_http_transfer_wait(ending->transfer);
        drop_response(ending);
        ending = next;
    }
}
