#include "open_requests.h"

#include "thread.h"

#define UNKNOWN_PEER "unknown"

int host_has_open_requests(double pid) {
    cJSON *peers = host_connected_peers(pid);
    int open = peers == NULL || cJSON_GetArraySize(peers) > 0;
    cJSON_Delete(peers);
    return open;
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

int host_has_young_requests(double pid, cJSON **seen, double since, double most) {
    double now = runtime_clock_milliseconds();
    cJSON *peers = host_connected_peers(pid);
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
