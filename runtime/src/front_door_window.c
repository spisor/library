#include "front_door_window.h"

#include <string.h>

#include "allocation.h"
#include "cache_refusal.h"
#include "download/fetch.h"
#include "json_members.h"

#define LISTING_DEADLINE_MILLISECONDS 10000
#define LISTING_BYTE_LIMIT (8u * 1024u * 1024u)

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

/** Adds one warning, `subject` then `problem`, that ends in the variable to set by hand; 0 when memory runs out. */
static int warn(cJSON *warnings, const cJSON *declared, const char *subject, const char *problem) {
    const char *variable = runtime_json_text(declared, "variable");
    const char *parts[5] = {subject, problem, ", so set ", variable == NULL ? "" : variable, " to its context window yourself"};
    char *warning = runtime_cache_text(parts, 5);
    int added = warning != NULL && cJSON_AddItemToArray(warnings, cJSON_CreateString(warning));
    spisor_memory_release(warning);
    return added;
}

/** The JSON a GET of url answers with a 2xx, or NULL. */
static cJSON *answered_json(const char *url) {
    download_request request;
    download_answer answer;
    cJSON *json = NULL;
    memset(&request, 0, sizeof request);
    memset(&answer, 0, sizeof answer);
    request.size = sizeof request;
    answer.size = sizeof answer;
    request.url = url;
    request.deadline_milliseconds = LISTING_DEADLINE_MILLISECONDS;
    request.limited = 1;
    request.byte_limit = LISTING_BYTE_LIMIT;
    download_fetch_into_memory(&request, &answer);
    if (answer.outcome == DOWNLOAD_RECEIVED && answer.body != NULL) {
        json = cJSON_ParseWithLength((const char *)answer.body, (size_t)answer.bytes);
    }
    download_answer_release(&answer);
    return json;
}

/** The window the listing holds for the model id, 0 for none. */
static double listed_window(const cJSON *listing, const char *id, const char *window_member) {
    const cJSON *model;
    cJSON_ArrayForEach(model, member(listing, "data")) {
        const char *listed = runtime_json_text(model, "id");
        if (listed != NULL && strcmp(listed, id) == 0) {
            const cJSON *window = member(model, window_member);
            return cJSON_IsNumber(window) && window->valuedouble >= 1 ? window->valuedouble : 0;
        }
    }
    return 0;
}

static int smallest_listed(const cJSON *listing, const cJSON *declared, const cJSON *mapped, double *window,
                           cJSON *warnings) {
    const cJSON *id;
    cJSON_ArrayForEach(id, mapped) {
        double listed = listed_window(listing, id->valuestring, runtime_json_text(declared, "member"));
        if (listed == 0) {
            if (!warn(warnings, declared, id->valuestring, " is mapped, but no provider says how large its context is")) {
                return 0;
            }
        } else if (*window == 0 || listed < *window) {
            *window = listed;
        }
    }
    return 1;
}

int runtime_front_door_window(const char *base_url, const cJSON *declared, const cJSON *mapped, double *window,
                              cJSON *warnings) {
    const char *parts[2] = {base_url, runtime_json_text(declared, "listing")};
    char *url = runtime_cache_text(parts, 2);
    cJSON *listing = url == NULL ? NULL : answered_json(url);
    int answered;
    *window = 0;
    if (url == NULL) {
        return 0;
    }
    answered = listing == NULL ? warn(warnings, declared, url, " did not list the models")
                               : smallest_listed(listing, declared, mapped, window, warnings);
    cJSON_Delete(listing);
    spisor_memory_release(url);
    return answered;
}
