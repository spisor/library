#ifndef HOST_TEST_NATIVE_HOST_FIXTURE_H
#define HOST_TEST_NATIVE_HOST_FIXTURE_H

#include "host_fixture.h"

/**
 * @file
 * An invented loader that is a program of its own, for an invented editor called Quill: a native host with a front
 * door, a plugin it requires, a library and the library that draws its pages. Its program is the fake application.
 */

#define QUILL_ID "quill-loader"
#define QUILL_LABEL "Quill"
#define QUILL_FRONT_DOOR "quill-proxy"
#define QUILL_PLUGIN "quill-notes"
#define QUILL_LIBRARY "quill-library"
#define QUILL_PAGES "quill-pages"
#define QUILL_MEMBERS                                                                                                 \
    "\"commands\": [\"quill\"], \"frontDoor\": \"" QUILL_FRONT_DOOR "\", \"requires\": [\"" QUILL_PLUGIN "\"], "      \
    "\"libraries\": [\"runtime\", \"" QUILL_LIBRARY "\"], \"pages\": \"" QUILL_PAGES "\""

static inline cJSON *listed_version(const install_base *base, const char *id, const char *version) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(base->items, id);
    return cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(item, "versions"), version);
}

/** Lists the native host id at version as list_native_manifest does, with the fake application as its program. */
static inline void list_native_host(install_base *base, const char *id, const char *version, const char *label,
                                    const char *members) {
    char key[256];
    snprintf(key, sizeof key, "%s/%s" EXECUTABLE_ENDING, runtime_platform_key(), id);
    list_native_manifest(base, id, version, label, members);
    cJSON *item = cJSON_GetObjectItemCaseSensitive(base->items, id);
    list_platform_copy(base, item, id, version, key, FAKE_APPLICATION_PATH);
}

/** spisor-host, the runtime and what a plugin of the fixture language needs. */
static inline void list_native_world(install_base *base) {
    list_native_spisor_host(base, "1.0.0");
    list_runtime_library(base);
    list_language_host(base, "fixture-one", "native", "1.0.0", "{\"entry\": \"program\", \"runtime\": \"native\"}");
    list_hinted_library(base);
}

/** The host of Quill at version, beside each item it names. */
static inline void list_quill(install_base *base, const char *version) {
    list_native_host(base, QUILL_ID, version, QUILL_LABEL, QUILL_MEMBERS);
    list_plugin(base, QUILL_FRONT_DOOR, "1.0.0", "fixture-one");
    list_plugin(base, QUILL_PLUGIN, "1.0.0", "fixture-one");
    list_library(base, QUILL_LIBRARY, "1.0.0");
    list_library(base, QUILL_PAGES, "1.0.0");
}

#endif
