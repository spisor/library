#include "open_requests.h"

#include "thread.h"

#define UNKNOWN_PEER "unknown"

int runtime_add_peer(cJSON *peers, const char *peer, int *out_of_memory) {
    int added = cJSON_GetObjectItemCaseSensitive(peers, peer) != NULL || cJSON_AddTrueToObject(peers, peer) != NULL;
    *out_of_memory = *out_of_memory || !added;
    return added;
}

int runtime_has_open_requests(double pid) {
    int out_of_memory = 0;
    cJSON *peers = runtime_connected_peers(pid, &out_of_memory);
    int open = peers == NULL || cJSON_GetArraySize(peers) > 0;
    cJSON_Delete(peers);
    return out_of_memory ? -1 : open;
}

/** Keeps in seen when each of peers was first there, now for a new one, the others forgotten; 0 out of memory. */
static int note_peers(cJSON **seen, const cJSON *peers, double now) {
    cJSON *noted = cJSON_CreateObject();
    const cJSON *peer;
    int kept = noted != NULL;
    cJSON_ArrayForEach(peer, peers) {
        const cJSON *first = cJSON_GetObjectItemCaseSensitive(*seen, peer->string);
        kept = kept && cJSON_AddNumberToObject(noted, peer->string, first == NULL ? now : first->valuedouble) != NULL;
    }
    if (!kept) {
        cJSON_Delete(noted);
        return 0;
    }
    cJSON_Delete(*seen);
    *seen = noted;
    return 1;
}

int runtime_has_young_requests(double pid, cJSON **seen, double since, double most) {
    double now = runtime_clock_milliseconds();
    int out_of_memory = 0;
    cJSON *peers = runtime_connected_peers(pid, &out_of_memory);
    if (peers == NULL) {
        peers = cJSON_CreateObject();
        (void)cJSON_AddTrueToObject(peers, UNKNOWN_PEER);
    }
    int young = !note_peers(seen, peers, now);
    const cJSON *first;
    cJSON_ArrayForEach(first, *seen) {
        young = young || now - (first->valuedouble > since ? first->valuedouble : since) < most;
    }
    cJSON_Delete(peers);
    return young;
}
