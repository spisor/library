#include "front_door_window.h"

#include <stdio.h>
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

static double count_of(const cJSON *object, const char *name) {
    const cJSON *count = member(object, name);
    return cJSON_IsNumber(count) && count->valuedouble >= 1 ? count->valuedouble : 0;
}

/**
 * Adds one warning, `subject` then `problem`, that tells the assumed window and where to state the real one; 0 when memory
 * runs out.
 */
static int warn(cJSON *warnings, const cJSON *declared, const char *subject, const char *problem) {
    char assumed[32];
    const char *parts[8] = {subject, problem, ", so a context of ", assumed, " tokens is assumed: state the real one ",
                            runtime_json_text(declared, "stateAs"), ", or set ", runtime_json_text(declared, "variable")};
    char *warning;
    int added;
    snprintf(assumed, sizeof assumed, "%.0f", count_of(declared, "assumed"));
    warning = runtime_cache_text(parts, 8);
    added = warning != NULL && cJSON_AddItemToArray(warnings, cJSON_CreateString(warning));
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

static double listed_count(const cJSON *model, const cJSON *declared) {
    return count_of(model, runtime_json_text(declared, "member"));
}

/** The entry the listing holds for the model id, NULL for none. */
static const cJSON *listed_model(const cJSON *listing, const char *id) {
    const cJSON *model;
    cJSON_ArrayForEach(model, member(listing, "data")) {
        const char *listed = runtime_json_text(model, "id");
        if (listed != NULL && strcmp(listed, id) == 0) {
            return model;
        }
    }
    return NULL;
}

/** The smallest of the mapped models, one the listing, NULL for none read, holds no window for counted with the assumed one. */
static int smallest_listed(const cJSON *listing, const cJSON *declared, const cJSON *mapped,
                           runtime_smallest_model *smallest, cJSON *warnings) {
    const cJSON *id;
    cJSON_ArrayForEach(id, mapped) {
        const cJSON *model = listed_model(listing, id->valuestring);
        double window = listed_count(model, declared);
        if (window == 0 && listing != NULL &&
            !warn(warnings, declared, id->valuestring, " is mapped, but no provider says how large its context is")) {
            return 0;
        }
        window = window == 0 ? count_of(declared, "assumed") : window;
        if (smallest->id == NULL || window < smallest->window) {
            *smallest = (runtime_smallest_model){id->valuestring, window, listed_count(model, member(declared, "output"))};
        }
    }
    return 1;
}

int runtime_front_door_window(const char *base_url, const cJSON *declared, const cJSON *mapped,
                              runtime_smallest_model *smallest, cJSON *warnings) {
    const char *parts[2] = {base_url, runtime_json_text(declared, "listing")};
    char *url = runtime_cache_text(parts, 2);
    cJSON *listing = url == NULL ? NULL : answered_json(url);
    int answered;
    *smallest = (runtime_smallest_model){NULL, 0, 0};
    if (url == NULL) {
        return 0;
    }
    answered = (listing != NULL || warn(warnings, declared, url, " did not list the models")) &&
               smallest_listed(listing, declared, mapped, smallest, warnings);
    cJSON_Delete(listing);
    spisor_memory_release(url);
    return answered;
}
