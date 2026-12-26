#ifndef RUNTIME_TEST_PAGES_HOME_H
#define RUNTIME_TEST_PAGES_HOME_H

#include "catalog_call.h"
#include "json_members.h"
#include "places.h"
#include "runtime_testing_fixture.h"
#include "ui_session.h"

/**
 * @file
 * A home with invented plugins for a test of the pages, everything it reads and writes below the test's scratch folder,
 * its secrets in a file there.
 */

#define PAGES_LOADER "test-loader"
#define MOST_PLUGINS 4

typedef struct pages_home {
    laid_out laid;
    spisor_value_tree manifests[MOST_PLUGINS];
    runtime_testing_install installs[MOST_PLUGINS];
    cJSON *environment;
    cJSON *places;
    cJSON *session;
} pages_home;

static inline void pages_home_open(pages_home *home, const char *label, const char *const *manifests, size_t count) {
    runtime_boot_library libraries[2];
    runtime_testing_home_argument argument;
    cJSON *refusal = NULL;
    memset(home, 0, sizeof *home);
    start_parent(label);
    for (size_t index = 0; index < count; index++) {
        home->manifests[index] = tree_of(parsed(manifests[index]));
        home->installs[index].manifest = &home->manifests[index].root;
        home->installs[index].entry_source = entry_source;
    }
    default_libraries(libraries);
    argument = home_argument(base, home->installs, count, libraries);
    argument.host_id = PAGES_LOADER;
    home->laid = lay_out_argument(&argument);
    CHECK(home->laid.status == SPISOR_OK);
    home->environment = cJSON_CreateObject();
    for (size_t index = 0; index < home->laid.answer.variable_count; index++) {
        cJSON_AddStringToObject(home->environment, home->laid.answer.variables[index].name,
                                home->laid.answer.variables[index].value);
    }
    home->places = runtime_places_of_environment(home->environment, &refusal);
    CHECK(home->places != NULL && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(home->places, "forceFileStore")));
    home->session = runtime_ui_session(home->places, PAGES_LOADER, &refusal);
    CHECK(home->session != NULL);
    cJSON_Delete(refusal);
}

static inline const cJSON *pages_home_description(const pages_home *home, const char *plugin) {
    const cJSON *description;
    cJSON_ArrayForEach(description, cJSON_GetObjectItemCaseSensitive(home->session, "descriptions")) {
        if (strcmp(runtime_json_text(description, "id"), plugin) == 0) {
            return description;
        }
    }
    return NULL;
}

static inline void pages_home_close(pages_home *home) {
    cJSON_Delete(home->session);
    cJSON_Delete(home->places);
    cJSON_Delete(home->environment);
    release(&home->laid);
    for (size_t index = 0; index < MOST_PLUGINS; index++) {
        spisor_value_release(&home->manifests[index]);
    }
    finish_parent();
}

#endif
