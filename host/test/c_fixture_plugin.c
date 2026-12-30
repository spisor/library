/**
 * @file
 * A plugin written in C, built as a shared library on weivel/c's shared layer and run by weivel/c's host program:
 * each activation is appended to the file C_FIXTURE_ACTIVATIONS_VARIABLE names, and every service its manifest provides
 * is registered as methods offering `greet`, `fetch` and `fetch-routed`. `greet` answers "hello, <name>, from <import
 * name>", the name its arguments' `name` gives, or "hello from <import name>" without one. `fetch` GETs its arguments'
 * `url` through the `http` its scope offers it and answers the whole body as text, or fails with "refused: <detail>"
 * when the http refused. `fetch-routed` does the same naming its arguments' `key` as the request's route key, and with
 * a `limited` argument reports the response limited through the http before releasing it, answering the body followed
 * by a line `limited: <status>`, the status `limited` answered, as a provider judging a response limited does; with an
 * `again` argument it then GETs the url once more under the same route key and answers that body on a line after. The plugin whose import name C_FIXTURE_SLOW_VARIABLE names takes SLOW_ACTIVATION_MILLISECONDS to activate.
 */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <weivel/c/context.h>
#include <weivel/c/context/operations.h>
#include <weivel/c/host/entry.h>

#include "runtime/http.h"

#if defined(_WIN32)
#include <process.h>
#include <windows.h>
#define C_FIXTURE_EXPORT __declspec(dllexport)
#define process_id() _getpid()
#else
#include <time.h>
#include <unistd.h>
#define C_FIXTURE_EXPORT __attribute__((visibility("default")))
#define process_id() getpid()
#endif

/** The environment variable naming the file each activation appends "<import name> <pid>" to. */
#define C_FIXTURE_ACTIVATIONS_VARIABLE "SPISOR_FIXTURE_ACTIVATIONS"
#define C_FIXTURE_SLOW_VARIABLE "SPISOR_FIXTURE_SLOW_PLUGIN"
#define SLOW_ACTIVATION_MILLISECONDS 2000
#define MOST_ACTIVATIONS 8
#define OPERATION_COUNT 3
#define FETCH_DEADLINE_MILLISECONDS 20000
#define FETCH_IDLE_MILLISECONDS 10000

/** One activation of the plugin: its context, the methods it registered, and the import name they answer with. */
typedef struct activation {
    weivel_c_context *context;
    weivel_c_operation operations[OPERATION_COUNT];
    const weivel_c_operation *listed[OPERATION_COUNT];
    weivel_c_methods methods;
    char import_name[128];
} activation;

static activation *activations[MOST_ACTIVATIONS];

static int keep(activation *self) {
    for (size_t index = 0; index < MOST_ACTIVATIONS; index++) {
        if (activations[index] == NULL) {
            activations[index] = self;
            return 1;
        }
    }
    return 0;
}

static void pause_milliseconds(long milliseconds) {
#if defined(_WIN32)
    Sleep((DWORD)milliseconds);
#else
    struct timespec pause = {milliseconds / 1000, (milliseconds % 1000) * 1000000L};
    nanosleep(&pause, NULL);
#endif
}

static void hold_back_if_slow(const char *import_name) {
    const char *slow = getenv(C_FIXTURE_SLOW_VARIABLE);
    if (slow != NULL && strcmp(slow, import_name) == 0) {
        pause_milliseconds(SLOW_ACTIVATION_MILLISECONDS);
    }
}

static void record_activation(const char *import_name) {
    const char *path = getenv(C_FIXTURE_ACTIVATIONS_VARIABLE);
    FILE *file = path == NULL ? NULL : fopen(path, "ab");
    if (file != NULL) {
        fprintf(file, "%s %ld\n", import_name, (long)process_id());
        fclose(file);
    }
}

static const weivel_standard_value *text_member(const weivel_standard_value *record, const char *key) {
    if (record == NULL || record->kind != WEIVEL_STANDARD_VALUE_RECORD) {
        return NULL;
    }
    for (size_t index = 0; index < record->count; index++) {
        const weivel_standard_entry *entry = &record->entries[index];
        if (strlen(key) == entry->key_length && memcmp(entry->key, key, entry->key_length) == 0 &&
            entry->value.kind == WEIVEL_STANDARD_VALUE_TEXT) {
            return &entry->value;
        }
    }
    return NULL;
}

static void release_text(void *data, weivel_c_operation_answer *answer) {
    free(data);
    answer->result.text = NULL;
    answer->reason = NULL;
}

/** Answers `text`, a block of the plugin's that the answer's release frees. */
static weivel_c_status answer_text(weivel_c_operation_answer *answer, char *text) {
    if (text == NULL) {
        answer->reason = "out of memory";
        return WEIVEL_C_STATUS_OUT_OF_MEMORY;
    }
    answer->result.kind = WEIVEL_STANDARD_VALUE_TEXT;
    answer->result.text = text;
    answer->result.length = strlen(text);
    answer->release = release_text;
    answer->release_data = text;
    return WEIVEL_C_STATUS_OK;
}

static weivel_c_status greet(void *data, const weivel_standard_value *arguments, weivel_c_operation_answer *answer) {
    const activation *self = data;
    const weivel_standard_value *name = text_member(arguments, "name");
    size_t capacity = strlen(self->import_name) + (name == NULL ? 0 : name->length) + 32;
    char *text = malloc(capacity);
    if (text != NULL && name == NULL) {
        snprintf(text, capacity, "hello from %s", self->import_name);
    } else if (text != NULL) {
        snprintf(text, capacity, "hello, %.*s, from %s", (int)name->length, name->text, self->import_name);
    }
    return answer_text(answer, text);
}

static char *copy_of(const char *text, size_t length) {
    char *copy = malloc(length + 1);
    if (copy != NULL) {
        memcpy(copy, text, length);
        copy[length] = 0;
    }
    return copy;
}

#define REFUSED_PREFIX "refused: "

static char *refused_text(const spisor_refusal *refusal) {
    const char *detail = refusal->detail == NULL ? "no detail given" : refusal->detail;
    size_t capacity = strlen(detail) + 16;
    char *text = malloc(capacity);
    if (text != NULL) {
        snprintf(text, capacity, REFUSED_PREFIX "%s", detail);
    }
    return text;
}

/** Appends every chunk of the response to a new block, NULL with *refused set to why when a read was refused. */
static char *read_body(const runtime_http *http, const runtime_http_response *response, char **refused) {
    char *body = copy_of("", 0);
    size_t length = 0;
    spisor_status status = SPISOR_OK;
    while (body != NULL && status == SPISOR_OK) {
        runtime_http_chunk chunk = SPISOR_INIT(runtime_http_chunk);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        status = http->read(http->context, response->body, &chunk, &refusal);
        char *grown = status == SPISOR_OK ? realloc(body, length + chunk.length + 1) : body;
        if (grown == NULL || (status != SPISOR_OK && status != SPISOR_NONE)) {
            *refused = grown == NULL ? NULL : refused_text(&refusal);
            free(grown == NULL ? body : grown);
            grown = NULL;
        } else if (status == SPISOR_OK) {
            memcpy(grown + length, chunk.bytes, chunk.length);
            length += chunk.length;
            grown[length] = 0;
        }
        body = grown;
        http->release_chunk(http->context, &chunk);
        http->release_refusal(http->context, &refusal);
    }
    return body;
}

static const char *status_name(spisor_status status) {
    switch (status) {
    case SPISOR_OK:
        return "OK";
    case SPISOR_NONE:
        return "NONE";
    case SPISOR_MALFORMED:
        return "MALFORMED";
    case SPISOR_REFUSED:
        return "REFUSED";
    default:
        return "OUT_OF_MEMORY";
    }
}

/** Releases what an open answered: its headers, then its body. */
static void release_answer(const runtime_http *http, runtime_http_response *response) {
    runtime_http_body *body = response->body;
    http->release_response(http->context, response);
    http->release_body(http->context, body);
}

/** Reports the response limited and appends the line naming what `limited` answered; NULL out of memory. */
static char *report_limited(const runtime_http *http, const runtime_http_response *response, char *body) {
    const char *name = status_name(http->limited(http->context, response->body, NULL));
    size_t capacity = strlen(body) + strlen(name) + 16;
    char *reported = realloc(body, capacity);
    if (reported == NULL) {
        free(body);
        return NULL;
    }
    snprintf(reported + strlen(reported), capacity - strlen(reported), "\nlimited: %s", name);
    return reported;
}

/** What a GET asks: its url, its route key or NULL, and whether its response is then reported limited. */
typedef struct fetching {
    const char *url;
    const char *route_key;
    int limited;
} fetching;

/** GETs url through http: the whole body, or "refused: <detail>" when the http refused; NULL out of memory. */
static char *fetched(const runtime_http *http, const fetching *asked) {
    runtime_http_request request = SPISOR_INIT(runtime_http_request);
    runtime_http_response response = SPISOR_INIT(runtime_http_response);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    request.url = asked->url;
    request.route_key = asked->route_key;
    request.deadline_milliseconds = FETCH_DEADLINE_MILLISECONDS;
    request.idle_milliseconds = FETCH_IDLE_MILLISECONDS;
    char *refused = NULL;
    char *body = NULL;
    if (http->open(http->context, &request, &response, &refusal) == SPISOR_OK) {
        body = read_body(http, &response, &refused);
        if (body != NULL && asked->limited) {
            body = report_limited(http, &response, body);
        }
    } else {
        refused = refused_text(&refusal);
    }
    release_answer(http, &response);
    http->release_refusal(http->context, &refusal);
    return refused != NULL ? refused : body;
}

static weivel_c_status fail(weivel_c_operation_answer *answer, const char *reason) {
    answer->reason = reason;
    return WEIVEL_C_STATUS_FAILED;
}

/** `first`, a line break and `second`, both freed; a refusal of `second` stands alone, and NULL out of memory. */
static char *followed_by(char *first, char *second) {
    if (second == NULL || strncmp(second, REFUSED_PREFIX, strlen(REFUSED_PREFIX)) == 0) {
        free(first);
        return second;
    }
    size_t capacity = strlen(first) + strlen(second) + 2;
    char *both = malloc(capacity);
    if (both != NULL) {
        snprintf(both, capacity, "%s\n%s", first, second);
    }
    free(first);
    free(second);
    return both;
}

/** GETs the arguments' `url`, with the arguments' `key` as its route key when `routed`, reporting it limited as asked. */
static weivel_c_status fetch_as(const activation *self, const weivel_standard_value *arguments, int routed,
                                weivel_c_operation_answer *answer) {
    const weivel_standard_value *url = text_member(arguments, "url");
    const weivel_standard_value *key = routed ? text_member(arguments, "key") : NULL;
    void *service = NULL;
    if (url == NULL) {
        return fail(answer, "fetch needs a url");
    }
    if (weivel_c_context_get_service(self->context, RUNTIME_HTTP_SERVICE, &service, NULL) != WEIVEL_C_STATUS_OK) {
        return fail(answer, "the plugin's scope offers it no http");
    }
    char *target = copy_of(url->text, url->length);
    char *route_key = key == NULL ? NULL : copy_of(key->text, key->length);
    fetching asked = {target, route_key, routed && text_member(arguments, "limited") != NULL};
    char *text = target == NULL || (key != NULL && route_key == NULL) ? NULL : fetched(service, &asked);
    if (text != NULL && routed && text_member(arguments, "again") != NULL &&
        strncmp(text, REFUSED_PREFIX, strlen(REFUSED_PREFIX)) != 0) {
        asked.limited = 0;
        text = followed_by(text, fetched(service, &asked));
    }
    free(target);
    free(route_key);
    if (text != NULL && strncmp(text, REFUSED_PREFIX, strlen(REFUSED_PREFIX)) == 0) {
        answer->reason = text;
        answer->release = release_text;
        answer->release_data = text;
        return WEIVEL_C_STATUS_FAILED;
    }
    return answer_text(answer, text);
}

static weivel_c_status fetch(void *data, const weivel_standard_value *arguments, weivel_c_operation_answer *answer) {
    return fetch_as(data, arguments, 0, answer);
}

static weivel_c_status fetch_routed(void *data, const weivel_standard_value *arguments,
                                    weivel_c_operation_answer *answer) {
    return fetch_as(data, arguments, 1, answer);
}

static void describe_methods(activation *self) {
    static const char *const NAMES[OPERATION_COUNT] = {"greet", "fetch", "fetch-routed"};
    static const weivel_c_operation_function CALLS[OPERATION_COUNT] = {greet, fetch, fetch_routed};
    for (size_t index = 0; index < OPERATION_COUNT; index++) {
        self->operations[index].size = (uint32_t)sizeof self->operations[index];
        self->operations[index].name = NAMES[index];
        self->operations[index].call = CALLS[index];
        self->operations[index].data = self;
        self->listed[index] = &self->operations[index];
    }
    self->methods.size = (uint32_t)sizeof self->methods;
    self->methods.operations = self->listed;
    self->methods.count = OPERATION_COUNT;
}

static uint32_t activate(void *data, weivel_c_context *context, weivel_c_completion *completion, const char **reason) {
    (void)data;
    (void)completion;
    const weivel_manifest *manifest = NULL;
    if (weivel_c_context_manifest(context, &manifest) != WEIVEL_C_STATUS_OK || manifest == NULL) {
        *reason = "the plugin's manifest cannot be read from its context";
        return WEIVEL_C_ENTRY_FAILED;
    }
    activation *self = calloc(1, sizeof *self);
    if (self == NULL || !keep(self)) {
        free(self);
        *reason = "out of memory";
        return WEIVEL_C_ENTRY_FAILED;
    }
    self->context = context;
    snprintf(self->import_name, sizeof self->import_name, "%s", manifest->import_name);
    describe_methods(self);
    for (uint32_t index = 0; index < manifest->services.provides.count; index++) {
        const char *id = manifest->services.provides.items[index].id;
        if (weivel_c_context_register_methods(context, id, &self->methods, NULL, NULL, NULL) != WEIVEL_C_STATUS_OK) {
            *reason = "a service the manifest provides could not be registered";
            return WEIVEL_C_ENTRY_FAILED;
        }
    }
    hold_back_if_slow(self->import_name);
    record_activation(self->import_name);
    return WEIVEL_C_ENTRY_DONE;
}

static uint32_t deactivate(void *data, weivel_c_context *context, weivel_c_completion *completion,
                           const char **reason) {
    (void)data;
    (void)completion;
    (void)reason;
    for (size_t index = 0; index < MOST_ACTIVATIONS; index++) {
        if (activations[index] != NULL && activations[index]->context == context) {
            free(activations[index]);
            activations[index] = NULL;
        }
    }
    return WEIVEL_C_ENTRY_DONE;
}

C_FIXTURE_EXPORT weivel_c_status weivel_c_plugin_entry(weivel_c_entry *entry) {
    entry->activate = activate;
    entry->deactivate = deactivate;
    entry->data = NULL;
    return WEIVEL_C_STATUS_OK;
}
