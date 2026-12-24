#ifndef RUNTIME_TEST_RECORDED_HINTS_H
#define RUNTIME_TEST_RECORDED_HINTS_H

#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "cJSON.h"
#include "spisor/file.h"

/** What the active set under cache records, an empty object for none; the test's own reading of the file. */
static inline cJSON *recorded_set(const char *cache) {
    char path[4096];
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    snprintf(path, sizeof path, "%s/hosts/spisor-host.json", cache);
    uint8_t *bytes = spisor_read_file_reporting(path, &length, &outcome);
    cJSON *set = bytes == NULL ? NULL : cJSON_ParseWithLength((const char *)bytes, length);
    spisor_memory_release(bytes);
    return set != NULL ? set : cJSON_CreateObject();
}

static inline void write_recorded_set(const char *cache, const cJSON *set) {
    char path[4096];
    snprintf(path, sizeof path, "%s/hosts", cache);
    (void)spisor_make_directories(path);
    snprintf(path, sizeof path, "%s/hosts/spisor-host.json", cache);
    char *text = cJSON_PrintUnformatted(set);
    if (text != NULL) {
        (void)spisor_replace_file(path, (const uint8_t *)text, strlen(text));
    }
    cJSON_free(text);
}

/** {libraries, host?} as the set records it for host, NULL for none. */
static inline cJSON *recorded_hint(const char *cache, const char *host) {
    cJSON *set = recorded_set(cache);
    int own = strcmp(host, "spisor-host") == 0;
    const cJSON *member = own ? set : cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(set, "hosts"), host);
    cJSON *hint = cJSON_GetObjectItemCaseSensitive(member, "libraries") == NULL || (own && cJSON_GetObjectItemCaseSensitive(set, "host") == NULL)
                      ? NULL
                      : cJSON_CreateObject();
    static const char *const NAMES[] = {"libraries", "host"};
    for (size_t index = 0; hint != NULL && index < 2; index++) {
        const cJSON *value = cJSON_GetObjectItemCaseSensitive(member, NAMES[index]);
        if (value != NULL) {
            cJSON_AddItemToObject(hint, NAMES[index], cJSON_Duplicate(value, 1));
        }
    }
    cJSON_Delete(set);
    return hint;
}

static inline int has_hint(const char *cache, const char *host) {
    cJSON *hint = recorded_hint(cache, host);
    cJSON_Delete(hint);
    return hint != NULL;
}

static inline char *hint_text_of(const char *cache, const char *host) {
    cJSON *hint = recorded_hint(cache, host);
    char *text = hint == NULL ? NULL : cJSON_PrintUnformatted(hint);
    cJSON_Delete(hint);
    return text;
}

/** Has the set record json, {libraries, host?}, for host, leaving everything else in it. */
static inline void record_hint(const char *cache, const char *host, const char *json) {
    cJSON *set = recorded_set(cache);
    cJSON *hint = cJSON_Parse(json);
    if (strcmp(host, "spisor-host") == 0) {
        cJSON_DeleteItemFromObjectCaseSensitive(set, "libraries");
        cJSON_DeleteItemFromObjectCaseSensitive(set, "host");
        while (hint != NULL && hint->child != NULL) {
            cJSON *member = cJSON_DetachItemViaPointer(hint, hint->child);
            if (!cJSON_AddItemToObject(set, member->string, member)) {
                cJSON_Delete(member);
            }
        }
        cJSON_Delete(hint);
    } else {
        cJSON *hosts = cJSON_GetObjectItemCaseSensitive(set, "hosts");
        hosts = hosts != NULL ? hosts : cJSON_AddObjectToObject(set, "hosts");
        cJSON_DeleteItemFromObjectCaseSensitive(hosts, host);
        cJSON_AddItemToObject(hosts, host, hint);
        if (cJSON_GetObjectItemCaseSensitive(set, "libraries") == NULL) {
            cJSON_AddObjectToObject(set, "libraries");
        }
    }
    write_recorded_set(cache, set);
    cJSON_Delete(set);
}

#endif
