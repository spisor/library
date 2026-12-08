#include <string.h>

#include "allocation.h"
#include "definition_support.h"
#include "http_access.h"
#include "http_transfer.h"
#include "plugin_scope.h"
#include "spisor/definition.h"
#include "standard_refusal.h"

#define REQUEST_SHAPE SPISOR_SHAPE_THROUGH(runtime_http_request, proxy_password)
#define RESPONSE_SHAPE SPISOR_SHAPE_THROUGH(runtime_http_response, storage)
#define CHUNK_SHAPE SPISOR_SHAPE_THROUGH(runtime_http_chunk, storage)
#define REQUEST_HEADER "runtime/http.h's runtime_http_request"

/** One open response, listed in its scope so the scope's release ends every response still open. */
struct runtime_scope_response {
    runtime_http_transfer *transfer;
    struct runtime_scope_response *previous;
    struct runtime_scope_response *next;
};

static void list_response(runtime_scope_responses *responses, runtime_scope_response *response) {
    runtime_mutex_lock(&responses->lock);
    response->next = responses->first;
    if (responses->first != NULL) {
        responses->first->previous = response;
    }
    responses->first = response;
    runtime_mutex_unlock(&responses->lock);
}

static void unlist_response(runtime_scope_responses *responses, runtime_scope_response *response) {
    runtime_mutex_lock(&responses->lock);
    if (response->previous != NULL) {
        response->previous->next = response->next;
    } else {
        responses->first = response->next;
    }
    if (response->next != NULL) {
        response->next->previous = response->previous;
    }
    runtime_mutex_unlock(&responses->lock);
}

static void free_response(runtime_scope_response *response) {
    runtime_http_transfer_free(response->transfer);
    spisor_memory_release(response);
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
    return request->limited > 1 ? "limited" : NULL;
}

static spisor_status check_request(const runtime_http_request *request, runtime_http_response *response,
                                   spisor_refusal *refusal) {
    const char *member;
    if (request == NULL || !spisor_has_shape(request->size, REQUEST_SHAPE) ||
        !SPISOR_IS_EMPTY_COUNTED_ANSWER(response, RESPONSE_SHAPE, response->header_count) ||
        response->headers != NULL) {
        return spisor_refuse_shape(refusal, "http's open");
    }
    member = unusable_member(request);
    return member == NULL ? SPISOR_OK : runtime_refuse_member(refusal, member, REQUEST_HEADER);
}

static spisor_status open_response(void *context, const runtime_http_request *request,
                                   runtime_http_response *response, spisor_refusal *refusal) {
    runtime_plugin_scope *scope = context;
    runtime_scope_response *opened = NULL;
    spisor_status status = check_request(request, response, refusal);
    if (status == SPISOR_OK) {
        status = runtime_http_check_access(scope, request->url, request->proxy, refusal);
    }
    if (status == SPISOR_OK) {
        opened = spisor_memory_allocate_zeroed(1, sizeof *opened);
        status = opened == NULL ? SPISOR_OUT_OF_MEMORY
                                : runtime_http_transfer_open(request, &opened->transfer, refusal);
    }
    if (status != SPISOR_OK) {
        spisor_memory_release(opened);
        return status;
    }
    list_response(&scope->responses, opened);
    response->status = runtime_http_transfer_status(opened->transfer);
    response->headers = runtime_http_transfer_headers(opened->transfer, &response->header_count);
    response->storage = opened;
    runtime_zero_beyond(response, sizeof *response);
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
    (void)context;
    runtime_http_cancel_free(cancel);
}

static void release_response(void *context, runtime_http_response *response) {
    runtime_plugin_scope *scope = context;
    if (!is_open(response)) {
        return;
    }
    unlist_response(&scope->responses, response->storage);
    free_response(response->storage);
    SPISOR_CLEAR_ANSWER(response, RESPONSE_SHAPE);
}

static void release_chunk(void *context, runtime_http_chunk *chunk) {
    (void)context;
    if (chunk == NULL || !spisor_has_shape(chunk->size, CHUNK_SHAPE)) {
        return;
    }
    spisor_memory_release(chunk->storage);
    SPISOR_CLEAR_ANSWER(chunk, CHUNK_SHAPE);
}

void runtime_scope_http_fill(runtime_plugin_scope *scope) {
    static const runtime_mutex unlocked = RUNTIME_MUTEX_INIT;
    runtime_http *http = &scope->http;
    scope->responses.lock = unlocked;
    scope->responses.first = NULL;
    http->size = (uint32_t)sizeof *http;
    http->context = scope;
    http->open = open_response;
    http->read = read_chunk;
    http->open_cancel = open_cancel;
    http->cancel = cancel_request;
    http->release_response = release_response;
    http->release_chunk = release_chunk;
    http->release_cancel = release_cancel;
    http->release_refusal = spisor_release_refusal;
    scope->service.id = RUNTIME_HTTP_SERVICE;
    scope->service.definition = http;
    scope->service.description = runtime_http_description();
}

void runtime_scope_http_end(runtime_plugin_scope *scope) {
    runtime_scope_response *response;
    if (scope == NULL) {
        return;
    }
    runtime_mutex_lock(&scope->responses.lock);
    response = scope->responses.first;
    scope->responses.first = NULL;
    runtime_mutex_unlock(&scope->responses.lock);
    while (response != NULL) {
        runtime_scope_response *next = response->next;
        free_response(response);
        response = next;
    }
}
