#ifndef HOST_TEST_MANIFEST_FIXTURE_H
#define HOST_TEST_MANIFEST_FIXTURE_H

#include <stdio.h>

#include "install_fixture.h"

static inline void add_contracts_listed(cJSON *contracts, const cJSON *declared) {
    static const char *const SIDES[] = {"provides", "consumes"};
    size_t side;
    for (side = 0; side < sizeof SIDES / sizeof SIDES[0]; side++) {
        const cJSON *entry;
        cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(declared, SIDES[side])) {
            const char *id = cJSON_GetStringValue(cJSON_IsObject(entry) ? cJSON_GetObjectItemCaseSensitive(entry, "id") : entry);
            if (id != NULL && cJSON_GetObjectItemCaseSensitive(contracts, id) == NULL) {
                cJSON_AddNumberToObject(contracts, id, 1);
            }
        }
    }
}

/**
 * Writes a plugin's manifest into folder with its `contracts`, which a plugin's build writes: the one of its language and
 * each service and capability it lists, at revision 1 but for those the text states itself.
 */
static inline void write_manifest_in(const char *folder, const char *text) {
    cJSON *manifest = cJSON_Parse(text);
    cJSON *stated = cJSON_GetObjectItemCaseSensitive(manifest, "contracts");
    cJSON *contracts = stated != NULL || manifest == NULL ? stated : cJSON_AddObjectToObject(manifest, "contracts");
    char language[64];
    char *printed;
    CHECK(contracts != NULL);
    snprintf(language, sizeof language, "weivel.%s", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(manifest, "language")));
    cJSON_AddNumberToObject(contracts, language, 1);
    add_contracts_listed(contracts, cJSON_GetObjectItemCaseSensitive(manifest, "services"));
    add_contracts_listed(contracts, cJSON_GetObjectItemCaseSensitive(manifest, "capabilities"));
    printed = cJSON_PrintUnformatted(manifest);
    write_in(folder, "plugin.json", printed);
    cJSON_free(printed);
    cJSON_Delete(manifest);
}

#endif
