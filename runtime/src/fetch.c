#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "runtime/fetch.h"
#include "allocation.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "answer_storage.h"
#include "definition_support.h"
#include "directory_tree.h"
#include "download/file.h"
#include "fetch_file.h"
#include "fetch_many.h"
#include "fetch_repeat.h"
#include "fetch_stoppable.h"
#include "file_times.h"
#include "file_stream.h"
#include "paths.h"
#include "pause.h"
#include "prepared_undo.h"
#include "random_value.h"
#include "sha256_file.h"
#include "stopping.h"
#include "spisor/file.h"
#include "spisor/path.h"
#include "thread.h"

/**
 * @implNote One overall deadline standing for a 15 second connect plus a 60 second read.
 */
#define FETCH_DEADLINE_MILLISECONDS 75000u
#define LONGEST_TIMEOUT_SECONDS 86400.0
#define LONGEST_SLEEP_MILLISECONDS 50.0
#define CORRUPT_FILE_FIX "never use it: ask the catalog's publisher to correct the file or its entry"
#define FAILING_SERVER_FIX "the server fails, not this computer: try again later"
#define BUSY_SERVER_FIX "the server is busy: try again later"
#define UNWRITABLE_FIX "free the cached file or point SPISOR_CACHE at a writable directory, then try again"

typedef struct fetch_order {
    const char *url;
    const char *destination;
    const char *sha256;
    const char *etag;
    const char *last_modified;
    int limited;
    uint64_t max_bytes;
    unsigned deadline_milliseconds;
    download_cancel *stop;
    runtime_failing_servers *servers;
} fetch_order;

/** What the last request of a fetch ended with, how many were sent, and the wait there was no time left for, or 0. */
typedef struct fetch_result {
    download_answer received;
    unsigned requests;
    double untaken_wait_milliseconds;
} fetch_result;

static int is_header_value(const char *text) {
    if (text == NULL) {
        return 1;
    }
    for (const unsigned char *at = (const unsigned char *)text; *at != 0; at++) {
        if (*at < 0x20 || *at == 0x7f) {
            return 0;
        }
    }
    return 1;
}

static spisor_status refuse_argument(const char *member, const char *shape, spisor_refusal *refusal) {
    char detail[256];
    char fix[512];
    snprintf(detail, sizeof detail, "the argument carries no usable %s", member);
    snprintf(fix, sizeof fix, "send %s as %s", member, shape);
    return spisor_refuse_as(refusal, SPISOR_MALFORMED, detail, fix);
}

static int read_timeout(double seconds, fetch_order *order) {
    order->deadline_milliseconds = FETCH_DEADLINE_MILLISECONDS;
    if (seconds == 0) {
        return 1;
    }
    if (!(seconds > 0 && seconds <= LONGEST_TIMEOUT_SECONDS)) {
        return 0;
    }
    order->deadline_milliseconds = (unsigned)ceil(seconds * 1000);
    return 1;
}

static spisor_status read_order(const runtime_fetch_get_argument *argument, fetch_order *order,
                                spisor_refusal *refusal) {
    memset(order, 0, sizeof *order);
    order->url = argument->url;
    if (order->url == NULL || order->url[0] == 0) {
        return refuse_argument("url", "a non-empty https: or file: url", refusal);
    }
    order->destination = argument->destination;
    if (order->destination == NULL || !spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, order->destination)) {
        return refuse_argument("destination", "an absolute path inside the cache", refusal);
    }
    order->sha256 = argument->sha256;
    if (order->sha256 != NULL && !download_sha256_is_hex(order->sha256)) {
        return refuse_argument("sha256", "64 lowercase hex digits, or NULL", refusal);
    }
    order->etag = argument->etag;
    order->last_modified = argument->last_modified;
    if (!is_header_value(order->etag) || !is_header_value(order->last_modified)) {
        return refuse_argument("etag or last_modified", "the header value a previous answer carried, on one line",
                               refusal);
    }
    order->limited = argument->limited != 0;
    order->max_bytes = argument->max_bytes;
    if (!read_timeout(argument->timeout_seconds, order)) {
        return refuse_argument("timeout_seconds", "a number of seconds above zero and at most a day, or 0", refusal);
    }
    return SPISOR_OK;
}

typedef enum url_scheme {
    SCHEME_FILE,
    SCHEME_NETWORK,
    SCHEME_REFUSED
} url_scheme;

static int scheme_is(const char *url, const char *scheme) {
    size_t length = strlen(scheme);
    for (size_t index = 0; index < length; index++) {
        if (url[index] == 0 || (url[index] | 0x20) != scheme[index]) {
            return 0;
        }
    }
    return 1;
}

static url_scheme scheme_of(const char *url) {
    if (scheme_is(url, "file:")) {
        return SCHEME_FILE;
    }
    if (scheme_is(url, "https:") || (download_plain_http_is_allowed() && scheme_is(url, "http:"))) {
        return SCHEME_NETWORK;
    }
    return SCHEME_REFUSED;
}

static size_t scheme_length(const char *url) {
    size_t length = strcspn(url, ":/?# ");
    return url[length] == ':' && length > 0 ? length + 1 : 0;
}

static spisor_status refuse_scheme(const char *url, spisor_refusal *refusal) {
    char message[2048];
    size_t length = scheme_length(url);
    snprintf(message, sizeof message, "%s uses the scheme %.*s, which the cache does not fetch", url,
             length == 0 ? 6 : (int)length, length == 0 ? "(none)" : url);
    return spisor_refuse_as(refusal, SPISOR_REFUSED, message,
                             "serve the catalog's files over https or from a local directory");
}

static spisor_status refuse(spisor_refusal *refusal, const char *detail, const char *fix) {
    return spisor_refuse_as(refusal, SPISOR_REFUSED, detail, fix);
}

static spisor_status refuse_unwritable(const char *destination, spisor_refusal *refusal) {
    char message[2048];
    snprintf(message, sizeof message, "%s could not be written", destination);
    return refuse(refusal, message, UNWRITABLE_FIX);
}

static spisor_status refuse_hash(const fetch_order *order, const char *actual, spisor_refusal *refusal) {
    char message[2048];
    snprintf(message, sizeof message, "%s has SHA-256 %s, but the request expects %s", order->url, actual, order->sha256);
    return refuse(refusal, message, CORRUPT_FILE_FIX);
}

/** Writes what a passing failure was, `<url> answered HTTP <status>` or what download said of the connection. */
static void describe_failure(const fetch_order *order, const download_answer *received, char *detail, size_t size) {
    if (received->outcome == DOWNLOAD_STATUS) {
        snprintf(detail, size, "%s answered HTTP %ld", order->url, received->status);
    } else {
        snprintf(detail, size, "%s", received->detail);
    }
}

/** Names when a server that is busy wants to be asked again, a time past a day as no number. */
static void describe_untaken_wait(double milliseconds, char *fix, size_t size) {
    double seconds = ceil(milliseconds / 1000.0);
    if (seconds <= LONGEST_TIMEOUT_SECONDS) {
        snprintf(fix, size, "the server is busy: try again in %.0f seconds", seconds);
    } else {
        snprintf(fix, size, "%s", BUSY_SERVER_FIX);
    }
}

/** Refuses what a server or the network failed at, which says nothing of the file. */
static spisor_status refuse_passing(const fetch_order *order, const fetch_result *result, spisor_refusal *refusal) {
    char failure[DOWNLOAD_DETAIL_SIZE];
    char message[DOWNLOAD_DETAIL_SIZE + 32];
    char fix[128];
    describe_failure(order, &result->received, failure, sizeof failure);
    if (result->requests > 1) {
        snprintf(message, sizeof message, "%s, asked %u times", failure, result->requests);
    } else {
        snprintf(message, sizeof message, "%s", failure);
    }
    if (result->untaken_wait_milliseconds > 0) {
        describe_untaken_wait(result->untaken_wait_milliseconds, fix, sizeof fix);
        return refuse(refusal, message, fix);
    }
    return refuse(refusal, message, result->received.outcome == DOWNLOAD_STATUS ? FAILING_SERVER_FIX
                                                                                 : DOWNLOAD_NETWORK_FIX);
}

static spisor_status refuse_answer(const fetch_order *order, const fetch_result *result, spisor_refusal *refusal) {
    const download_answer *received = &result->received;
    char message[2048];
    if (runtime_fetch_is_passing(received)) {
        return refuse_passing(order, result, refusal);
    }
    switch (received->outcome) {
    case DOWNLOAD_STATUS:
        snprintf(message, sizeof message, "%s answered HTTP %ld", order->url, received->status);
        return refuse(refusal, message, "check that the catalog still publishes this file");
    case DOWNLOAD_TOO_LARGE:
        snprintf(message, sizeof message, "%s served more than the %" PRIu64 " bytes max_bytes allows", order->url,
                 order->max_bytes);
        return refuse(refusal, message, CORRUPT_FILE_FIX);
    case DOWNLOAD_HASH_MISMATCH:
        return refuse_hash(order, received->sha256, refusal);
    case DOWNLOAD_UNWRITABLE:
        return refuse_unwritable(order->destination, refusal);
    case DOWNLOAD_CANCELLED:
        snprintf(message, sizeof message, "the download of %s was stopped", order->url);
        return refuse(refusal, message, "start it again");
    case DOWNLOAD_CUT_OFF:
        snprintf(message, sizeof message, "%s did not finish within %u ms, asked %u times", order->url,
                 order->deadline_milliseconds, result->requests);
        return refuse(refusal, result->requests > 1 ? message : received->detail, DOWNLOAD_NETWORK_FIX);
    default:
        return refuse(refusal, received->detail, received->fix != NULL ? received->fix : DOWNLOAD_NETWORK_FIX);
    }
}

static void release_get_answer_storage(runtime_fetch_get_answer *answer) {
    runtime_release_stored_answer(answer, SPISOR_SHAPE_THROUGH(runtime_fetch_get_answer, storage));
}

static int take_stored_answer(const download_answer *received, runtime_fetch_get_answer *answer) {
    if (!runtime_storage_copy(&answer->storage, received->sha256, &answer->sha256) ||
        !runtime_storage_copy(&answer->storage, received->etag, &answer->etag) ||
        !runtime_storage_copy(&answer->storage, received->last_modified, &answer->last_modified)) {
        release_get_answer_storage(answer);
        return 0;
    }
    answer->bytes = received->bytes;
    return 1;
}

static char *parent_of(const char *path);

/** `<destination's folder>/.fetch-<part>.partial` in a block of its own; NULL when memory ran out. */
static char *staging_named(const char *destination, const char *part) {
    char *parent = parent_of(destination);
    if (parent == NULL) {
        return NULL;
    }
    size_t size = strlen(parent) + strlen(part) + 32;
    char *staging = spisor_memory_allocate(size);
    if (staging != NULL) {
        snprintf(staging, size, "%s%s.fetch-%s.partial", parent, parent[0] == 0 ? "" : "/", part);
    }
    spisor_memory_release(parent);
    return staging;
}

/**
 * Names the staging file in destination's folder by a random part alone: SPISOR_OK, SPISOR_OUT_OF_MEMORY, or
 * SPISOR_REFUSED when the system's random source gave nothing.
 *
 * @implNote The name is short and of fixed length whatever the destination's name, so a destination near NAME_MAX or
 * MAX_PATH never has a staging file past it, and random, so no other program can name it in advance and plant
 * something there. Worker threads fetch at once, and the random part keeps their staging files apart.
 */
static spisor_status name_staging(const char *destination, char **out_staging) {
    *out_staging = NULL;
    uint64_t value;
    if (!runtime_random_64(&value)) {
        return SPISOR_REFUSED;
    }
    char part[17];
    snprintf(part, sizeof part, "%016" PRIx64, value);
    *out_staging = staging_named(destination, part);
    return *out_staging == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
}

#ifdef SPISOR_FETCH_TEST_HOOKS
static const char *fixed_staging_part = NULL;

void runtime_fetch_use_staging_part(const char *part) {
    fixed_staging_part = part;
}

static spisor_status staging_path_of(const char *destination, char **out_staging) {
    if (fixed_staging_part == NULL) {
        return name_staging(destination, out_staging);
    }
    *out_staging = staging_named(destination, fixed_staging_part);
    return *out_staging == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
}
#else
static spisor_status staging_path_of(const char *destination, char **out_staging) {
    return name_staging(destination, out_staging);
}
#endif

static char *parent_of(const char *path) {
    const char *last = strrchr(path, '/');
    if (RUNTIME_HOST_IS_WINDOWS) {
        const char *backslash = strrchr(path, '\\');
        last = backslash != NULL && (last == NULL || backslash > last) ? backslash : last;
    }
    size_t length = last == NULL ? 0 : (size_t)(last - path);
    char *parent = spisor_memory_allocate(length + 1);
    if (parent != NULL) {
        memcpy(parent, path, length);
        parent[length] = 0;
    }
    return parent;
}

static spisor_status make_parent(const char *destination) {
    char *parent = parent_of(destination);
    spisor_status made = parent == NULL      ? SPISOR_OUT_OF_MEMORY
                         : parent[0] == 0 ? SPISOR_OK
                                          : spisor_make_directories(parent);
    spisor_memory_release(parent);
    return made;
}

/**
 * @implNote On Windows a rename onto a file another process has open fails, and when two hosts share one cache that
 * file is the very one being stored, so a destination already holding these bytes is accepted.
 */
static spisor_status move_into_place(const char *staging, const char *destination, const char *sha256) {
    spisor_status moved = runtime_move_file_over(staging, destination);
    if (moved != SPISOR_REFUSED) {
        return moved;
    }
    char present[DOWNLOAD_SHA256_HEX_SIZE];
    spisor_status hashed = spisor_sha256_file(destination, present);
    if (hashed != SPISOR_OK) {
        return hashed;
    }
    if (strcmp(present, sha256) != 0) {
        return SPISOR_REFUSED;
    }
    return runtime_remove_file_entry(staging) == RUNTIME_ENTRY_OUT_OF_MEMORY ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
}

/** The body goes to staging, a file of this call's own beside the destination, which settle moves into place. */
static void transfer(const fetch_order *order, url_scheme scheme, unsigned deadline_milliseconds, const char *staging,
                     download_answer *received) {
    if (scheme == SCHEME_FILE) {
        runtime_fetch_file_url(order->url, staging, order->sha256, order->limited, order->max_bytes, order->stop,
                               received);
        return;
    }
    download_request request;
    memset(&request, 0, sizeof request);
    request.size = sizeof request;
    request.url = order->url;
    request.etag = order->etag;
    request.last_modified = order->last_modified;
    request.deadline_milliseconds = deadline_milliseconds;
    request.limited = order->limited;
    request.byte_limit = order->max_bytes;
    request.cancel = order->stop;
    request.response_header_names = runtime_fetch_repeat_headers;
    download_fetch_into_file(&request, staging, order->sha256, received);
}

/** Sleeps for about milliseconds, in pieces so that a stop from another thread ends it; 0 once stopped. */
static int pause_unless_stopped(download_cancel *stop, double milliseconds) {
    double end = runtime_clock_milliseconds() + milliseconds;
    for (double left = milliseconds; left > 0 && !runtime_is_stopped(stop); left = end - runtime_clock_milliseconds()) {
        runtime_pause_milliseconds((long)ceil(left < LONGEST_SLEEP_MILLISECONDS ? left : LONGEST_SLEEP_MILLISECONDS));
    }
    return !runtime_is_stopped(stop);
}

/**
 * Waits before the file is asked for again, having told why; 0 when no time of the call would be left after it, or when
 * it is stopped, which then is what the transfer ended with.
 */
static int wait_to_repeat(const fetch_order *order, double end_milliseconds, fetch_result *result) {
    double wait = runtime_fetch_wait_before_repeat(&result->received, result->requests, runtime_now_milliseconds());
    if (wait + 1 > end_milliseconds - runtime_clock_milliseconds()) {
        result->untaken_wait_milliseconds = result->received.header_count > 0 && result->received.header_values[0] != NULL
                                                ? wait
                                                : 0;
        return 0;
    }
    char detail[DOWNLOAD_DETAIL_SIZE];
    describe_failure(order, &result->received, detail, sizeof detail);
    runtime_fetch_say_wait(detail, wait);
    if (!pause_unless_stopped(order->stop, wait)) {
        result->received.outcome = DOWNLOAD_CANCELLED;
        return 0;
    }
    return end_milliseconds - runtime_clock_milliseconds() >= 1;
}

/**
 * Asks for the file until it is there, the failure is none that passes, or the times or the time of the call are over.
 *
 * @implNote Asking twice carries nothing out twice: a GET changes nothing, and a transfer that failed left no file.
 */
static void transfer_repeating(const fetch_order *order, url_scheme scheme, const char *staging, fetch_result *result) {
    unsigned most_requests = runtime_is_failing_server(order->servers, order->url) ? 1 : RUNTIME_FETCH_MOST_REQUESTS;
    double end = runtime_clock_milliseconds() + order->deadline_milliseconds;
    unsigned left = order->deadline_milliseconds;
    transfer(order, scheme, left, staging, &result->received);
    result->requests = 1;
    while (runtime_fetch_is_passing(&result->received) && result->requests < most_requests &&
           wait_to_repeat(order, end, result)) {
        left = (unsigned)(end - runtime_clock_milliseconds());
        download_answer_release(&result->received);
        transfer(order, scheme, left < 1 ? 1 : left, staging, &result->received);
        result->requests++;
    }
    if (runtime_fetch_is_passing(&result->received)) {
        runtime_keep_failing_server(order->servers, order->url);
    } else if (runtime_fetch_is_lasting_answer(&result->received)) {
        runtime_forget_failing_server(order->servers, order->url);
    }
}

/** The answer's texts are taken before the file is moved into place, so running out of memory writes nothing. */
static spisor_status store(const fetch_order *order, const char *staging, const download_answer *received,
                           runtime_fetch_get_answer *answer, spisor_refusal *refusal) {
    if (!take_stored_answer(received, answer)) {
        spisor_remove_file_in_place(staging);
        return SPISOR_OUT_OF_MEMORY;
    }
    spisor_status moved = move_into_place(staging, order->destination, received->sha256);
    if (moved != SPISOR_OK) {
        spisor_remove_file_in_place(staging);
        release_get_answer_storage(answer);
        return moved == SPISOR_OUT_OF_MEMORY ? moved : refuse_unwritable(order->destination, refusal);
    }
    answer->outcome = RUNTIME_FETCH_GET_STORED;
    return SPISOR_OK;
}

static spisor_status settle(const fetch_order *order, const char *staging, const fetch_result *result,
                            runtime_fetch_get_answer *answer, spisor_refusal *refusal) {
    switch (result->received.outcome) {
    case DOWNLOAD_RECEIVED:
        return store(order, staging, &result->received, answer, refusal);
    case DOWNLOAD_NOT_MODIFIED:
        answer->outcome = RUNTIME_FETCH_GET_NOT_MODIFIED;
        return SPISOR_OK;
    case DOWNLOAD_OUT_OF_MEMORY:
        return SPISOR_OUT_OF_MEMORY;
    default:
        return refuse_answer(order, result, refusal);
    }
}

static spisor_status fetch(const fetch_order *order, runtime_fetch_get_answer *answer, spisor_refusal *refusal) {
    url_scheme scheme = scheme_of(order->url);
    if (scheme == SCHEME_REFUSED) {
        return refuse_scheme(order->url, refusal);
    }
    char *staging;
    spisor_status named = staging_path_of(order->destination, &staging);
    if (named != SPISOR_OK) {
        return named == SPISOR_OUT_OF_MEMORY ? named
                                             : refuse(refusal, "the system's random source gave nothing to name a "
                                                               "staging file by", "try again");
    }
    spisor_status made = make_parent(order->destination);
    if (made != SPISOR_OK) {
        spisor_memory_release(staging);
        return made == SPISOR_OUT_OF_MEMORY ? made : refuse_unwritable(order->destination, refusal);
    }
    fetch_result result;
    memset(&result, 0, sizeof result);
    result.received.size = sizeof result.received;
    transfer_repeating(order, scheme, staging, &result);
    spisor_status status = settle(order, staging, &result, answer, refusal);
    download_answer_release(&result.received);
    spisor_memory_release(staging);
    return status;
}

#define ARGUMENT_SHAPE SPISOR_SHAPE_THROUGH(runtime_fetch_get_argument, timeout_seconds)
#define ANSWER_SHAPE SPISOR_SHAPE_THROUGH(runtime_fetch_get_answer, storage)

spisor_status runtime_fetch_one_of_many(const runtime_fetch_get_argument *argument, download_cancel *stop,
                                        runtime_failing_servers *servers, runtime_fetch_get_answer *answer,
                                        spisor_refusal *refusal) {
    fetch_order order;
    spisor_status status;
    if (argument == NULL || !spisor_has_shape(argument->size, ARGUMENT_SHAPE) ||
        !SPISOR_IS_EMPTY_ANSWER(answer, ANSWER_SHAPE)) {
        return spisor_refuse_shape(refusal, "fetch's get");
    }
    status = read_order(argument, &order, refusal);
    order.stop = stop;
    order.servers = servers;
    return status == SPISOR_OK ? fetch(&order, answer, refusal) : status;
}

spisor_status runtime_fetch_stoppable(const runtime_fetch_get_argument *argument, download_cancel *stop,
                                      runtime_fetch_get_answer *answer, spisor_refusal *refusal) {
    return runtime_fetch_one_of_many(argument, stop, NULL, answer, refusal);
}

static spisor_status get(void *context, const runtime_fetch_get_argument *argument, runtime_fetch_get_answer *answer,
                         spisor_refusal *refusal) {
    (void)context;
    return runtime_fetch_stoppable(argument, NULL, answer, refusal);
}

static void release_answer(void *context, runtime_fetch_get_answer *answer) {
    (void)context;
    runtime_release_stored_answer(answer, ANSWER_SHAPE);
}

static const runtime_fetch_definition definition = {
    sizeof(runtime_fetch_definition), NULL, get, release_answer, spisor_release_refusal,
};

RUNTIME_DEFINITION_API const void *runtime_fetch_definition_of(void) {
    return &definition;
}
