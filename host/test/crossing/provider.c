/**
 * @file
 * The C provider of `crossing.words`: every call and release it hears is appended to the file ACTIVATIONS_VARIABLE
 * names, as a line beginning "provider ", so the proof reads what crossed from the provider's own side.
 */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>

#include <weivel/c/context.h>
#include <weivel/c/host/entry.h>

#include "contract.h"
#include "spisor/allocation.h"
#include "spisor/definition.h"
#include "spisor/mutex.h"

#if defined(_WIN32)
#include <windows.h>
#define PROVIDER_EXPORT __declspec(dllexport)
#else
#include <time.h>
#define PROVIDER_EXPORT __attribute__((visibility("default")))
#endif

#define ACTIVATIONS_VARIABLE "SPISOR_FIXTURE_ACTIVATIONS"
#define CAPABILITY "crossing.words"
#define GREETING_FORMAT "hello, %s, from C"
#define WAIT_POLL_MILLISECONDS 10

struct crossing_stream {
    crossing_stream *following;
    uint32_t token;
    uint32_t length;
    uint32_t ends;
    uint32_t read;
    int cancelled;
};

/** Every open stream, under the lock with each one's `cancelled`. */
static crossing_stream *streams;
static spisor_mutex streams_lock = SPISOR_MUTEX_INIT;

/**
 * Adds a line to what the consumer's process writes to as well.
 *
 * @implNote On Windows not through fopen, whose append seeks to the end and then writes, so it writes over a line the
 * other process added in between.
 */
static void heard(const char *what, unsigned number) {
    const char *path = getenv(ACTIVATIONS_VARIABLE);
    char line[256];
    int length = snprintf(line, sizeof line, "provider %s %u\n", what, number);
#if defined(_WIN32)
    DWORD written = 0;
    HANDLE file = path == NULL ? INVALID_HANDLE_VALUE
                               : CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                             OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE) {
        WriteFile(file, line, (DWORD)length, &written, NULL);
        CloseHandle(file);
    }
#else
    FILE *file = path == NULL ? NULL : fopen(path, "ab");
    if (file != NULL) {
        fwrite(line, 1, (size_t)length, file);
        fclose(file);
    }
#endif
}

static void pause_briefly(void) {
#if defined(_WIN32)
    Sleep(WAIT_POLL_MILLISECONDS);
#else
    struct timespec pause = {0, WAIT_POLL_MILLISECONDS * 1000000L};
    nanosleep(&pause, NULL);
#endif
}

static spisor_status greet(void *context, const char *name, crossing_greeting *greeting, spisor_refusal *refusal) {
    (void)context;
    if (name == NULL || greeting == NULL) {
        return SPISOR_MALFORMED;
    }
    if (name[0] == 0) {
        return spisor_refuse(refusal, "nobody is named", "name who to greet");
    }
    int length = snprintf(NULL, 0, GREETING_FORMAT, name);
    char *text = spisor_memory_allocate((size_t)length + 1);
    if (text == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    snprintf(text, (size_t)length + 1, GREETING_FORMAT, name);
    greeting->text = text;
    greeting->storage = text;
    return SPISOR_OK;
}

static void release_greeting(void *context, crossing_greeting *greeting) {
    (void)context;
    if (greeting != NULL && greeting->storage != NULL) {
        spisor_memory_release(greeting->storage);
        greeting->text = NULL;
        greeting->storage = NULL;
        heard("released a greeting", 1);
    }
}

static spisor_status open_stream(void *context, uint32_t token, uint32_t length, uint32_t ends,
                                 crossing_stream **stream) {
    (void)context;
    if (stream == NULL) {
        return SPISOR_MALFORMED;
    }
    crossing_stream *opened = spisor_memory_allocate_zeroed(1, sizeof *opened);
    if (opened == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    opened->token = token;
    opened->length = length;
    opened->ends = ends;
    spisor_mutex_lock(&streams_lock);
    opened->following = streams;
    streams = opened;
    spisor_mutex_unlock(&streams_lock);
    *stream = opened;
    return SPISOR_OK;
}

static int is_cancelled(const crossing_stream *stream) {
    spisor_mutex_lock(&streams_lock);
    int cancelled = stream->cancelled;
    spisor_mutex_unlock(&streams_lock);
    return cancelled;
}

static void wait_for_a_cancel(const crossing_stream *stream) {
    heard("waits on stream", stream->token);
    while (!is_cancelled(stream)) {
        pause_briefly();
    }
}

static spisor_status next(void *context, crossing_stream *stream, uint32_t *word, spisor_refusal *refusal) {
    (void)context;
    if (stream == NULL || word == NULL) {
        return SPISOR_MALFORMED;
    }
    if (stream->read == stream->length && stream->ends) {
        return SPISOR_NONE;
    }
    if (stream->read == stream->length) {
        wait_for_a_cancel(stream);
    }
    if (is_cancelled(stream)) {
        return spisor_refuse(refusal, "the stream was cancelled", "open another");
    }
    *word = ++stream->read;
    return SPISOR_OK;
}

static void release_stream(void *context, crossing_stream *stream) {
    (void)context;
    if (stream == NULL) {
        return;
    }
    spisor_mutex_lock(&streams_lock);
    crossing_stream **link = &streams;
    while (*link != NULL && *link != stream) {
        link = &(*link)->following;
    }
    if (*link != NULL) {
        *link = stream->following;
    }
    spisor_mutex_unlock(&streams_lock);
    heard("released stream", stream->token);
    spisor_memory_release(stream);
}

/** Cancels the stream of token, or every stream when token is NULL. */
static void cancel_streams(const uint32_t *token) {
    spisor_mutex_lock(&streams_lock);
    for (crossing_stream *stream = streams; stream != NULL; stream = stream->following) {
        stream->cancelled = stream->cancelled || token == NULL || stream->token == *token;
    }
    spisor_mutex_unlock(&streams_lock);
}

static spisor_status cancel(void *context, uint32_t token) {
    (void)context;
    cancel_streams(&token);
    heard("cancelled stream", token);
    return SPISOR_OK;
}

static void release_refusal(void *context, spisor_refusal *refusal) {
    (void)context;
    spisor_refusal_release(refusal);
}

static crossing_words_definition words = {
    .size = (uint32_t)sizeof words,
    .greet = greet,
    .open = open_stream,
    .next = next,
    .cancel = cancel,
    .release_greeting = release_greeting,
    .release_stream = release_stream,
    .release_refusal = release_refusal,
};

static uint32_t activate(void *data, weivel_c_context *context, weivel_c_completion *completion, const char **reason) {
    (void)data;
    (void)completion;
    if (weivel_c_context_provide_capability(context, CAPABILITY, &words, NULL, NULL) != WEIVEL_C_STATUS_OK) {
        *reason = CAPABILITY " could not be provided";
        return WEIVEL_C_ENTRY_FAILED;
    }
    return WEIVEL_C_ENTRY_DONE;
}

static uint32_t deactivate(void *data, weivel_c_context *context, weivel_c_completion *completion,
                           const char **reason) {
    (void)data;
    (void)context;
    (void)completion;
    (void)reason;
    cancel_streams(NULL);
    return WEIVEL_C_ENTRY_DONE;
}

PROVIDER_EXPORT weivel_c_status weivel_c_plugin_entry(weivel_c_entry *entry) {
    entry->activate = activate;
    entry->deactivate = deactivate;
    entry->data = NULL;
    return WEIVEL_C_STATUS_OK;
}
