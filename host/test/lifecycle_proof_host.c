#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spisor/allocation.h"
#include "places.h"
#include "catalog_time.h"
#include "file_times.h"
#include "host_definition.h"
#include "spisor/json_write.h"
#include "json_members.h"

#if defined(_WIN32)
#include <windows.h>
#else
extern char **environ;
#endif

/**
 * A host written in C over runtime's services and nothing else, answering install, status, update and
 * remove by calling the services spisor-host's commands call, so the proof compares two thin callers of
 * one implementation.
 */
typedef struct proof_host {
    cJSON *environment;
    runtime_places_answer places;
    const char *state;
    const char *cache;
} proof_host;

#if defined(_WIN32)

static char *narrow_of(const wchar_t *wide, int units) {
    int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, units, NULL, 0, NULL, NULL);
    char *narrow = bytes <= 0 ? NULL : spisor_memory_allocate((size_t)bytes + 1);
    if (narrow != NULL) {
        WideCharToMultiByte(CP_UTF8, 0, wide, units, narrow, bytes, NULL, NULL);
        narrow[bytes] = 0;
    }
    return narrow;
}

static void add_variable(cJSON *environment, const wchar_t *entry) {
    const wchar_t *equals = entry[0] == L'=' ? NULL : wcschr(entry, L'=');
    char *name = equals == NULL ? NULL : narrow_of(entry, (int)(equals - entry));
    char *value = equals == NULL ? NULL : narrow_of(equals + 1, -1);
    if (name != NULL && value != NULL && !cJSON_HasObjectItem(environment, name)) {
        cJSON_AddStringToObject(environment, name, value);
    }
    spisor_memory_release(value);
    spisor_memory_release(name);
}

static cJSON *process_environment(void) {
    wchar_t *block = GetEnvironmentStringsW();
    cJSON *environment = cJSON_CreateObject();
    for (const wchar_t *entry = block; entry != NULL && entry[0] != 0; entry += wcslen(entry) + 1) {
        add_variable(environment, entry);
    }
    FreeEnvironmentStringsW(block);
    return environment;
}

#else

static cJSON *process_environment(void) {
    cJSON *environment = cJSON_CreateObject();
    for (char **entry = environ; *entry != NULL; entry++) {
        const char *equals = strchr(*entry, '=');
        if (equals == NULL || equals == *entry) {
            continue;
        }
        char *name = spisor_memory_allocate((size_t)(equals - *entry) + 1);
        memcpy(name, *entry, (size_t)(equals - *entry));
        name[equals - *entry] = 0;
        if (!cJSON_HasObjectItem(environment, name)) {
            cJSON_AddStringToObject(environment, name, equals + 1);
        }
        spisor_memory_release(name);
    }
    return environment;
}

#endif

static void print_json(const cJSON *value) {
    char *text = spisor_json_stringify_pretty(value);
    if (text != NULL) {
        fputs(text, stdout);
        fputs("\n", stdout);
    }
    spisor_memory_release(text);
}

/** Writes the refusal as spisor-host does and answers 1. */
static int refuse(cJSON *refusal) {
    const char *message = runtime_json_text(refusal, "message");
    const char *fix = runtime_json_text(refusal, "fix");
    fprintf(stderr, "%s\nfix: %s\n", message == NULL ? "lifecycle-proof-host ran out of memory" : message, fix == NULL ? "close other programs" : fix);
    cJSON_Delete(refusal);
    return 1;
}

static int open_host(proof_host *host, cJSON **refusal) {
    runtime_places_answer empty = SPISOR_INIT(runtime_places_answer);
    memset(host, 0, sizeof *host);
    host->places = empty;
    host->environment = process_environment();
    int resolved = host->environment != NULL && runtime_resolve_places_answer(host->environment, &host->places, refusal);
    host->state = host->places.state;
    host->cache = host->places.cache;
    return resolved;
}

static void close_host(proof_host *host) {
    const runtime_places_definition *places = runtime_places_definition_of();
    places->release_answer(places->context, &host->places);
    cJSON_Delete(host->environment);
}

static cJSON *refusal_of(const char *message, const char *fix) {
    cJSON *refusal = cJSON_CreateObject();
    cJSON_AddStringToObject(refusal, "message", message);
    cJSON_AddStringToObject(refusal, "fix", fix);
    return refusal;
}

static cJSON *ecosystem_sources(const char *catalog) {
    cJSON *sources = cJSON_CreateArray();
    cJSON *source = cJSON_CreateObject();
    cJSON_AddStringToObject(source, "kind", "local");
    cJSON_AddStringToObject(source, "path", catalog);
    cJSON_AddItemToArray(sources, source);
    return sources;
}

static cJSON *installed(const proof_host *host, const char *catalog, char **plugins, int plugin_count,
                        cJSON **refusal) {
    cJSON *sources = ecosystem_sources(catalog);
    cJSON *choices = cJSON_CreateObject();
    cJSON *requested = cJSON_CreateArray();
    for (int index = 0; index < plugin_count; index++) {
        cJSON_AddItemToArray(requested, cJSON_CreateString(plugins[index]));
    }
    host_ecosystem_call call = {host->places.portable, host->state, host->cache, host->environment, sources, choices,
                                requested, NULL};
    cJSON *report = host_install_ecosystem(&call, refusal);
    cJSON_Delete(requested);
    cJSON_Delete(choices);
    cJSON_Delete(sources);
    return report;
}

static int install(const proof_host *host, const char *catalog, char **plugins, int plugin_count) {
    cJSON *refusal = NULL;
    cJSON *report = installed(host, catalog, plugins, plugin_count, &refusal);
    if (report == NULL) {
        return refuse(refusal);
    }
    print_json(report);
    cJSON_Delete(report);
    return host_place_boot(host->cache, &refusal) ? 0 : refuse(refusal);
}

static int status(const proof_host *host) {
    cJSON *refusal = NULL;
    cJSON *listed = host_listing_of(host->state, &refusal);
    cJSON *installed = listed == NULL ? NULL : host_installed_of(host->cache, &refusal);
    cJSON *damaged = installed == NULL ? NULL : host_damaged_of(host->cache, &refusal);
    if (damaged == NULL) {
        cJSON_Delete(installed);
        cJSON_Delete(listed);
        return refuse(refusal);
    }
    cJSON_AddItemToObject(listed, "installed", installed);
    cJSON_AddItemToObject(listed, "damaged", damaged);
    print_json(listed);
    const cJSON *first = cJSON_GetArrayItem(damaged, 0);
    int code =
        first == NULL ? 0 : refuse(refusal_of(runtime_json_text(first, "detail"), runtime_json_text(first, "fix")));
    cJSON_Delete(listed);
    return code;
}

static int update(const proof_host *host, const char *catalog) {
    char now[RUNTIME_CATALOG_TIME_SIZE];
    runtime_catalog_format_time(runtime_now_milliseconds(), now);
    cJSON *refusal = NULL;
    cJSON *report = installed(host, catalog, NULL, 0, &refusal);
    cJSON *summary =
        report == NULL ? NULL : host_update_run(host->places.portable, host->state, host->cache, now, &refusal);
    cJSON_Delete(report);
    if (summary == NULL) {
        return refuse(refusal);
    }
    print_json(summary);
    int refused = cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(summary, "refused")) > 0;
    cJSON_Delete(summary);
    return refused ? refuse(refusal_of("not everything could be updated", "see refused above")) : 0;
}

static int remove_host(const proof_host *host, const char *id) {
    cJSON *refusal = NULL;
    cJSON *removed = host_removal_of(host->state, host->cache, id, &refusal);
    if (removed == NULL) {
        return refuse(refusal);
    }
    cJSON *swept = host_sweep_of(host->cache, host->state, &refusal);
    if (swept == NULL) {
        cJSON_Delete(removed);
        return refuse(refusal);
    }
    cJSON *summary = cJSON_CreateObject();
    cJSON_AddItemToObject(summary, "removed", removed);
    cJSON_AddItemToObject(summary, "swept", swept);
    print_json(summary);
    cJSON_Delete(summary);
    return 0;
}

static int answer(const proof_host *host, int count, char **arguments) {
    if (count >= 4 && strcmp(arguments[1], "install") == 0) {
        return install(host, arguments[2], arguments + 3, count - 3);
    }
    if (count == 2 && strcmp(arguments[1], "status") == 0) {
        return status(host);
    }
    if (count == 3 && strcmp(arguments[1], "update") == 0) {
        return update(host, arguments[2]);
    }
    if (count == 3 && strcmp(arguments[1], "remove") == 0) {
        return remove_host(host, arguments[2]);
    }
    fputs("usage: lifecycle-proof-host install <catalog> <plugin>... | status | update <catalog> | remove <id>\n",
          stderr);
    return 2;
}

static int run(int count, char **arguments) {
    proof_host host;
    cJSON *refusal = NULL;
    int code = open_host(&host, &refusal) ? answer(&host, count, arguments) : refuse(refusal);
    close_host(&host);
    return code;
}

#if defined(_WIN32)

int wmain(int count, wchar_t **wide) {
    char **arguments = spisor_memory_allocate_zeroed((size_t)count + 1, sizeof *arguments);
    for (int index = 0; index < count; index++) {
        arguments[index] = narrow_of(wide[index], -1);
    }
    int code = run(count, arguments);
    for (int index = 0; index < count; index++) {
        spisor_memory_release(arguments[index]);
    }
    spisor_memory_release(arguments);
    return code;
}

#else

int main(int count, char **arguments) {
    return run(count, arguments);
}

#endif
