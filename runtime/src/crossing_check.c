#include "crossing_check.h"
#include "allocation.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <weivel/contracts.h>
#include <weivel/wire_driver.h>

#include "json_members.h"
#include "node_json_file.h"
#include "session_wire.h"
#include "spisor/definition.h"
#include "thread.h"

#if defined(_WIN32)
#include <windows.h>

#include "wide_path.h"
#else
#include <dlfcn.h>
#endif

/** How long the exporters, ready before this runs, may take to list what they offer. */
#define LIST_MILLISECONDS 5000.0
#define NOT_OFFERED                                                                                               \
    "it offers none this layer can call, so the two layers hold different versions of the contract or no plugin " \
    "there provided it"
#define NOT_LISTED "it did not list what it offers in time"
#define NO_DRIVER "this layer could not open a connection"

typedef const char *(*text_getter)(void);

/**
 * One layer imported from: its connection, 0 for none, how far it came, and why it came no further, empty for none, own
 * where that is this process's doing.
 */
typedef struct checked_import {
    uint64_t connection;
    int own;
    int listed;
    int ended;
    char why[400];
} checked_import;

/** One capability to be imported from the import at `from`, and whether a provider there was mirrored with it. */
typedef struct checked_capability {
    size_t from;
    const char *capability;
    int offered;
} checked_capability;

typedef struct crossing_check {
    spisor_mutex lock;
    runtime_condition changed;
    weivel_standard_wire_driver *driver;
    checked_import *imports;
    size_t import_count;
    checked_capability *capabilities;
    size_t capability_count;
    weivel_standard_contracts **texts;
    size_t text_count;
} crossing_check;

#if defined(_WIN32)

static void *open_library(const char *path) {
    wchar_t *wide = spisor_wide_path(path);
    HMODULE module = wide == NULL ? NULL : LoadLibraryExW(wide, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    spisor_memory_release(wide);
    return (void *)module;
}

static text_getter getter_in(void *library, const char *symbol) {
    return (text_getter)(void (*)(void))GetProcAddress((HMODULE)library, symbol);
}

static void close_library(void *library) {
    FreeLibrary((HMODULE)library);
}

#else

static void *open_library(const char *path) {
    return dlopen(path, RTLD_NOW | RTLD_LOCAL);
}

/** @implNote Through a union, since ISO C converts no object pointer to a function's. */
static text_getter getter_in(void *library, const char *symbol) {
    union {
        void *object;
        text_getter function;
    } found;
    found.object = dlsym(library, symbol);
    return found.function;
}

static void close_library(void *library) {
    dlclose(library);
}

#endif

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static void say_why(checked_import *import, const char *why) {
    if (import->why[0] == 0) {
        snprintf(import->why, sizeof import->why, "%s", why == NULL || why[0] == 0 ? "no reason was given" : why);
    }
}

static checked_import *import_on(crossing_check *check, uint64_t connection) {
    for (size_t at = 0; at < check->import_count; at++) {
        if (check->imports[at].connection == connection) {
            return &check->imports[at];
        }
    }
    return NULL;
}

static void note_offered(crossing_check *check, const checked_import *import, const char *capability) {
    for (size_t at = 0; at < check->capability_count; at++) {
        checked_capability *each = &check->capabilities[at];
        if (&check->imports[each->from] == import && strcmp(each->capability, capability) == 0) {
            each->offered = 1;
        }
    }
}

/** @implNote Answered as refused, which forgets the mirror: this connection reads the list and calls nothing. */
static void on_mirror(void *context, uint64_t connection, uint64_t mirror, const char *import_name, const char *identity,
                      size_t count, const weivel_standard_wire_driver_capability *capabilities) {
    crossing_check *check = context;
    (void)import_name;
    (void)identity;
    spisor_mutex_lock(&check->lock);
    const checked_import *import = import_on(check, connection);
    for (size_t at = 0; import != NULL && at < count; at++) {
        note_offered(check, import, capabilities[at].capability);
    }
    spisor_mutex_unlock(&check->lock);
    weivel_standard_wire_driver_api()->mirrored(weivel_standard_wire_driver_engine(check->driver), mirror,
                                                WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_REFUSED);
}

static void on_listed(void *context, uint64_t connection, uint32_t providers) {
    crossing_check *check = context;
    (void)providers;
    spisor_mutex_lock(&check->lock);
    checked_import *import = import_on(check, connection);
    if (import != NULL) {
        import->listed = 1;
    }
    runtime_condition_wake_all(&check->changed);
    spisor_mutex_unlock(&check->lock);
}

static void on_ended(void *context, uint64_t connection, uint32_t why, const char *detail) {
    crossing_check *check = context;
    (void)why;
    spisor_mutex_lock(&check->lock);
    checked_import *import = import_on(check, connection);
    if (import != NULL) {
        import->ended = 1;
        if (!import->listed) {
            say_why(import, detail);
        }
    }
    runtime_condition_wake_all(&check->changed);
    spisor_mutex_unlock(&check->lock);
}

/** The arrays sized for crossings and filled with what is to be found; 0 when memory runs out. */
static int prepare_check(crossing_check *check, const cJSON *crossings, const cJSON *libraries) {
    const cJSON *imports = member(crossings, "imports");
    const cJSON *import;
    size_t wanted = 0;
    cJSON_ArrayForEach(import, imports) {
        wanted += (size_t)cJSON_GetArraySize(member(import, "capabilities"));
    }
    check->imports = spisor_memory_allocate_zeroed((size_t)cJSON_GetArraySize(imports) + 1, sizeof *check->imports);
    check->capabilities = spisor_memory_allocate_zeroed(wanted + 1, sizeof *check->capabilities);
    check->texts = spisor_memory_allocate_zeroed((size_t)cJSON_GetArraySize(libraries) + 1, sizeof *check->texts);
    if (check->imports == NULL || check->capabilities == NULL || check->texts == NULL) {
        return 0;
    }
    cJSON_ArrayForEach(import, imports) {
        const cJSON *capability;
        cJSON_ArrayForEach(capability, member(import, "capabilities")) {
            checked_capability each = {check->import_count, capability->valuestring, 0};
            check->capabilities[check->capability_count++] = each;
        }
        check->import_count++;
    }
    return 1;
}

static int makes_driver(crossing_check *check) {
    weivel_standard_wire_driver_callbacks callbacks = WEIVEL_INIT(weivel_standard_wire_driver_callbacks);
    weivel_standard_wire_driver_options options = WEIVEL_INIT(weivel_standard_wire_driver_options);
    callbacks.context = check;
    callbacks.mirror = on_mirror;
    callbacks.listed = on_listed;
    callbacks.ended = on_ended;
    options.callbacks = &callbacks;
    return weivel_standard_wire_driver_create(&options, &check->driver) == WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/**
 * Reads the text the library at binary carries, whose function is symbol, into contracts, which is left NULL for a
 * library that cannot be opened and for a text the standard refuses. @return 0 when memory runs out.
 */
static int read_text(const char *binary, const char *symbol, weivel_standard_contracts **contracts) {
    void *library = open_library(binary);
    text_getter getter = library == NULL ? NULL : getter_in(library, symbol);
    const char *text = getter == NULL ? NULL : getter();
    weivel_status read = text == NULL ? WEIVEL_STATUS_NONE
                                      : weivel_standard_read_contracts(text, strlen(text), contracts, NULL);
    if (library != NULL) {
        close_library(library);
    }
    return read != WEIVEL_STATUS_OUT_OF_MEMORY;
}

/** Hands the engine the contracts plugins provide by declaration; one it refuses is found not offered. */
static void hand_in_contracts(crossing_check *check, const weivel_standard_contracts *contracts,
                              const cJSON *declaration) {
    const weivel_standard_wire_engine_functions *api = weivel_standard_wire_driver_api();
    const cJSON *each;
    cJSON_ArrayForEach(each, member(declaration, "contracts")) {
        const char *capability = runtime_json_text(each, "capability");
        const weivel_standard_contract *contract = weivel_standard_contract_named(contracts, capability);
        if (contract != NULL) {
            api->contract(weivel_standard_wire_driver_engine(check->driver), capability, contract->description, NULL);
        }
    }
}

/** Hands in what one library publishes; 0 when memory runs out. */
static int takes_contracts_of(crossing_check *check, const cJSON *library) {
    int out_of_memory = 0;
    cJSON *declaration = runtime_read_node_json(runtime_json_text(library, "declaration"), &out_of_memory);
    const char *symbol = runtime_json_text(declaration, "describedBy");
    weivel_standard_contracts *contracts = NULL;
    if (symbol != NULL && cJSON_GetArraySize(member(declaration, "contracts")) > 0) {
        out_of_memory = !read_text(runtime_json_text(library, "binary"), symbol, &contracts);
    }
    if (contracts != NULL) {
        check->texts[check->text_count++] = contracts;
        hand_in_contracts(check, contracts, declaration);
    }
    cJSON_Delete(declaration);
    return !out_of_memory;
}

/** Hands in what every library publishes; 0 when memory runs out. */
static int takes_contracts(crossing_check *check, const cJSON *libraries) {
    const cJSON *library;
    cJSON_ArrayForEach(library, libraries) {
        if (!takes_contracts_of(check, library)) {
            return 0;
        }
    }
    return 1;
}

/** @implNote The lock is held across each connect, so no callback of a connection comes before its id is kept. */
static void connect_imports(crossing_check *check, const cJSON *crossings, const uint8_t *secret) {
    const cJSON *planned;
    size_t at = 0;
    cJSON_ArrayForEach(planned, member(crossings, "imports")) {
        checked_import *import = &check->imports[at++];
        weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
        uint64_t connection = 0;
        spisor_mutex_lock(&check->lock);
        weivel_standard_wire_engine_outcome connected =
            weivel_standard_wire_driver_connect(check->driver, runtime_json_text(planned, "endpoint"), secret,
                                                RUNTIME_SESSION_SECRET_BYTES, &connection, &refusal);
        if (connected == WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
            import->connection = connection;
        } else {
            import->ended = 1;
            import->own = connected == WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
            say_why(import, refusal.detail);
        }
        spisor_mutex_unlock(&check->lock);
        weivel_standard_refusal_release(&refusal);
    }
}

static int is_every_import_read(const crossing_check *check) {
    for (size_t at = 0; at < check->import_count; at++) {
        if (!check->imports[at].listed && !check->imports[at].ended) {
            return 0;
        }
    }
    return 1;
}

static void await_lists(crossing_check *check) {
    double until = runtime_clock_milliseconds() + LIST_MILLISECONDS;
    spisor_mutex_lock(&check->lock);
    while (!is_every_import_read(check) && runtime_clock_milliseconds() < until) {
        runtime_condition_wait_for(&check->changed, &check->lock, until - runtime_clock_milliseconds());
    }
    spisor_mutex_unlock(&check->lock);
}

static int lists(const cJSON *texts, const char *text) {
    const cJSON *each;
    cJSON_ArrayForEach(each, texts) {
        if (cJSON_IsString(each) && strcmp(each->valuestring, text) == 0) {
            return 1;
        }
    }
    return 0;
}

static int add_missing(cJSON *missing, const checked_import *import, const checked_capability *capability,
                       const cJSON *planned) {
    const char *why = import->why[0] != 0 ? import->why : import->listed ? NOT_OFFERED : NOT_LISTED;
    cJSON *each = cJSON_CreateObject();
    int added = each != NULL && cJSON_AddStringToObject(each, "layer", runtime_json_text(planned, "layer")) != NULL &&
                cJSON_AddStringToObject(each, "capability", capability->capability) != NULL &&
                cJSON_AddBoolToObject(each, "required", lists(member(planned, "required"), capability->capability)) !=
                    NULL &&
                cJSON_AddBoolToObject(each, "unreached", !import->listed) != NULL &&
                cJSON_AddBoolToObject(each, "own", import->own) != NULL &&
                cJSON_AddStringToObject(each, "why", why) != NULL && cJSON_AddItemToArray(missing, each);
    if (!added) {
        cJSON_Delete(each);
    }
    return added;
}

static cJSON *missing_of(const crossing_check *check, const cJSON *crossings) {
    cJSON *missing = cJSON_CreateArray();
    for (size_t at = 0; missing != NULL && at < check->capability_count; at++) {
        const checked_capability *each = &check->capabilities[at];
        if (!each->offered && !add_missing(missing, &check->imports[each->from], each,
                                           cJSON_GetArrayItem(member(crossings, "imports"), (int)each->from))) {
            cJSON_Delete(missing);
            missing = NULL;
        }
    }
    return missing;
}

/** Reads what each layer offers; 0 when memory runs out. */
static int reads_offers(crossing_check *check, const cJSON *crossings, const cJSON *libraries) {
    uint8_t secret[RUNTIME_SESSION_SECRET_BYTES];
    if (!makes_driver(check)) {
        for (size_t at = 0; at < check->import_count; at++) {
            check->imports[at].own = 1;
            say_why(&check->imports[at], NO_DRIVER);
        }
        return 1;
    }
    int read = takes_contracts(check, libraries) &&
               runtime_session_secret(runtime_json_text(crossings, "secret"), secret);
    if (read) {
        connect_imports(check, crossings, secret);
        await_lists(check);
    }
    spisor_overwrite(secret, sizeof secret);
    return read;
}

/** @implNote The driver goes first: it reads the descriptions of the texts until it is destroyed. */
static void finish_check(crossing_check *check) {
    weivel_standard_wire_driver_destroy(check->driver);
    for (size_t at = 0; at < check->text_count; at++) {
        weivel_standard_contracts_release(check->texts[at]);
    }
    runtime_condition_destroy(&check->changed);
    spisor_memory_release(check->texts);
    spisor_memory_release(check->capabilities);
    spisor_memory_release(check->imports);
}

cJSON *runtime_missing_crossings(const cJSON *crossings, const cJSON *libraries) {
    crossing_check check = {.lock = SPISOR_MUTEX_INIT};
    runtime_condition_init(&check.changed);
    cJSON *missing = prepare_check(&check, crossings, libraries) && reads_offers(&check, crossings, libraries)
                         ? missing_of(&check, crossings)
                         : NULL;
    finish_check(&check);
    return missing;
}
