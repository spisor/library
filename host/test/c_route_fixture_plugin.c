/**
 * @file
 * A route plugin written in C, built as c_fixture_plugin is: its activation reads its `proxies` setting, a list of
 * `http://host:port`, through its scope's config and registers a route through its scope's routes. The route answers
 * the first proxy for every request until it hears a limited outcome of a request through that proxy, and the second
 * from then on. Each step is appended as a line to the file C_FIXTURE_ACTIVATIONS_VARIABLE names: `<import name>
 * registered` once the route is registered, and at deactivation `<import name> unregistered OK` when routes ended it,
 * else `<import name> unregister answered <status>`, so a test sees the host's answer.
 */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <weivel/c/context.h>
#include <weivel/c/host/entry.h>

#include "runtime/routes.h"
#include "weivel/services.h"

#if defined(_WIN32)
#include <windows.h>
#define C_FIXTURE_EXPORT __declspec(dllexport)
#else
#include <pthread.h>
#define C_FIXTURE_EXPORT __attribute__((visibility("default")))
#endif

#define C_FIXTURE_ACTIVATIONS_VARIABLE "SPISOR_FIXTURE_ACTIVATIONS"
#define PROXY_COUNT 2
#define PROXY_BYTES 256

/** The one route of the process: its two proxies, whether the first was heard limited, and what guards that. */
typedef struct fixture_route {
    weivel_c_context *context;
    const runtime_routes *routes;
    char import_name[128];
    char proxies[PROXY_COUNT][PROXY_BYTES];
    int first_limited;
    runtime_route definition;
#if defined(_WIN32)
    SRWLOCK lock;
#else
    pthread_mutex_t lock;
#endif
} fixture_route;

static fixture_route *active;

static void take(fixture_route *self) {
#if defined(_WIN32)
    AcquireSRWLockExclusive(&self->lock);
#else
    pthread_mutex_lock(&self->lock);
#endif
}

static void give(fixture_route *self) {
#if defined(_WIN32)
    ReleaseSRWLockExclusive(&self->lock);
#else
    pthread_mutex_unlock(&self->lock);
#endif
}

static void record(const char *import_name, const char *step) {
    const char *path = getenv(C_FIXTURE_ACTIVATIONS_VARIABLE);
    FILE *file = path == NULL ? NULL : fopen(path, "ab");
    if (file != NULL) {
        fprintf(file, "%s %s\n", import_name, step);
        fclose(file);
    }
}

static spisor_status choose(void *context, const runtime_route_question *question, runtime_route_choice *choice,
                            spisor_refusal *refusal) {
    fixture_route *self = context;
    (void)question;
    (void)refusal;
    take(self);
    const char *proxy = self->proxies[self->first_limited ? 1 : 0];
    size_t length = strlen(proxy);
    char *copy = malloc(length + 1);
    if (copy != NULL) {
        memcpy(copy, proxy, length + 1);
    }
    give(self);
    if (copy == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    choice->proxy = copy;
    choice->storage = copy;
    return SPISOR_OK;
}

static spisor_status hear(void *context, const runtime_route_outcome *outcome) {
    fixture_route *self = context;
    take(self);
    if (outcome->kind == RUNTIME_ROUTE_LIMITED && outcome->proxy != NULL &&
        strcmp(outcome->proxy, self->proxies[0]) == 0) {
        self->first_limited = 1;
    }
    give(self);
    return SPISOR_OK;
}

static void release_choice(void *context, runtime_route_choice *choice) {
    (void)context;
    free(choice->storage);
    choice->proxy = NULL;
    choice->storage = NULL;
}

static void release_refusal(void *context, spisor_refusal *refusal) {
    (void)context;
    (void)refusal;
}

/** The two texts of the `proxies` setting, read whole through config; 0 when it holds fewer or cannot be read. */
static int read_proxies(weivel_c_context *context, fixture_route *self) {
    void *service = NULL;
    if (weivel_c_context_get_service(context, WEIVEL_STANDARD_SERVICE_CONFIG, &service, NULL) != WEIVEL_C_STATUS_OK) {
        return 0;
    }
    const weivel_standard_config *config = service;
    if (!WEIVEL_STANDARD_OFFERS(weivel_standard_config, config, get_tree)) {
        return 0;
    }
    weivel_standard_value_tree tree = WEIVEL_INIT(weivel_standard_value_tree);
    int read = 0;
    if (config->get_tree(config->context, "proxies", &tree, NULL) == WEIVEL_STATUS_OK &&
        tree.root.kind == WEIVEL_STANDARD_VALUE_LIST) {
        for (size_t index = 0; index < tree.root.count && read < PROXY_COUNT; index++) {
            const weivel_standard_value *element = &tree.root.items[index];
            if (element->kind == WEIVEL_STANDARD_VALUE_TEXT && element->length < PROXY_BYTES) {
                memcpy(self->proxies[read], element->text, element->length);
                self->proxies[read][element->length] = 0;
                read++;
            }
        }
        config->release_tree(config->context, &tree);
    }
    return read == PROXY_COUNT;
}

static void describe_route(fixture_route *self) {
    self->definition.size = (uint32_t)sizeof self->definition;
    self->definition.context = self;
    self->definition.choose = choose;
    self->definition.hear = hear;
    self->definition.release_choice = release_choice;
    self->definition.release_refusal = release_refusal;
#if defined(_WIN32)
    InitializeSRWLock(&self->lock);
#else
    pthread_mutex_init(&self->lock, NULL);
#endif
}

static int register_route(weivel_c_context *context, fixture_route *self) {
    void *service = NULL;
    if (weivel_c_context_get_service(context, RUNTIME_ROUTES_SERVICE, &service, NULL) != WEIVEL_C_STATUS_OK) {
        return 0;
    }
    self->routes = service;
    runtime_route_registration registration = SPISOR_INIT(runtime_route_registration);
    registration.route = &self->definition;
    return self->routes->register_route(self->routes->context, &registration, NULL) == SPISOR_OK;
}

static uint32_t activate(void *data, weivel_c_context *context, weivel_c_completion *completion, const char **reason) {
    (void)data;
    (void)completion;
    const weivel_manifest *manifest = NULL;
    fixture_route *self = calloc(1, sizeof *self);
    if (self == NULL || active != NULL ||
        weivel_c_context_manifest(context, &manifest) != WEIVEL_C_STATUS_OK || manifest == NULL) {
        free(self);
        *reason = "the route fixture cannot start";
        return WEIVEL_C_ENTRY_FAILED;
    }
    self->context = context;
    snprintf(self->import_name, sizeof self->import_name, "%s", manifest->import_name);
    describe_route(self);
    if (!read_proxies(context, self)) {
        free(self);
        *reason = "the route fixture's proxies setting does not list two proxies";
        return WEIVEL_C_ENTRY_FAILED;
    }
    if (!register_route(context, self)) {
        free(self);
        *reason = "the route fixture could not register its route";
        return WEIVEL_C_ENTRY_FAILED;
    }
    active = self;
    record(self->import_name, "registered");
    return WEIVEL_C_ENTRY_DONE;
}

static uint32_t deactivate(void *data, weivel_c_context *context, weivel_c_completion *completion,
                           const char **reason) {
    (void)data;
    (void)completion;
    (void)reason;
    fixture_route *self = active;
    if (self == NULL || self->context != context) {
        return WEIVEL_C_ENTRY_DONE;
    }
    spisor_status status = self->routes->unregister_route(self->routes->context, NULL);
    char step[64];
    if (status == SPISOR_OK) {
        snprintf(step, sizeof step, "unregistered OK");
    } else {
        snprintf(step, sizeof step, "unregister answered %d", (int)status);
    }
    record(self->import_name, step);
    active = NULL;
    if (status == SPISOR_OK) {
        free(self);
    }
    return WEIVEL_C_ENTRY_DONE;
}

C_FIXTURE_EXPORT weivel_c_status weivel_c_plugin_entry(weivel_c_entry *entry) {
    entry->activate = activate;
    entry->deactivate = deactivate;
    entry->data = NULL;
    return WEIVEL_C_STATUS_OK;
}
