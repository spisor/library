#include "http_transfer.h"

#include <string.h>

#include <stdio.h>

#include "allocation.h"
#include "download/fetch.h"
#include "download/origin.h"
#include "http_fault.h"
#include "spisor/definition.h"
#include "thread.h"

#define CANCELLED_DETAIL "the request was cancelled before its response was read whole"
#define CANCELLED_FIX "send the request again to read its body"
#define SCOPE_ENDED_DETAIL "the plugin's scope was released, which ended the transfer from %s"
#define SCOPE_ENDED_FIX "send the request again through a scope that is open"
#define DEADLINE_DETAIL "the transfer from %s passed its deadline"
#define IDLE_DETAIL "the transfer from %s waited past its idle limit"
#define LIMITS_FIX "read the body sooner, or give the request a later deadline or a longer idle limit"
#define HOP_DETAIL "%s redirected to %s, an origin the plugin's access does not name"
#define ROUTE_HOP_DETAIL                                                                                           \
    "%s redirected to %s, which would leave past the route every other request takes: one to this machine is never " \
    "handed to it"
#define ROUTE_HOP_FIX "request that origin directly, so the route is asked"
#define HOP_FIX "declare that origin in plugin.json's access, or request it directly"
#define REFUSED_DETAIL "no answer was taken from %s: it was not reached, or answered what HTTP does not allow"
#define HEAD_TOO_LARGE_DETAIL "%s answered with more than 64 KiB of headers, the most an answer may have"
#define HEAD_TOO_LARGE_FIX "ask the server's operator to send fewer or shorter headers"
#define OPEN_FILES_DETAIL "this process may open no more files, its limit is %llu, so %s was not reached"
#define OPEN_FILES_FIX "release the bodies no longer read, or raise the limit, as with ulimit -n"
#define UNRESOLVED_DETAIL "the host of %s did not resolve"
#define SHORT_DETAIL "the answer from %s ended short of its declared length"
#define CONNECT_DETAIL "no connection to %s was made in time"
#define TOO_LARGE_DETAIL "the answer from %s is larger than the request's byte limit"
#define TOO_LARGE_FIX "raise the request's byte limit, or ask for less"
#define FAILED_DETAIL "the transfer from %s failed before the whole answer arrived"
#define REFUSAL_TEXT_SIZE 1024

/** Which of the request's limits ended a wait for a chunk to be taken. */
typedef enum transfer_limit {
    LIMIT_NONE,
    LIMIT_DEADLINE,
    LIMIT_IDLE
} transfer_limit;

/** The request's texts and bytes, copied so the transfer outlives the call that opened it. */
typedef struct owned_request {
    char *url;
    char *method;
    uint8_t *body;
    size_t body_length;
    char *content_type;
    char **header_lines;
    size_t header_line_count;
    char **secret_header_lines;
    size_t secret_header_line_count;
    char **response_header_names;
    size_t response_header_name_count;
    char *proxy;
    char *proxy_user;
    char *proxy_password;
} owned_request;

/** How the transfer ended, as intisy/download settled it; its texts are not kept, since they may name the url. */
typedef struct transfer_end {
    int ended;
    download_outcome outcome;
    download_cut cut;
    int host_unresolved;
    int head_too_large;
    uint64_t open_file_limit;
    runtime_http_fault fault;
} transfer_end;

/** A redirect the reachable check refused, why, and the origin it led to. */
typedef struct refused_hop {
    runtime_http_hop refused;
    char origin[DOWNLOAD_ORIGIN_TEXT_SIZE];
} refused_hop;

/** The one chunk the transfer holds until a read takes it. */
typedef struct held_chunk {
    uint8_t *bytes;
    size_t length;
    int held;
} held_chunk;

/** Every header the response sent, whose names and values it owns, with room for `capacity`. */
typedef struct header_list {
    runtime_http_header *headers;
    size_t count;
    size_t capacity;
} header_list;

/** runtime/http.h's cancel: whether it was cancelled, and the one transfer it serves, which its lock guards. */
struct runtime_http_cancel {
    spisor_mutex lock;
    int cancelled;
    runtime_http_transfer *serving;
};

struct runtime_http_transfer {
    spisor_mutex lock;
    runtime_condition changed;
    runtime_thread thread;
    int thread_started;
    download_cancel *token;
    runtime_http_cancel *requested_cancel;
    runtime_http_cancel *cancel;
    owned_request owned;
    download_request request;
    runtime_http_listener listener;
    double deadline_at;
    int head_arrived;
    int64_t status;
    runtime_http_header *headers;
    size_t header_count;
    header_list sent;
    held_chunk chunk;
    transfer_end end;
    refused_hop hop;
    transfer_limit expired;
    int out_of_memory;
    int cancelled;
    int ended_by_scope;
};

static char *copy_text(const char *text) {
    return text == NULL ? NULL : spisor_memory_duplicate_text(text);
}

static int copied(const char *source, const char *copy) {
    return source == NULL || copy != NULL;
}

static void free_texts(char **texts, size_t count, int secret) {
    if (texts == NULL) {
        return;
    }
    for (size_t index = 0; index < count; index++) {
        if (secret && texts[index] != NULL) {
            spisor_overwrite(texts[index], strlen(texts[index]));
        }
        spisor_memory_release(texts[index]);
    }
    spisor_memory_release(texts);
}

/** `count` texts copied into a NULL-terminated array, as intisy/download reads one; NULL when memory ran out. */
static char **copy_texts(const char *const *texts, size_t count) {
    char **copies = spisor_memory_allocate_zeroed(count + 1, sizeof *copies);
    for (size_t index = 0; copies != NULL && index < count; index++) {
        copies[index] = spisor_memory_duplicate_text(texts[index]);
        if (copies[index] == NULL) {
            free_texts(copies, index, 0);
            copies = NULL;
        }
    }
    return copies;
}

static void free_secret_text(char *text) {
    if (text != NULL) {
        spisor_overwrite(text, strlen(text));
    }
    spisor_memory_release(text);
}

/** Frees what may hold a secret: the body, the secret lines and the proxy's password. */
static void free_owned_secrets(owned_request *owned) {
    if (owned->body != NULL) {
        spisor_overwrite(owned->body, owned->body_length);
    }
    spisor_memory_release(owned->body);
    free_texts(owned->secret_header_lines, owned->secret_header_line_count, 1);
    free_secret_text(owned->proxy_password);
    owned->body = NULL;
    owned->secret_header_lines = NULL;
    owned->proxy_password = NULL;
}

static void free_owned(owned_request *owned) {
    free_owned_secrets(owned);
    spisor_memory_release(owned->url);
    spisor_memory_release(owned->method);
    spisor_memory_release(owned->content_type);
    free_texts(owned->header_lines, owned->header_line_count, 0);
    free_texts(owned->response_header_names, owned->response_header_name_count, 0);
    spisor_memory_release(owned->proxy);
    spisor_memory_release(owned->proxy_user);
    memset(owned, 0, sizeof *owned);
}

static int copy_body(const runtime_http_request *request, owned_request *owned) {
    if (request->body_length == 0 && !request->empty_body_sent) {
        return 1;
    }
    owned->body = spisor_memory_allocate(request->body_length == 0 ? 1 : request->body_length);
    if (owned->body == NULL) {
        return 0;
    }
    if (request->body_length > 0) {
        memcpy(owned->body, request->body, request->body_length);
    }
    owned->body_length = request->body_length;
    return 1;
}

static int copy_lists(const runtime_http_request *request, owned_request *owned) {
    owned->header_lines = copy_texts(request->header_lines, request->header_line_count);
    owned->header_line_count = request->header_line_count;
    owned->secret_header_lines = copy_texts(request->secret_header_lines, request->secret_header_line_count);
    owned->secret_header_line_count = request->secret_header_line_count;
    owned->response_header_names = copy_texts(request->response_header_names, request->response_header_name_count);
    owned->response_header_name_count = request->response_header_name_count;
    return owned->header_lines != NULL && owned->secret_header_lines != NULL && owned->response_header_names != NULL;
}

static int copy_request(const runtime_http_request *request, owned_request *owned) {
    owned->url = copy_text(request->url);
    owned->method = copy_text(request->method);
    owned->content_type = copy_text(request->content_type);
    owned->proxy = copy_text(request->proxy);
    owned->proxy_user = copy_text(request->proxy_user);
    owned->proxy_password = copy_text(request->proxy_password);
    return copied(request->url, owned->url) && copied(request->method, owned->method) &&
           copied(request->content_type, owned->content_type) && copied(request->proxy, owned->proxy) &&
           copied(request->proxy_user, owned->proxy_user) &&
           copied(request->proxy_password, owned->proxy_password) && copy_body(request, owned) &&
           copy_lists(request, owned);
}

/** intisy/download's hop check: a redirect is followed only where the transfer's reachable check allows. */
static int check_hop(void *context, const char *url) {
    runtime_http_transfer *transfer = context;
    runtime_http_hop said = transfer->listener.reachable(transfer->listener.context, url);
    if (said == RUNTIME_HTTP_HOP_FOLLOWED) {
        return 1;
    }
    spisor_mutex_lock(&transfer->lock);
    transfer->hop.refused = said;
    if (!download_origin_text(url, transfer->hop.origin, sizeof transfer->hop.origin)) {
        snprintf(transfer->hop.origin, sizeof transfer->hop.origin, "a url whose origin cannot be read");
    }
    spisor_mutex_unlock(&transfer->lock);
    return 0;
}

/**
 * @implNote `user_listed` is always said: the access check, of the url and of every redirect, lets through one in clear
 * to the private network from what the user set alone.
 */
static void fill_download_request(const runtime_http_request *request, runtime_http_transfer *transfer) {
    download_request *sent = &transfer->request;
    const owned_request *owned = &transfer->owned;
    memset(sent, 0, sizeof *sent);
    sent->size = (uint32_t)sizeof *sent;
    sent->url = owned->url;
    sent->method = owned->method;
    sent->body = owned->body;
    sent->body_length = owned->body_length;
    sent->content_type = owned->content_type;
    sent->header_lines = (const char *const *)owned->header_lines;
    sent->deadline_milliseconds = request->deadline_milliseconds;
    sent->idle_milliseconds = request->idle_milliseconds;
    sent->connect_milliseconds = request->connect_milliseconds;
    sent->limited = (int)request->limited;
    sent->byte_limit = request->byte_limit;
    sent->response_header_names = (const char *const *)owned->response_header_names;
    sent->proxy = owned->proxy;
    sent->proxy_user = owned->proxy_user;
    sent->proxy_password = owned->proxy_password;
    sent->cancel = transfer->token;
    sent->secret_header_lines = (const char *const *)owned->secret_header_lines;
    sent->hop_check = check_hop;
    sent->hop_context = transfer;
    sent->user_listed = 1;
    sent->redirects_answered = request->redirects_answered;
}

static runtime_http_transfer *new_transfer(const runtime_http_request *request) {
    static const spisor_mutex unlocked = SPISOR_MUTEX_INIT;
    runtime_http_transfer *transfer = spisor_memory_allocate_zeroed(1, sizeof *transfer);
    if (transfer == NULL) {
        return NULL;
    }
    transfer->lock = unlocked;
    runtime_condition_init(&transfer->changed);
    transfer->token = download_cancel_create();
    transfer->header_count = request->response_header_name_count;
    transfer->headers = spisor_memory_allocate_zeroed(transfer->header_count + 1, sizeof *transfer->headers);
    if (transfer->token == NULL || transfer->headers == NULL || !copy_request(request, &transfer->owned)) {
        runtime_http_transfer_free(transfer);
        return NULL;
    }
    for (size_t index = 0; index < transfer->header_count; index++) {
        transfer->headers[index].name = transfer->owned.response_header_names[index];
    }
    transfer->requested_cancel = request->cancel;
    fill_download_request(request, transfer);
    return transfer;
}

static void free_values(runtime_http_transfer *transfer) {
    for (size_t index = 0; transfer->headers != NULL && index < transfer->header_count; index++) {
        spisor_memory_release((void *)transfer->headers[index].value);
        transfer->headers[index].value = NULL;
    }
}

static int copy_values(runtime_http_transfer *transfer, const char *const *values, size_t count) {
    for (size_t index = 0; index < transfer->header_count && index < count; index++) {
        if (values[index] == NULL) {
            continue;
        }
        transfer->headers[index].value = spisor_memory_duplicate_text(values[index]);
        if (transfer->headers[index].value == NULL) {
            free_values(transfer);
            return 0;
        }
    }
    return 1;
}

static void free_sent(header_list *sent) {
    for (size_t index = 0; index < sent->count; index++) {
        spisor_memory_release((void *)sent->headers[index].name);
        free_secret_text((char *)sent->headers[index].value);
    }
    spisor_memory_release(sent->headers);
    memset(sent, 0, sizeof *sent);
}

static int make_room(header_list *sent) {
    size_t capacity = sent->capacity == 0 ? 16 : sent->capacity * 2;
    runtime_http_header *grown;
    if (sent->count < sent->capacity) {
        return 1;
    }
    grown = spisor_memory_reallocate(sent->headers, capacity * sizeof *grown);
    if (grown == NULL) {
        return 0;
    }
    sent->headers = grown;
    sent->capacity = capacity;
    return 1;
}

static int keep_header(header_list *sent, const char *name, const char *value) {
    runtime_http_header kept;
    if (!make_room(sent)) {
        return 0;
    }
    kept.name = spisor_memory_duplicate_text(name);
    kept.value = spisor_memory_duplicate_text(value);
    if (kept.name == NULL || kept.value == NULL) {
        spisor_memory_release((void *)kept.name);
        free_secret_text((char *)kept.value);
        return 0;
    }
    sent->headers[sent->count++] = kept;
    return 1;
}

static download_verdict hear_header(void *context, const char *name, const char *value) {
    runtime_http_transfer *transfer = context;
    if (keep_header(&transfer->sent, name, value)) {
        return DOWNLOAD_CONTINUE;
    }
    spisor_mutex_lock(&transfer->lock);
    transfer->out_of_memory = 1;
    runtime_condition_wake_all(&transfer->changed);
    spisor_mutex_unlock(&transfer->lock);
    return DOWNLOAD_STOP;
}

static download_verdict hear_head(void *context, long status, const char *const *values, size_t count) {
    runtime_http_transfer *transfer = context;
    int stored = copy_values(transfer, values, count);
    spisor_mutex_lock(&transfer->lock);
    if (stored) {
        transfer->status = status;
        transfer->head_arrived = 1;
    } else {
        transfer->out_of_memory = 1;
    }
    runtime_condition_wake_all(&transfer->changed);
    spisor_mutex_unlock(&transfer->lock);
    return stored ? DOWNLOAD_CONTINUE : DOWNLOAD_STOP;
}

static int is_stopping(const runtime_http_transfer *transfer) {
    return transfer->cancelled || transfer->expired != LIMIT_NONE;
}

/**
 * When a wait for the held chunk to be taken must end, on runtime_clock_milliseconds, or below 0 for never, and which
 * limit ends it: the deadline counts from the listening on, the idle limit from the chunk's arrival.
 */
static double hand_over_until(const runtime_http_transfer *transfer, transfer_limit *limit) {
    double until = -1.0;
    *limit = LIMIT_NONE;
    if (transfer->request.deadline_milliseconds > 0) {
        until = transfer->deadline_at;
        *limit = LIMIT_DEADLINE;
    }
    if (transfer->request.idle_milliseconds > 0) {
        double idle_until = runtime_clock_milliseconds() + transfer->request.idle_milliseconds;
        if (until < 0.0 || idle_until < until) {
            until = idle_until;
            *limit = LIMIT_IDLE;
        }
    }
    return until;
}

/** Ends the transfer at a limit, dropping the chunk no read took; the transfer's lock is held. */
static void expire(runtime_http_transfer *transfer, transfer_limit limit) {
    transfer->expired = limit;
    spisor_memory_release(transfer->chunk.bytes);
    transfer->chunk.bytes = NULL;
    transfer->chunk.length = 0;
    transfer->chunk.held = 0;
    runtime_condition_wake_all(&transfer->changed);
}

/** Waits, the lock held, until the held chunk was taken, the transfer stops, or a limit passes. */
static void wait_until_taken(runtime_http_transfer *transfer) {
    transfer_limit limit;
    double until = hand_over_until(transfer, &limit);
    while (transfer->chunk.held && !is_stopping(transfer)) {
        double left = until - runtime_clock_milliseconds();
        if (until < 0.0) {
            runtime_condition_wait(&transfer->changed, &transfer->lock);
        } else if (left <= 0.0) {
            expire(transfer, limit);
        } else {
            runtime_condition_wait_for(&transfer->changed, &transfer->lock, left);
        }
    }
}

/** Hands one chunk over and waits until a read took it, so no second chunk is ever held beside it. */
static download_verdict hand_over(void *context, const uint8_t *bytes, size_t length) {
    runtime_http_transfer *transfer = context;
    uint8_t *copy = length == 0 ? NULL : spisor_memory_allocate(length);
    download_verdict verdict = DOWNLOAD_CONTINUE;
    if (length == 0) {
        return DOWNLOAD_CONTINUE;
    }
    if (copy != NULL) {
        memcpy(copy, bytes, length);
    }
    spisor_mutex_lock(&transfer->lock);
    if (copy == NULL) {
        transfer->out_of_memory = 1;
        verdict = DOWNLOAD_STOP;
    } else if (is_stopping(transfer)) {
        verdict = DOWNLOAD_STOP;
    } else {
        transfer->chunk.bytes = copy;
        transfer->chunk.length = length;
        transfer->chunk.held = 1;
        copy = NULL;
    }
    runtime_condition_wake_all(&transfer->changed);
    wait_until_taken(transfer);
    if (is_stopping(transfer)) {
        verdict = DOWNLOAD_STOP;
    }
    spisor_mutex_unlock(&transfer->lock);
    spisor_memory_release(copy);
    return verdict;
}

static void settle(void *context, const download_answer *answer) {
    runtime_http_transfer *transfer = context;
    spisor_mutex_lock(&transfer->lock);
    transfer->end.ended = 1;
    transfer->end.outcome = answer->outcome;
    transfer->end.cut = answer->cut;
    transfer->end.host_unresolved = answer->host_unresolved;
    transfer->end.head_too_large = answer->head_too_large != 0;
    transfer->end.open_file_limit = answer->open_file_limit;
    runtime_http_fault_keep(&transfer->end.fault, answer);
    runtime_condition_wake_all(&transfer->changed);
    spisor_mutex_unlock(&transfer->lock);
}

static void run_transfer(void *argument) {
    runtime_http_transfer *transfer = argument;
    download_stream stream;
    download_answer answer;
    memset(&stream, 0, sizeof stream);
    memset(&answer, 0, sizeof answer);
    stream.size = (uint32_t)sizeof stream;
    stream.context = transfer;
    stream.head = hear_head;
    stream.bytes = hand_over;
    stream.end = settle;
    stream.header = hear_header;
    answer.size = (uint32_t)sizeof answer;
    download_fetch_streamed(&transfer->request, &stream, &answer);
    download_answer_release(&answer);
    free_owned_secrets(&transfer->owned);
    spisor_mutex_lock(&transfer->lock);
    transfer->end.ended = 1;
    runtime_condition_wake_all(&transfer->changed);
    spisor_mutex_unlock(&transfer->lock);
    transfer->listener.finished(transfer->listener.context);
}

static void name_origin(const runtime_http_transfer *transfer, char *origin, size_t size) {
    if (!download_origin_text(transfer->owned.url, origin, size)) {
        snprintf(origin, size, "a url whose origin cannot be read");
    }
}

/** Refuses with `format`, whose one `%s` is the url's origin. */
static spisor_status refuse_naming_origin(const runtime_http_transfer *transfer, const char *format, const char *fix,
                                          spisor_refusal *refusal) {
    char origin[DOWNLOAD_ORIGIN_TEXT_SIZE];
    char detail[REFUSAL_TEXT_SIZE];
    name_origin(transfer, origin, sizeof origin);
    snprintf(detail, sizeof detail, format, origin);
    return spisor_refuse_as(refusal, SPISOR_REFUSED, detail, fix);
}

static spisor_status refuse_for_open_files(const runtime_http_transfer *transfer, spisor_refusal *refusal) {
    char origin[DOWNLOAD_ORIGIN_TEXT_SIZE];
    char detail[REFUSAL_TEXT_SIZE];
    name_origin(transfer, origin, sizeof origin);
    snprintf(detail, sizeof detail, OPEN_FILES_DETAIL, (unsigned long long)transfer->end.open_file_limit, origin);
    return spisor_refuse_as(refusal, SPISOR_REFUSED, detail, OPEN_FILES_FIX);
}

static spisor_status refuse_refused(const runtime_http_transfer *transfer, spisor_refusal *refusal) {
    if (transfer->end.open_file_limit != 0) {
        return refuse_for_open_files(transfer, refusal);
    }
    if (transfer->end.head_too_large) {
        return refuse_naming_origin(transfer, HEAD_TOO_LARGE_DETAIL, HEAD_TOO_LARGE_FIX, refusal);
    }
    return refuse_naming_origin(transfer, transfer->end.host_unresolved ? UNRESOLVED_DETAIL : REFUSED_DETAIL,
                                DOWNLOAD_NETWORK_FIX, refusal);
}

static spisor_status refuse_hop(const runtime_http_transfer *transfer, spisor_refusal *refusal) {
    char origin[DOWNLOAD_ORIGIN_TEXT_SIZE];
    char detail[REFUSAL_TEXT_SIZE];
    name_origin(transfer, origin, sizeof origin);
    int past_route = transfer->hop.refused == RUNTIME_HTTP_HOP_PAST_ROUTE;
    snprintf(detail, sizeof detail, past_route ? ROUTE_HOP_DETAIL : HOP_DETAIL, origin, transfer->hop.origin);
    return spisor_refuse_as(refusal, SPISOR_REFUSED, detail, past_route ? ROUTE_HOP_FIX : HOP_FIX);
}

/** The detail of a transfer that intisy/download settled as cut off, by why it was cut. */
static const char *cut_detail(download_cut cut) {
    switch (cut) {
    case DOWNLOAD_CUT_SHORT:
        return SHORT_DETAIL;
    case DOWNLOAD_CUT_DEADLINE:
        return DEADLINE_DETAIL;
    case DOWNLOAD_CUT_IDLE:
        return IDLE_DETAIL;
    case DOWNLOAD_CUT_CONNECT:
        return CONNECT_DETAIL;
    default:
        return FAILED_DETAIL;
    }
}

/** The refusal of what intisy/download settled, worded here from its outcome, since its own text names the url. */
static spisor_status refuse_outcome(const runtime_http_transfer *transfer, spisor_refusal *refusal) {
    char origin[DOWNLOAD_ORIGIN_TEXT_SIZE];
    name_origin(transfer, origin, sizeof origin);
    spisor_status faulted = runtime_http_fault_refuse(&transfer->end.fault, origin, refusal);
    if (faulted != SPISOR_NONE) {
        return faulted;
    }
    switch (transfer->end.outcome) {
    case DOWNLOAD_REFUSED:
        return refuse_refused(transfer, refusal);
    case DOWNLOAD_CUT_OFF:
        return refuse_naming_origin(transfer, cut_detail(transfer->end.cut), DOWNLOAD_NETWORK_FIX, refusal);
    case DOWNLOAD_TOO_LARGE:
        return refuse_naming_origin(transfer, TOO_LARGE_DETAIL, TOO_LARGE_FIX, refusal);
    default:
        return refuse_naming_origin(transfer, FAILED_DETAIL, DOWNLOAD_NETWORK_FIX, refusal);
    }
}

/** The refusal of a transfer that ended other than whole, the transfer's lock held. */
static spisor_status refuse_ended(const runtime_http_transfer *transfer, spisor_refusal *refusal) {
    if (transfer->out_of_memory || transfer->end.outcome == DOWNLOAD_OUT_OF_MEMORY) {
        return SPISOR_OUT_OF_MEMORY;
    }
    if (transfer->ended_by_scope) {
        return refuse_naming_origin(transfer, SCOPE_ENDED_DETAIL, SCOPE_ENDED_FIX, refusal);
    }
    if (transfer->cancelled || transfer->end.outcome == DOWNLOAD_CANCELLED) {
        return spisor_refuse_as(refusal, SPISOR_REFUSED, CANCELLED_DETAIL, CANCELLED_FIX);
    }
    if (transfer->expired != LIMIT_NONE) {
        return refuse_naming_origin(transfer, transfer->expired == LIMIT_DEADLINE ? DEADLINE_DETAIL : IDLE_DETAIL,
                                    LIMITS_FIX, refusal);
    }
    if (transfer->hop.refused) {
        return refuse_hop(transfer, refusal);
    }
    return refuse_outcome(transfer, refusal);
}

/**
 * Waits until the head arrived, or the transfer ended without one or was cancelled; whether the head arrived.
 * @implNote A transfer looking up a name hears its cancel late, so the wait does not count on it to end.
 */
static int waited_for_head(runtime_http_transfer *transfer) {
    int arrived;
    spisor_mutex_lock(&transfer->lock);
    while (!transfer->head_arrived && !transfer->end.ended && !transfer->out_of_memory && !transfer->cancelled) {
        runtime_condition_wait(&transfer->changed, &transfer->lock);
    }
    arrived = transfer->head_arrived;
    spisor_mutex_unlock(&transfer->lock);
    return arrived;
}

/** Makes `cancel` serve `transfer`, unless it was cancelled already or serves another transfer. */
static spisor_status serve_with(runtime_http_cancel *cancel, runtime_http_transfer *transfer, spisor_refusal *refusal) {
    spisor_status status = SPISOR_OK;
    if (cancel == NULL) {
        return SPISOR_OK;
    }
    spisor_mutex_lock(&cancel->lock);
    if (cancel->cancelled) {
        status = spisor_refuse_as(refusal, SPISOR_REFUSED, CANCELLED_DETAIL, CANCELLED_FIX);
    } else if (cancel->serving != NULL) {
        status = spisor_refuse_as(refusal, SPISOR_MALFORMED,
                                  "the request names a cancel that serves another request whose body is not released",
                                  "open a cancel for each request, or release the other body first");
    } else {
        cancel->serving = transfer;
        transfer->cancel = cancel;
    }
    spisor_mutex_unlock(&cancel->lock);
    return status;
}

static void stop_serving(runtime_http_transfer *transfer) {
    runtime_http_cancel *cancel = transfer->cancel;
    if (cancel == NULL) {
        return;
    }
    spisor_mutex_lock(&cancel->lock);
    if (cancel->serving == transfer) {
        cancel->serving = NULL;
    }
    transfer->cancel = NULL;
    spisor_mutex_unlock(&cancel->lock);
}

runtime_http_transfer *runtime_http_transfer_prepare(const runtime_http_request *request) {
    return new_transfer(request);
}

int runtime_http_transfer_route_through(runtime_http_transfer *transfer, const char *proxy, const char *proxy_user,
                                        const char *proxy_password) {
    char *proxy_copy = copy_text(proxy);
    char *user_copy = copy_text(proxy_user);
    char *password_copy = copy_text(proxy_password);
    if (!copied(proxy, proxy_copy) || !copied(proxy_user, user_copy) || !copied(proxy_password, password_copy)) {
        spisor_memory_release(proxy_copy);
        spisor_memory_release(user_copy);
        free_secret_text(password_copy);
        return 0;
    }
    spisor_memory_release(transfer->owned.proxy);
    spisor_memory_release(transfer->owned.proxy_user);
    free_secret_text(transfer->owned.proxy_password);
    transfer->owned.proxy = proxy_copy;
    transfer->owned.proxy_user = user_copy;
    transfer->owned.proxy_password = password_copy;
    transfer->end.fault.is_routed = proxy != NULL;
    transfer->request.proxy = proxy_copy;
    transfer->request.proxy_user = user_copy;
    transfer->request.proxy_password = password_copy;
    return 1;
}

int runtime_http_transfer_failed(runtime_http_transfer *transfer) {
    int failed;
    spisor_mutex_lock(&transfer->lock);
    failed = transfer->thread_started && transfer->end.ended && !transfer->head_arrived && !transfer->cancelled &&
             !transfer->hop.refused && !transfer->end.head_too_large && transfer->end.open_file_limit == 0 &&
             transfer->end.fault.certificate_faults == 0 &&
             !transfer->out_of_memory && transfer->expired == LIMIT_NONE &&
             transfer->end.outcome != DOWNLOAD_OUT_OF_MEMORY && transfer->end.outcome != DOWNLOAD_CANCELLED;
    spisor_mutex_unlock(&transfer->lock);
    return failed;
}

const char *runtime_http_transfer_url(const runtime_http_transfer *transfer) {
    return transfer->owned.url;
}

const char *runtime_http_transfer_proxy(const runtime_http_transfer *transfer) {
    return transfer->owned.proxy;
}

/** Leaves intisy/download, which counts from its own start, what the wait before it left of the deadline. */
static void shorten_deadline(runtime_http_transfer *transfer) {
    if (transfer->request.deadline_milliseconds > 0) {
        double left = transfer->deadline_at - runtime_clock_milliseconds();
        transfer->request.deadline_milliseconds = left < 1.0 ? 1 : (uint32_t)left;
    }
}

/**
 * Starts the transfer's thread unless the transfer was already ended or cancelled, deciding under its lock, so an end
 * that came first is never followed by a thread nobody joins.
 */
static spisor_status start_thread_unless_ended(runtime_http_transfer *transfer, spisor_refusal *refusal) {
    spisor_status status = SPISOR_OK;
    spisor_mutex_lock(&transfer->lock);
    if (transfer->cancelled) {
        status = refuse_ended(transfer, refusal);
    } else {
        shorten_deadline(transfer);
        transfer->thread_started = runtime_thread_start_beside_signals(&transfer->thread, run_transfer, transfer);
        if (!transfer->thread_started) {
            status = spisor_refuse_as(refusal, SPISOR_REFUSED, "no thread could be started to carry the request",
                                      "free some of the system's resources, then send the request again");
        }
    }
    spisor_mutex_unlock(&transfer->lock);
    return status;
}

spisor_status runtime_http_transfer_listen(runtime_http_transfer *transfer, const runtime_http_listener *listener,
                                           spisor_refusal *refusal) {
    transfer->listener = *listener;
    transfer->deadline_at = transfer->request.deadline_milliseconds > 0
                                ? runtime_clock_milliseconds() + transfer->request.deadline_milliseconds
                                : -1.0;
    return serve_with(transfer->requested_cancel, transfer, refusal);
}

double runtime_http_transfer_deadline(const runtime_http_transfer *transfer) {
    return transfer->deadline_at;
}

spisor_status runtime_http_transfer_check(runtime_http_transfer *transfer, spisor_refusal *refusal) {
    spisor_status status = SPISOR_OK;
    spisor_mutex_lock(&transfer->lock);
    if (transfer->cancelled) {
        status = refuse_ended(transfer, refusal);
    }
    spisor_mutex_unlock(&transfer->lock);
    return status;
}

spisor_status runtime_http_transfer_start(runtime_http_transfer *transfer, int *started, spisor_refusal *refusal) {
    spisor_status status = start_thread_unless_ended(transfer, refusal);
    *started = status == SPISOR_OK;
    if (status != SPISOR_OK) {
        return status;
    }
    if (!waited_for_head(transfer)) {
        spisor_mutex_lock(&transfer->lock);
        status = refuse_ended(transfer, refusal);
        spisor_mutex_unlock(&transfer->lock);
        return status;
    }
    return SPISOR_OK;
}

int64_t runtime_http_transfer_status(const runtime_http_transfer *transfer) {
    return transfer->status;
}

const runtime_http_header *runtime_http_transfer_headers(const runtime_http_transfer *transfer, size_t *count) {
    *count = transfer->header_count;
    return transfer->headers;
}

const runtime_http_header *runtime_http_transfer_all_headers(const runtime_http_transfer *transfer, size_t *count) {
    *count = transfer->sent.count;
    return transfer->sent.headers;
}

static int is_whole(download_outcome outcome) {
    return outcome == DOWNLOAD_RECEIVED || outcome == DOWNLOAD_STATUS || outcome == DOWNLOAD_NOT_MODIFIED;
}

/** The answer of a read once nothing more can arrive, the transfer's lock held. */
static spisor_status answer_settled(const runtime_http_transfer *transfer, spisor_refusal *refusal) {
    if (!transfer->cancelled && !transfer->out_of_memory && is_whole(transfer->end.outcome)) {
        return SPISOR_NONE;
    }
    return refuse_ended(transfer, refusal);
}

static void take_chunk(runtime_http_transfer *transfer, uint8_t **bytes, size_t *length) {
    *bytes = transfer->chunk.bytes;
    *length = transfer->chunk.length;
    transfer->chunk.bytes = NULL;
    transfer->chunk.length = 0;
    transfer->chunk.held = 0;
    runtime_condition_wake_all(&transfer->changed);
}

spisor_status runtime_http_transfer_read(runtime_http_transfer *transfer, uint8_t **bytes, size_t *length,
                                         spisor_refusal *refusal) {
    spisor_status status = SPISOR_OK;
    *bytes = NULL;
    *length = 0;
    spisor_mutex_lock(&transfer->lock);
    for (;;) {
        if (transfer->cancelled || transfer->expired != LIMIT_NONE) {
            status = refuse_ended(transfer, refusal);
            break;
        }
        if (transfer->chunk.held) {
            take_chunk(transfer, bytes, length);
            break;
        }
        if (transfer->end.ended || transfer->out_of_memory) {
            status = answer_settled(transfer, refusal);
            break;
        }
        runtime_condition_wait(&transfer->changed, &transfer->lock);
    }
    spisor_mutex_unlock(&transfer->lock);
    return status;
}

static void cancel_transfer(runtime_http_transfer *transfer) {
    spisor_mutex_lock(&transfer->lock);
    transfer->cancelled = 1;
    runtime_condition_wake_all(&transfer->changed);
    spisor_mutex_unlock(&transfer->lock);
    download_cancel_stop(transfer->token);
}

runtime_http_cancel *runtime_http_cancel_create(void) {
    static const spisor_mutex unlocked = SPISOR_MUTEX_INIT;
    runtime_http_cancel *cancel = spisor_memory_allocate_zeroed(1, sizeof *cancel);
    if (cancel != NULL) {
        cancel->lock = unlocked;
    }
    return cancel;
}

void runtime_http_cancel_stop(runtime_http_cancel *cancel) {
    spisor_mutex_lock(&cancel->lock);
    cancel->cancelled = 1;
    if (cancel->serving != NULL) {
        cancel_transfer(cancel->serving);
        cancel->serving->listener.cancelled(cancel->serving->listener.context);
    }
    spisor_mutex_unlock(&cancel->lock);
}

void runtime_http_cancel_free(runtime_http_cancel *cancel) {
    if (cancel == NULL) {
        return;
    }
    spisor_mutex_lock(&cancel->lock);
    if (cancel->serving != NULL) {
        cancel->serving->cancel = NULL;
    }
    spisor_mutex_unlock(&cancel->lock);
    spisor_memory_release(cancel);
}

void runtime_http_transfer_end(runtime_http_transfer *transfer) {
    spisor_mutex_lock(&transfer->lock);
    transfer->ended_by_scope = 1;
    transfer->cancelled = 1;
    runtime_condition_wake_all(&transfer->changed);
    spisor_mutex_unlock(&transfer->lock);
    download_cancel_stop(transfer->token);
}

void runtime_http_transfer_let_go(runtime_http_transfer *transfer) {
    stop_serving(transfer);
    cancel_transfer(transfer);
}

void runtime_http_transfer_join(runtime_http_transfer *transfer) {
    runtime_thread_join(&transfer->thread);
}

void runtime_http_transfer_free(runtime_http_transfer *transfer) {
    if (transfer == NULL) {
        return;
    }
    free_values(transfer);
    spisor_memory_release(transfer->headers);
    free_sent(&transfer->sent);
    spisor_memory_release(transfer->chunk.bytes);
    free_owned(&transfer->owned);
    if (transfer->token != NULL) {
        download_cancel_release(transfer->token);
    }
    runtime_condition_destroy(&transfer->changed);
    spisor_memory_release(transfer);
}
