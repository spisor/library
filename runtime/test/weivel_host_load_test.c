#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <weivel/c/host.h>
#include <weivel/c/host/library.h>
#include <weivel/c/standard.h>
#include <weivel/library.h>
#include <weivel/scope.h>

#include "check.h"
#include "declaration_file.h"
#include "runtime/paths.h"

/**
 * @file
 * Loads the built shared runtime as a weivel host loads a C library: reads `runtime/library.json` with the standard,
 * hands it to `weivel/c`'s host on the pinned core, which has the text runtime carries read by the standard and holds
 * the declaration and every definition to it before it registers anything, resolves `paths` as that host's own context gets a service, and
 * calls `resolve` through the very definition the host registered, then `weivel.scope`'s `open` the same way.
 */

#if defined(_WIN32)
#define TEST_HOME "C:\\h"
#define TEST_REPOS "C:\\h\\repos"
#define TEST_CONFIG "C:\\h\\config"
#else
#define TEST_HOME "/h"
#define TEST_REPOS "/h/repos"
#define TEST_CONFIG "/h/config"
#endif

static int read_library(weivel_standard_library *library) {
    size_t length = 0;
    char *text = read_test_file(RUNTIME_DECLARATION_PATH, &length);
    weivel_status status;
    CHECK(text != NULL);
    if (text == NULL) {
        return 0;
    }
    status = weivel_standard_read_library(text, length, library, NULL);
    free(text);
    CHECK(status == WEIVEL_STATUS_OK);
    return status == WEIVEL_STATUS_OK;
}

static weivel_c_host *create_host(void) {
    const weivel_c_contracts_reader reader = weivel_c_standard_contracts_reader();
    weivel_c_host_options options = WEIVEL_INIT(weivel_c_host_options);
    weivel_c_core_load_failure failure = WEIVEL_INIT(weivel_c_core_load_failure);
    weivel_c_host *host = NULL;
    options.core_path = WEIVEL_CORE_PATH;
    options.contracts_reader = reader;
    CHECK(weivel_c_host_create(&options, &host, &failure) == WEIVEL_C_STATUS_OK && host != NULL);
    return host;
}

/** The library loaded, NULL when the host refused it. */
static weivel_c_library *load_runtime(weivel_c_host *host, const weivel_standard_library *declaration) {
    weivel_c_library *library = NULL;
    weivel_c_library_load_failure failure = WEIVEL_INIT(weivel_c_library_load_failure);
    weivel_c_status status = weivel_c_host_load_library(host, RUNTIME_LIBRARY_PATH, declaration, &library, &failure,
                                                        NULL);
    if (status != WEIVEL_C_STATUS_OK) {
        fprintf(stderr, "the host did not load %s: status %d, missing %s, missing table of %s, refused text %s\n",
                RUNTIME_LIBRARY_PATH, (int)status, failure.missing_symbol == NULL ? "-" : failure.missing_symbol,
                failure.missing_table == NULL ? "-" : failure.missing_table,
                failure.refused_text == NULL ? "-" : failure.refused_text);
        check_failures++;
    }
    return library;
}

/** A service runtime keeps for its host, which no plugin's context gets. */
static const void *host_only_service_of(weivel_c_host *host, weivel_c_library *library, const char *id) {
    weivel_c_context *context = NULL;
    void *offered = NULL;
    const void *kept = NULL;
    CHECK(weivel_c_host_context(host, &context) == WEIVEL_C_STATUS_OK);
    CHECK(weivel_c_context_get_service(context, id, &offered, NULL) == WEIVEL_C_STATUS_NONE && offered == NULL);
    CHECK(weivel_c_library_definition(library, id, &kept) == WEIVEL_C_STATUS_OK);
    return kept;
}

/** No host program started runtime's host, so the scope the host registered refuses, as its own rules say. */
static void open_through(const weivel_standard_scopes *scopes) {
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    CHECK(scopes->size >= sizeof(weivel_standard_scopes));
    CHECK(scopes->open(scopes->context, RUNTIME_DECLARATION_PATH, &scope, &refusal) == WEIVEL_STATUS_REFUSED);
    CHECK(refusal.detail != NULL && strstr(refusal.detail, "no host is started") != NULL && scope.storage == NULL);
    scopes->release_refusal(scopes->context, &refusal);
    CHECK(refusal.storage == NULL);
}

static void resolve_through(const runtime_paths_definition *paths) {
    runtime_paths_resolve_argument argument = SPISOR_INIT(runtime_paths_resolve_argument);
    runtime_paths_answer answer = SPISOR_INIT(runtime_paths_answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    CHECK(paths->size >= sizeof(runtime_paths_definition));
    argument.home = TEST_HOME;
    CHECK(paths->resolve(paths->context, &argument, &answer, &refusal) == SPISOR_OK);
    check_text(answer.home, TEST_HOME, "home");
    check_text(answer.repos, TEST_REPOS, "repos");
    check_text(answer.config, TEST_CONFIG, "config");
    CHECK(answer.portable == NULL && answer.plugin_cache == NULL && refusal.storage == NULL);
    paths->release_answer(paths->context, &answer);
    paths->release_refusal(paths->context, &refusal);
    CHECK(answer.storage == NULL);
}

static void destroy_host(weivel_c_host *host) {
    uint32_t finished = 0;
    CHECK(weivel_c_host_destroy(host, &finished) == WEIVEL_C_STATUS_OK && finished == 1);
    CHECK(weivel_c_host_free(host) == WEIVEL_C_STATUS_OK);
}

static void runtime_answers_through_the_definitions_the_host_registered(void) {
    weivel_standard_library declaration = WEIVEL_INIT(weivel_standard_library);
    weivel_c_host *host;
    weivel_c_library *library;
    const runtime_paths_definition *paths;
    const weivel_standard_scopes *scopes;
    if (!read_library(&declaration)) {
        return;
    }
    host = create_host();
    library = host == NULL ? NULL : load_runtime(host, &declaration);
    if (library != NULL) {
        paths = host_only_service_of(host, library, "paths");
        CHECK(paths != NULL);
        if (paths != NULL) {
            resolve_through(paths);
        }
        scopes = host_only_service_of(host, library, WEIVEL_STANDARD_SERVICE_SCOPE);
        CHECK(scopes != NULL);
        if (scopes != NULL) {
            open_through(scopes);
        }
    }
    if (host != NULL) {
        destroy_host(host);
    }
    weivel_standard_library_release(&declaration);
}

int main(void) {
    runtime_answers_through_the_definitions_the_host_registered();
    return check_summary("weivel_host_load_test");
}
