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

#define REQUEST_SHAPE SPISOR_SHAPE_THROUGH(runtime_http_request, empty_body_sent)
#define RESPONSE_SHAPE SPISOR_SHAPE_THROUGH(runtime_http_response, storage)
#define CHUNK_SHAPE SPISOR_SHAPE_THROUGH(runtime_http_chunk, storage)
#define REQUEST_HEADER "runtime/http.h's runtime_http_request"

#if defined(RUNTIME_SCOPE_TEST_HOOKS)
#include "scope_test_hooks.h"

typedef struct test_gate {
    spisor_mutex lock;
    runtime_condition let_go;
    int held;
} test_gate;

static test_gate endings = {SPISOR_MUTEX_INIT, RUNTIME_CONDITION_INIT, 0};
static test_gate redirects = {SPISOR_MUTEX_INIT, RUNTIME_CONDITION_INIT, 0};

static void set_held(test_gate *gate, int held) {
    spisor_mutex_lock(&gate->lock);
    gate->held = held;
    runtime_condition_wake_all(&gate->let_go);
    spisor_mutex_unlock(&gate->lock);
}

void runtime_scope_test_hold_ending_transfers(void) {
    set_held(&endings, 1);
}

void runtime_scope_test_let_ending_transfers_go(void) {
    set_held(&endings, 0);
}

void runtime_scope_test_hold_redirects(void) {
    set_held(&redirects, 1);
}

void runtime_scope_test_let_redirects_go(void) {
    set_held(&redirects, 0);
}

static void wait_while_held(test_gate *gate) {
    spisor_mutex_lock(&gate->lock);
    while (gate->held) {
        runtime_condition_wait(&gate->let_go, &gate->lock);
    }
    spisor_mutex_unlock(&gate->lock);
}

#define WAIT_WHILE_HELD(gate) wait_while_held(&(gate))
#else
#define WAIT_WHILE_HELD(gate) ((void)0)
#endif

/**
 * runtime/http.h's body, from the moment its `open` starts. It holds a reference to its scope, so it is freed whole
 * even when it is released after the scope, and it is listed in the scope before its transfer starts, so the scope's
 * release ends it even while its `open` still waits. `way` is the way a route chose for it, empty when none did;
 * `unrouted` is set for a request no route was asked for that names no proxy of its own.
 *
 * `references` counts the plugin's handle, the response its headers were answered in, each `read` inside it and the
 * transfer's thread, so whichever of them is last frees it and none waits for another. The thread's is dropped by
 * whoever joins it: the next transfer to be over, or the scope's release.
 */
struct runtime_http_body {
    runtime_http_transfer *transfer;
    runtime_route_way way;
    int unrouted;
    runtime_plugin_scope *scope;
    int released;
    int over;
    runtime_http_body *previous;
    runtime_http_body *next;
    volatile long references;
};

static void drop_body(runtime_http_body *body) {
    if (runtime_atomic_decrement(&body->references) > 0) {
        return;
    }
    runtime_http_transfer_free(body->transfer);
    runtime_route_way_free(&body->way);
    runtime_plugin_scope_release(body->scope);
    spisor_memory_release(body);
}

static spisor_status refuse_full(spisor_refusal *refusal) {
    char detail[160];
    snprintf(detail, sizeof detail, "the plugin already holds %d open bodies, the most one scope holds",
             RUNTIME_HTTP_OPEN_RESPONSES);
    return spisor_refuse_as(refusal, SPISOR_REFUSED, detail, "release a body it no longer reads, then open again");
}

static spisor_status refuse_released_scope(spisor_refusal *refusal) {
    return spisor_refuse_as(refusal, SPISOR_REFUSED, "the plugin's scope was released",
                            "send the request through a scope that is open");
}

/**
 * Waits, the lock held, while every place is taken and one is about to be free, until the body's transfer is cancelled
 * or its deadline passes.
 */
static void wait_for_place(runtime_scope_bodies *bodies, const runtime_http_body *body) {
    const double until = runtime_http_transfer_deadline(body->transfer);
    while (!bodies->ended && bodies->count >= RUNTIME_HTTP_OPEN_RESPONSES && bodies->ending > 0 &&
           runtime_http_transfer_check(body->transfer, NULL) == SPISOR_OK) {
        double left = until - runtime_clock_milliseconds();
        if (until < 0.0) {
            runtime_condition_wait(&bodies->changed, &bodies->lock);
        } else if (left > 0.0) {
            runtime_condition_wait_for(&bodies->changed, &bodies->lock, left);
        } else {
            return;
        }
    }
}

/**
 * Lists a body in one of the scope's places, its transfer counted as running, refusing when the scope was released or
 * every place is taken. A place whose body was released is waited for, since its transfer is about to be over.
 */
static spisor_status list_body(runtime_scope_bodies *bodies, runtime_http_body *body, spisor_refusal *refusal) {
    spisor_status status = SPISOR_OK;
    spisor_mutex_lock(&bodies->lock);
    wait_for_place(bodies, body);
    if (bodies->ended) {
        status = refuse_released_scope(refusal);
    } else if (bodies->count >= RUNTIME_HTTP_OPEN_RESPONSES) {
        status = runtime_http_transfer_check(body->transfer, refusal);
        status = status == SPISOR_OK ? refuse_full(refusal) : status;
    } else {
        body->next = bodies->first;
        if (bodies->first != NULL) {
            bodies->first->previous = body;
        }
        bodies->first = body;
        bodies->count++;
        bodies->running++;
    }
    spisor_mutex_unlock(&bodies->lock);
    return status;
}

/** Unlists a body that was released and whose transfer is over, giving its place back; the lock is held. */
static void give_back_place(runtime_scope_bodies *bodies, runtime_http_body *body) {
    if (body->previous != NULL) {
        body->previous->next = body->next;
    } else {
        bodies->first = body->next;
    }
    if (body->next != NULL) {
        body->next->previous = body->previous;
    }
    bodies->count--;
}

static void note_released(runtime_scope_bodies *bodies, runtime_http_body *body) {
    spisor_mutex_lock(&bodies->lock);
    body->released = 1;
    if (body->over) {
        give_back_place(bodies, body);
    } else {
        bodies->ending++;
    }
    spisor_mutex_unlock(&bodies->lock);
}

/** Notes that a body's transfer is over; the lock is held. */
static void note_over(runtime_scope_bodies *bodies, runtime_http_body *body) {
    body->over = 1;
    bodies->running--;
    if (body->released) {
        bodies->ending--;
        give_back_place(bodies, body);
    }
    runtime_condition_wake_all(&bodies->changed);
}

/** Joins the thread of a body whose transfer said it is over, and drops the reference it held. */
static void join_body(runtime_http_body *body) {
    if (body != NULL) {
        runtime_http_transfer_join(body->transfer);
        drop_body(body);
    }
}

/**
 * The transfer's last act on its thread. A thread cannot join itself, so it leaves itself to the next one to be over
 * and joins the one before it, which has nothing left to do.
 */
static void hear_finished(void *context) {
    runtime_http_body *body = context;
    runtime_scope_bodies *bodies = &body->scope->bodies;
    runtime_http_body *before;
    WAIT_WHILE_HELD(endings);
    spisor_mutex_lock(&bodies->lock);
    before = bodies->finished;
    bodies->finished = body;
    note_over(bodies, body);
    spisor_mutex_unlock(&bodies->lock);
    join_body(before);
}

/** Wakes an open waiting for a place, which its cancel ends. */
static void hear_cancelled(void *context) {
    const runtime_http_body *body = context;
    runtime_scope_bodies *bodies = &body->scope->bodies;
    spisor_mutex_lock(&bodies->lock);
    runtime_condition_wake_all(&bodies->changed);
    spisor_mutex_unlock(&bodies->lock);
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
    if (request->redirects_answered > 1) {
        return "redirects_answered";
    }
    if (request->empty_body_sent > 1) {
        return "empty_body_sent";
    }
    return request->limited > 1 ? "limited" : NULL;
}

static int is_empty_response(const runtime_http_response *response) {
    return SPISOR_IS_EMPTY_COUNTED_ANSWER(response, RESPONSE_SHAPE, response->header_count) &&
           response->headers == NULL && response->all_headers == NULL && response->all_header_count == 0 &&
           response->body == NULL;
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
    const runtime_http_body *body = context;
    int allowed = 0;
    WAIT_WHILE_HELD(redirects);
    if (runtime_http_may_reach(body->scope, url, &allowed) != SPISOR_OK || !allowed) {
        return RUNTIME_HTTP_HOP_NOT_NAMED;
    }
    int passes_route = body->unrouted && runtime_routes_carry(url) && runtime_routes_apply(body->scope);
    return passes_route ? RUNTIME_HTTP_HOP_PAST_ROUTE : RUNTIME_HTTP_HOP_FOLLOWED;
}

/** A body holding `transfer` and a reference to `scope`, or NULL with the transfer freed when memory ran out. */
static runtime_http_body *new_body(runtime_plugin_scope *scope, runtime_http_transfer *transfer) {
    runtime_http_body *body = spisor_memory_allocate_zeroed(1, sizeof *body);
    if (body == NULL) {
        runtime_http_transfer_free(transfer);
        return NULL;
    }
    body->transfer = transfer;
    body->scope = scope;
    body->references = 1;
    runtime_plugin_scope_hold(scope);
    return body;
}

/** Lets go of a listed body: its transfer is asked to stop and nothing waits for it. */
static void let_go_of(runtime_http_body *body) {
    runtime_http_transfer_let_go(body->transfer);
    note_released(&body->scope->bodies, body);
    drop_body(body);
}

static spisor_status start_listed(runtime_http_body *body, spisor_refusal *refusal) {
    int started = 0;
    spisor_status status;
    runtime_atomic_increment(&body->references);
    status = runtime_http_transfer_start(body->transfer, &started, refusal);
    if (!started) {
        spisor_mutex_lock(&body->scope->bodies.lock);
        note_over(&body->scope->bodies, body);
        spisor_mutex_unlock(&body->scope->bodies.lock);
        drop_body(body);
    }
    return status;
}

/** Lists a body its request's cancel serves already, so the wait for a place can be cancelled. */
static spisor_status take_place(runtime_http_body *body, spisor_refusal *refusal) {
    const runtime_http_listener listener = {judge_hop, hear_finished, hear_cancelled, body};
    spisor_status status = runtime_http_transfer_listen(body->transfer, &listener, refusal);
    if (status == SPISOR_OK) {
        status = list_body(&body->scope->bodies, body, refusal);
    }
    if (status != SPISOR_OK) {
        runtime_http_transfer_let_go(body->transfer);
    }
    return status;
}

/**
 * Starts a prepared transfer the access check passed, in one of the scope's places, into `*opened`, setting `*failed`
 * when it failed on the network before its head. The body holds the scope and is listed before the transfer starts,
 * since the start waits on the network and the scope may be released meanwhile; the release then ends the transfer and
 * this open answers REFUSED.
 */
static spisor_status start_in_scope(runtime_plugin_scope *scope, runtime_http_transfer *transfer, int unrouted,
                                    runtime_http_body **opened, int *failed, spisor_refusal *refusal) {
    runtime_http_body *body = new_body(scope, transfer);
    spisor_status status;
    if (body == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    body->unrouted = unrouted;
    status = take_place(body, refusal);
    if (status != SPISOR_OK) {
        drop_body(body);
        return status;
    }
    status = start_listed(body, refusal);
    if (status != SPISOR_OK) {
        *failed = runtime_http_transfer_failed(transfer);
        let_go_of(body);
        return status;
    }
    *opened = body;
    return SPISOR_OK;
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
 * way to the body, which keeps it for `limited`.
 */
static spisor_status start_routed(runtime_plugin_scope *scope, runtime_http_transfer *transfer, runtime_route_way *way,
                                  runtime_http_body **opened, spisor_refusal *refusal) {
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

/** Answers the head of an open body, whose headers the response holds a reference of its own for. */
static void fill_response(runtime_http_response *response, runtime_http_body *opened) {
    runtime_atomic_increment(&opened->references);
    response->status = runtime_http_transfer_status(opened->transfer);
    response->headers = runtime_http_transfer_headers(opened->transfer, &response->header_count);
    response->all_headers = runtime_http_transfer_all_headers(opened->transfer, &response->all_header_count);
    response->body = opened;
    response->storage = opened;
    runtime_zero_beyond(response, sizeof *response);
}

/** The request is copied first and the copy checked and sent, so nothing the caller changes meanwhile is read. */
static spisor_status open_response(void *context, const runtime_http_request *request,
                                   runtime_http_response *response, spisor_refusal *refusal) {
    runtime_plugin_scope *scope = context;
    runtime_http_transfer *transfer = NULL;
    runtime_http_body *opened = NULL;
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

/** The body is held while the read is inside it, so a release meanwhile ends the read and frees nothing under it. */
static spisor_status read_chunk(runtime_http_body *body, runtime_http_chunk *chunk, spisor_refusal *refusal) {
    uint8_t *bytes = NULL;
    size_t length = 0;
    spisor_status status;
    if (body == NULL || !SPISOR_IS_EMPTY_COUNTED_ANSWER(chunk, CHUNK_SHAPE, chunk->length) || chunk->bytes != NULL) {
        return spisor_refuse_shape(refusal, "http's read");
    }
    runtime_atomic_increment(&body->references);
    status = runtime_http_transfer_read(body->transfer, &bytes, &length, refusal);
    drop_body(body);
    if (status == SPISOR_OK) {
        chunk->bytes = bytes;
        chunk->length = length;
        chunk->storage = bytes;
        runtime_zero_beyond(chunk, sizeof *chunk);
    }
    return status;
}

/** Tells the route that chose the body's way that the plugin judged it limited by the address it came from. */
static spisor_status report_limited(const runtime_http_body *body, spisor_refusal *refusal) {
    if (body == NULL) {
        return spisor_refuse_shape(refusal, "http's limited");
    }
    if (body->way.route == NULL) {
        return SPISOR_NONE;
    }
    runtime_routes_hear(&body->way, RUNTIME_ROUTE_LIMITED, 0);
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

/** Reads only the response, which holds its scope, never the context, so one released late is freed whole. */
static void release_response(void *context, runtime_http_response *response) {
    (void)context;
    if (response == NULL || !spisor_has_shape(response->size, RESPONSE_SHAPE) || response->storage == NULL) {
        return;
    }
    drop_body(response->storage);
    SPISOR_CLEAR_ANSWER(response, RESPONSE_SHAPE);
}

/** Reads only the body, as release_response does the response. */
static void release_body(void *context, runtime_http_body *body) {
    (void)context;
    if (body != NULL) {
        let_go_of(body);
    }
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

static spisor_status entered_read_chunk(void *context, runtime_http_body *body, runtime_http_chunk *chunk,
                                        spisor_refusal *refusal) {
    spisor_status status = runtime_plugin_scope_enter(context, refusal);
    if (status == SPISOR_OK) {
        void *before = runtime_refusal_storage(refusal);
        status = read_chunk(body, chunk, refusal);
        runtime_plugin_scope_hold_spisor_answers(context, status == SPISOR_OK ? chunk->storage : NULL, before, refusal);
        runtime_plugin_scope_leave(context);
    }
    return status;
}

static spisor_status entered_report_limited(void *context, runtime_http_body *body, spisor_refusal *refusal) {
    spisor_status status = runtime_plugin_scope_enter(context, refusal);
    if (status == SPISOR_OK) {
        void *before = runtime_refusal_storage(refusal);
        status = report_limited(body, refusal);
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
    scope->bodies.lock = unlocked;
    http->size = (uint32_t)sizeof *http;
    http->context = scope;
    http->open = entered_open_response;
    http->read = entered_read_chunk;
    http->open_cancel = entered_open_cancel;
    http->cancel = entered_cancel_request;
    http->release_response = release_response;
    http->release_body = release_body;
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
 * Ends every listed transfer under the lock, so all stop at once, and waits until the last of them is over, which
 * leaves one thread to join.
 */
void runtime_scope_http_end(runtime_plugin_scope *scope) {
    runtime_http_body *last;
    if (scope == NULL) {
        return;
    }
    spisor_mutex_lock(&scope->bodies.lock);
    scope->bodies.ended = 1;
    runtime_condition_wake_all(&scope->bodies.changed);
    for (runtime_http_body *body = scope->bodies.first; body != NULL; body = body->next) {
        runtime_http_transfer_end(body->transfer);
    }
    while (scope->bodies.running > 0) {
        runtime_condition_wait(&scope->bodies.changed, &scope->bodies.lock);
    }
    last = scope->bodies.finished;
    scope->bodies.finished = NULL;
    spisor_mutex_unlock(&scope->bodies.lock);
    join_body(last);
}
