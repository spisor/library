#include "install_report.h"
#include "allocation.h"

#include <stdlib.h>
#include <string.h>

#include "cache.h"
#include "refusal_json.h"
#include "install_support.h"
#include "json_service.h"
#include "json_members.h"

static const char *const REPORT_MEMBERS[] = {"installed", "cached", "unavailable", "enabled",
                                             "applications", "loaders", "missing"};

cJSON *runtime_install_new_report(void) {
    cJSON *report = cJSON_CreateObject();
    for (size_t index = 0; report != NULL && index < sizeof REPORT_MEMBERS / sizeof REPORT_MEMBERS[0]; index++) {
        if (cJSON_AddArrayToObject(report, REPORT_MEMBERS[index]) == NULL) {
            cJSON_Delete(report);
            report = NULL;
        }
    }
    return report;
}

static int is_reported(const cJSON *rows, const char *id, const char *message) {
    const cJSON *row;
    cJSON_ArrayForEach(row, rows) {
        if (strcmp(runtime_json_text(row, "id"), id) == 0 && strcmp(runtime_json_text(row, "message"), message) == 0) {
            return 1;
        }
    }
    return 0;
}

int runtime_install_report_unavailable(cJSON *report, const char *id, const char *message, const char *fix) {
    if (is_reported(cJSON_GetObjectItemCaseSensitive(report, "unavailable"), id, message)) {
        return 1;
    }
    cJSON *row = cJSON_CreateObject();
    if (row == NULL || cJSON_AddStringToObject(row, "id", id) == NULL ||
        cJSON_AddStringToObject(row, "message", message) == NULL || cJSON_AddStringToObject(row, "fix", fix) == NULL ||
        !cJSON_AddItemToArray(cJSON_GetObjectItemCaseSensitive(report, "unavailable"), row)) {
        cJSON_Delete(row);
        return 0;
    }
    return 1;
}

int runtime_install_report_refusal(cJSON *report, const char *id, cJSON *refusal) {
    int recorded = runtime_is_refusal(refusal) &&
                   runtime_install_report_unavailable(report, id, runtime_json_text(refusal, "message"),
                                                      runtime_json_text(refusal, "fix"));
    cJSON_Delete(refusal);
    return recorded;
}

static const cJSON *item_of(const cJSON *catalog, const char *id, const char *kind) {
    const cJSON *item = id == NULL ? NULL : cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(catalog, "items"), id);
    const char *item_kind = runtime_json_text(item, "kind");
    return item_kind != NULL && strcmp(item_kind, kind) == 0 ? item : NULL;
}

const char *runtime_install_target_version(const cJSON *catalog, const cJSON *target, const char *kind) {
    const cJSON *item = item_of(catalog, runtime_json_text(target, "id"), kind);
    const char *pin = runtime_json_text(target, "pin");
    return item == NULL ? NULL : pin != NULL ? pin : runtime_json_text(item, "latest");
}


static int record_installed(cJSON *report, const char *id, const char *version, const cJSON *answer) {
    if (cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(answer, "fetched")) == 0) {
        const char *parts[3] = {id, "@", version};
        char *name = spisor_joined_text(parts, 3);
        int added = name != NULL && runtime_install_add_text(cJSON_GetObjectItemCaseSensitive(report, "cached"), name);
        spisor_memory_release(name);
        return added;
    }
    cJSON *row = cJSON_CreateObject();
    if (row == NULL || cJSON_AddStringToObject(row, "id", id) == NULL ||
        cJSON_AddStringToObject(row, "version", version) == NULL ||
        !cJSON_AddItemToArray(cJSON_GetObjectItemCaseSensitive(report, "installed"), row)) {
        cJSON_Delete(row);
        return 0;
    }
    return 1;
}

static int record_absent(cJSON *report, const char *id, const char *kind) {
    const char *parts[4] = {"no catalog source lists a ", kind, " ", id};
    char *message = spisor_joined_text(parts, 4);
    int recorded = message != NULL &&
                   runtime_install_report_unavailable(report, id, message, "add a catalog source that lists it, or leave it out");
    spisor_memory_release(message);
    return recorded;
}

const char *runtime_install_item(const cJSON *catalog, const cJSON *target, const char *kind, const char *cache,
                                 const char *platform, download_cancel *stop, cJSON *report, int *out_of_memory) {
    const char *id = runtime_json_text(target, "id");
    const cJSON *item = item_of(catalog, id, kind);
    const char *version = runtime_install_target_version(catalog, target, kind);
    if (item == NULL || version == NULL) {
        *out_of_memory = id == NULL || !record_absent(report, id, kind);
        return NULL;
    }
    cJSON *refusal = NULL;
    runtime_cache_install_request request = {cache, id, item, version, platform, stop};
    cJSON *answer = runtime_cache_finish_installation(runtime_cache_install_storing(&request, &refusal), &refusal);
    if (answer == NULL) {
        *out_of_memory = !runtime_install_report_refusal(report, id, refusal);
        return NULL;
    }
    *out_of_memory = !record_installed(report, id, version, answer);
    cJSON_Delete(answer);
    return *out_of_memory ? NULL : version;
}

cJSON *runtime_install_target(const char *id) {
    cJSON *target = cJSON_CreateObject();
    if (target == NULL || cJSON_AddStringToObject(target, "id", id) == NULL) {
        cJSON_Delete(target);
        return NULL;
    }
    return target;
}
