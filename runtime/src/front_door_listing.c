#include "front_door_listing.h"

#include <string.h>

#include "allocation.h"
#include "cache_refusal.h"
#include "download/fetch.h"
#include "json_members.h"

#define ANSWER_BYTE_LIMIT (8u * 1024u * 1024u)

/** The JSON a GET of the url the parts make answers with a 2xx, or NULL. */
static cJSON *answered_json(const char *const *parts, size_t count, unsigned deadline_milliseconds) {
    char *url = runtime_cache_text(parts, count);
    download_request request;
    download_answer answer;
    cJSON *json = NULL;
    if (url == NULL) {
        return NULL;
    }
    memset(&request, 0, sizeof request);
    memset(&answer, 0, sizeof answer);
    request.size = sizeof request;
    answer.size = sizeof answer;
    request.url = url;
    request.deadline_milliseconds = deadline_milliseconds;
    request.limited = 1;
    request.byte_limit = ANSWER_BYTE_LIMIT;
    download_fetch_into_memory(&request, &answer);
    if (answer.outcome == DOWNLOAD_RECEIVED && answer.body != NULL) {
        json = cJSON_ParseWithLength((const char *)answer.body, (size_t)answer.bytes);
    }
    download_answer_release(&answer);
    spisor_memory_release(url);
    return json;
}

cJSON *runtime_front_door_listing(const char *base_url, const char *listing, unsigned deadline_milliseconds) {
    const char *parts[2] = {base_url, listing};
    return answered_json(parts, 2, deadline_milliseconds);
}

cJSON *runtime_front_door_model(const char *base_url, const char *listing, const char *name, unsigned deadline_milliseconds) {
    const char *parts[4] = {base_url, listing, "/", name};
    return answered_json(parts, 4, deadline_milliseconds);
}

const cJSON *runtime_listed_model(const cJSON *listing, const char *id) {
    const cJSON *model;
    cJSON_ArrayForEach(model, cJSON_GetObjectItemCaseSensitive(listing, "data")) {
        const char *listed = runtime_json_text(model, "id");
        if (listed != NULL && strcmp(listed, id) == 0) {
            return model;
        }
    }
    return NULL;
}
