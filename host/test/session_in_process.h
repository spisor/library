#ifndef HOST_TEST_SESSION_IN_PROCESS_H
#define HOST_TEST_SESSION_IN_PROCESS_H

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "check.h"
#include "file_times.h"
#include "holders.h"
#include "launch_session.h"
#include "paths.h"
#include "processes_ready.h"
#include "runtime/places.h"
#include "runtime_testing_fixture.h"
#include "thread.h"

/**
 * @file
 * Lays a session a test opens in its own process, through launch_session.h, its layers records of processes the test
 * names. The loader is one of a home runtime-testing lays out, since a session begins with the list of what its settings
 * enable.
 */

#define FRONT "loader"
#define EXPORTER "loader.fixture-two"
#define FRONT_DOOR "{\"id\": \"door\", \"version\": \"1.0.0\", \"language\": \"c\", \"entry\": \"index.js\"}"

static const char *state;
static runtime_places_answer places;

static inline cJSON *parsed_json(const char *text) {
    cJSON *tree = cJSON_Parse(text);
    CHECK(tree != NULL);
    return tree;
}

/** Has identity's layer run as pid, held by this process. */
static inline void run_layer_as(const char *identity, double pid, const cJSON *session) {
    char *problem = NULL;
    char *path = runtime_holders_path(state, identity, ".json", &problem);
    double self = (double)current_process_id();
    runtime_holders_record record = {pid, runtime_now_milliseconds(), 5000, &self, 1, NAN, NULL, runtime_clock_milliseconds()};
    runtime_processes_publication publication = {state, identity, pid, NULL, NULL, NULL, 0, session, NULL, 0, 0};
    cJSON *refusal = NULL;
    CHECK(runtime_write_holders(path, &record) == SPISOR_OK);
    CHECK(runtime_processes_ready(&publication, &refusal));
    cJSON_Delete(refusal);
    spisor_memory_release(path);
}

static inline void run_layer(const char *identity, const cJSON *session) {
    run_layer_as(identity, (double)current_process_id(), session);
}

static inline void remove_wire(void) {
    char path[1200];
    snprintf(path, sizeof path, "%s/wire/%s.json", state, FRONT);
    remove(path);
}

/** Lays out the home of a loader named FRONT with one plugin, its places then in `places`. */
static inline laid_out lay_loader(spisor_value_tree *manifest, runtime_testing_install *install) {
    runtime_boot_library libraries[2];
    runtime_places_resolve_argument resolve = SPISOR_INIT(runtime_places_resolve_argument);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    const runtime_places_definition *service = (const runtime_places_definition *)runtime_places_definition_of();
    *manifest = tree_of(parsed_json(FRONT_DOOR));
    install->manifest = &manifest->root;
    install->entry_source = entry_source;
    install->settings = NULL;
    default_libraries(libraries);
    runtime_testing_home_argument argument = home_argument(base, install, 1, libraries);
    argument.host_id = FRONT;
    laid_out home = lay_out_argument(&argument);
    CHECK(home.status == SPISOR_OK);
    resolve.environment = home.answer.variables;
    resolve.environment_count = home.answer.variable_count;
    places.size = (uint32_t)sizeof places;
    CHECK(service->resolve(NULL, &resolve, &places, &refusal) == SPISOR_OK);
    service->release_refusal(NULL, &refusal);
    return home;
}

#endif
