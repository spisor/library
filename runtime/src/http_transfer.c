#include "http_transfer.h"

#include <string.h>

#include "allocation.h"
#include "download/fetch.h"
#include "spisor/definition.h"
#include "thread.h"

#define CANCELLED_DETAIL "the request was cancelled before its response was read whole"
#define CANCELLED_FIX "send the request again to read its body"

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

/** How the transfer ended, as intisy/download settled it, its texts copied. */
typedef struct transfer_end {
    int ended;
    download_outcome outcome;
    char *detail;
    char *fix;
} transfer_end;

/** The one chunk the transfer holds until a read takes it. */
typedef struct held_chunk {
    uint8_t *bytes;
    size_t length;
    int held;
} held_chunk;

/** runtime/http.h's cancel: whether it was cancelled, and the one transfer it serves, which its lock guards. */
struct runtime_http_cancel {
    runtime_mutex lock;
    int cancelled;
    runtime_http_transfer *serving;
};

struct runtime_http_transfer {
    runtime_mutex lock;
    runtime_condition changed;
    runtime_thread thread;
    int thread_started;
    download_cancel *token;
    runtime_http_cancel *cancel;
    owned_request owned;
    download_request request;
    int head_arrived;
    int64_t status;
    runtime_http_header *headers;
    size_t header_count;
    held_chunk chunk;
    transfer_end end;
    int out_of_memory;
    int cancelled;
    int abandoned;
    unsigned readers;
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

static void free_owned(owned_request *owned) {
    spisor_memory_release(owned->url);
    spisor_memory_release(owned->method);
    if (owned->body != NULL) {
        spisor_overwrite(owned->body, owned->body_length);
    }
    spisor_memory_release(owned->body);
    spisor_memory_release(owned->content_type);
    free_texts(owned->header_lines, owned->header_line_count, 0);
    free_texts(owned->secret_header_lines, owned->secret_header_line_count, 1);
    free_texts(owned->response_header_names, owned->response_header_name_count, 0);
    spisor_memory_release(owned->proxy);
    spisor_memory_release(owned->proxy_user);
    free_secret_text(owned->proxy_password);
    memset(owned, 0, sizeof *owned);
}

static int copy_body(const runtime_http_request *request, owned_request *owned) {
    if (request->body_length == 0) {
        return 1;
    }
    owned->body = spisor_memory_allocate(request->body_length);
    if (owned->body == NULL) {
        return 0;
    }
    memcpy(owned->body, request->body, request->body_length);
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
}

static runtime_http_transfer *new_transfer(const runtime_http_request *request) {
    static const runtime_mutex unlocked = RUNTIME_MUTEX_INIT;
    static const runtime_condition quiet = RUNTIME_CONDITION_INIT;
    runtime_http_transfer *transfer = spisor_memory_allocate_zeroed(1, sizeof *transfer);
    if (transfer == NULL) {
        return NULL;
    }
    transfer->lock = unlocked;
    transfer->changed = quiet;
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

static download_verdict hear_head(void *context, long status, const char *const *values, size_t count) {
    runtime_http_transfer *transfer = context;
    int stored = copy_values(transfer, values, count);
    runtime_mutex_lock(&transfer->lock);
    if (stored) {
        transfer->status = status;
        transfer->head_arrived = 1;
    } else {
        transfer->out_of_memory = 1;
    }
    runtime_condition_wake_all(&transfer->changed);
    runtime_mutex_unlock(&transfer->lock);
    return stored ? DOWNLOAD_CONTINUE : DOWNLOAD_STOP;
}

static int is_stopping(const runtime_http_transfer *transfer) {
    return transfer->cancelled || transfer->abandoned;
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
    runtime_mutex_lock(&transfer->lock);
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
    while (transfer->chunk.held && !is_stopping(transfer)) {
        runtime_condition_wait(&transfer->changed, &transfer->lock);
    }
    if (is_stopping(transfer)) {
        verdict = DOWNLOAD_STOP;
    }
    runtime_mutex_unlock(&transfer->lock);
    spisor_memory_release(copy);
    return verdict;
}

static void settle(void *context, const download_answer *answer) {
    runtime_http_transfer *transfer = context;
    char *detail = answer->detail[0] == '\0' ? NULL : spisor_memory_duplicate_text(answer->detail);
    char *fix = copy_text(answer->fix);
    runtime_mutex_lock(&transfer->lock);
    transfer->end.ended = 1;
    transfer->end.outcome = answer->outcome;
    transfer->end.detail = detail;
    transfer->end.fix = fix;
    if ((answer->detail[0] != '\0' && detail == NULL) || !copied(answer->fix, fix)) {
        transfer->out_of_memory = 1;
    }
    runtime_condition_wake_all(&transfer->changed);
    runtime_mutex_unlock(&transfer->lock);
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
    answer.size = (uint32_t)sizeof answer;
    download_fetch_streamed(&transfer->request, &stream, &answer);
    download_answer_release(&answer);
    runtime_mutex_lock(&transfer->lock);
    transfer->end.ended = 1;
    runtime_condition_wake_all(&transfer->changed);
    runtime_mutex_unlock(&transfer->lock);
}

/** The refusal of a transfer that ended on a failure, as intisy/download worded it. */
static spisor_status refuse_ended(const runtime_http_transfer *transfer, spisor_refusal *refusal) {
    const char *detail = transfer->end.detail;
    const char *fix = transfer->end.fix == NULL ? DOWNLOAD_NETWORK_FIX : transfer->end.fix;
    if (transfer->out_of_memory || transfer->end.outcome == DOWNLOAD_OUT_OF_MEMORY) {
        return SPISOR_OUT_OF_MEMORY;
    }
    if (transfer->cancelled || transfer->end.outcome == DOWNLOAD_CANCELLED) {
        return spisor_refuse_as(refusal, SPISOR_REFUSED, CANCELLED_DETAIL, CANCELLED_FIX);
    }
    return spisor_refuse_as(refusal, SPISOR_REFUSED,
                            detail == NULL ? "the transfer ended before the whole response arrived" : detail, fix);
}

/** Waits until the head arrived or the transfer ended without one; whether the head arrived. */
static int waited_for_head(runtime_http_transfer *transfer) {
    int arrived;
    runtime_mutex_lock(&transfer->lock);
    while (!transfer->head_arrived && !transfer->end.ended && !transfer->out_of_memory) {
        runtime_condition_wait(&transfer->changed, &transfer->lock);
    }
    arrived = transfer->head_arrived;
    runtime_mutex_unlock(&transfer->lock);
    return arrived;
}

/** Makes `cancel` serve `transfer`, unless it was cancelled already or serves another transfer. */
static spisor_status serve_with(runtime_http_cancel *cancel, runtime_http_transfer *transfer, spisor_refusal *refusal) {
    spisor_status status = SPISOR_OK;
    if (cancel == NULL) {
        return SPISOR_OK;
    }
    runtime_mutex_lock(&cancel->lock);
    if (cancel->cancelled) {
        status = spisor_refuse_as(refusal, SPISOR_REFUSED, CANCELLED_DETAIL, CANCELLED_FIX);
    } else if (cancel->serving != NULL) {
        status = spisor_refuse_as(refusal, SPISOR_MALFORMED,
                                  "the request names a cancel that serves another request whose response is open",
                                  "open a cancel for each request, or release the other response first");
    } else {
        cancel->serving = transfer;
        transfer->cancel = cancel;
    }
    runtime_mutex_unlock(&cancel->lock);
    return status;
}

static void stop_serving(runtime_http_transfer *transfer) {
    runtime_http_cancel *cancel = transfer->cancel;
    if (cancel == NULL) {
        return;
    }
    runtime_mutex_lock(&cancel->lock);
    if (cancel->serving == transfer) {
        cancel->serving = NULL;
    }
    transfer->cancel = NULL;
    runtime_mutex_unlock(&cancel->lock);
}

spisor_status runtime_http_transfer_open(const runtime_http_request *request, runtime_http_transfer **transfer,
                                         spisor_refusal *refusal) {
    runtime_http_transfer *started = new_transfer(request);
    spisor_status status;
    *transfer = NULL;
    if (started == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    status = serve_with(request->cancel, started, refusal);
    if (status != SPISOR_OK) {
        runtime_http_transfer_free(started);
        return status;
    }
    started->thread_started = runtime_thread_start(&started->thread, run_transfer, started);
    if (!started->thread_started) {
        runtime_http_transfer_free(started);
        return spisor_refuse_as(refusal, SPISOR_REFUSED, "no thread could be started to carry the request",
                                "free some of the system's resources, then send the request again");
    }
    if (!waited_for_head(started)) {
        runtime_mutex_lock(&started->lock);
        status = refuse_ended(started, refusal);
        runtime_mutex_unlock(&started->lock);
        runtime_http_transfer_free(started);
        return status;
    }
    *transfer = started;
    return SPISOR_OK;
}

int64_t runtime_http_transfer_status(const runtime_http_transfer *transfer) {
    return transfer->status;
}

const runtime_http_header *runtime_http_transfer_headers(const runtime_http_transfer *transfer, size_t *count) {
    *count = transfer->header_count;
    return transfer->headers;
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
    runtime_mutex_lock(&transfer->lock);
    transfer->readers++;
    for (;;) {
        if (transfer->cancelled) {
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
    transfer->readers--;
    runtime_condition_wake_all(&transfer->changed);
    runtime_mutex_unlock(&transfer->lock);
    return status;
}

static void cancel_transfer(runtime_http_transfer *transfer) {
    runtime_mutex_lock(&transfer->lock);
    transfer->cancelled = 1;
    runtime_condition_wake_all(&transfer->changed);
    runtime_mutex_unlock(&transfer->lock);
    download_cancel_stop(transfer->token);
}

runtime_http_cancel *runtime_http_cancel_create(void) {
    static const runtime_mutex unlocked = RUNTIME_MUTEX_INIT;
    runtime_http_cancel *cancel = spisor_memory_allocate_zeroed(1, sizeof *cancel);
    if (cancel != NULL) {
        cancel->lock = unlocked;
    }
    return cancel;
}

void runtime_http_cancel_stop(runtime_http_cancel *cancel) {
    runtime_mutex_lock(&cancel->lock);
    cancel->cancelled = 1;
    if (cancel->serving != NULL) {
        cancel_transfer(cancel->serving);
    }
    runtime_mutex_unlock(&cancel->lock);
}

void runtime_http_cancel_free(runtime_http_cancel *cancel) {
    if (cancel == NULL) {
        return;
    }
    runtime_mutex_lock(&cancel->lock);
    if (cancel->serving != NULL) {
        cancel->serving->cancel = NULL;
    }
    runtime_mutex_unlock(&cancel->lock);
    spisor_memory_release(cancel);
}

static void stop_and_wait(runtime_http_transfer *transfer) {
    runtime_mutex_lock(&transfer->lock);
    transfer->abandoned = 1;
    runtime_condition_wake_all(&transfer->changed);
    runtime_mutex_unlock(&transfer->lock);
    if (transfer->token != NULL) {
        download_cancel_stop(transfer->token);
    }
    runtime_mutex_lock(&transfer->lock);
    while (transfer->readers > 0) {
        runtime_condition_wait(&transfer->changed, &transfer->lock);
    }
    runtime_mutex_unlock(&transfer->lock);
}

void runtime_http_transfer_free(runtime_http_transfer *transfer) {
    if (transfer == NULL) {
        return;
    }
    stop_serving(transfer);
    stop_and_wait(transfer);
    if (transfer->thread_started) {
        runtime_thread_join(&transfer->thread);
    }
    free_values(transfer);
    spisor_memory_release(transfer->headers);
    spisor_memory_release(transfer->chunk.bytes);
    spisor_memory_release(transfer->end.detail);
    spisor_memory_release(transfer->end.fix);
    free_owned(&transfer->owned);
    if (transfer->token != NULL) {
        download_cancel_release(transfer->token);
    }
    spisor_memory_release(transfer);
}
