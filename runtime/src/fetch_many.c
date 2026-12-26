#include "fetch_many.h"

#include <string.h>

#define HASH_START 14695981039346656037u
#define HASH_PRIME 1099511628211u

static size_t server_length(const char *url) {
    const char *name = strstr(url, "://");
    return name == NULL ? strlen(url) : (size_t)(name - url) + 3 + strcspn(name + 3, "/?#");
}

static uint64_t server_hash(const char *url) {
    uint64_t hash = HASH_START;
    size_t length = server_length(url);
    for (size_t index = 0; index < length; index++) {
        unsigned char letter = (unsigned char)url[index];
        hash = (hash ^ (letter >= 'A' && letter <= 'Z' ? letter + 32u : letter)) * HASH_PRIME;
    }
    return hash;
}

/** Where servers keeps the server of url; RUNTIME_FAILING_SERVERS_KEPT when it does not. */
static size_t place_of(const runtime_failing_servers *servers, const char *url) {
    uint64_t server = server_hash(url);
    size_t place = 0;
    while (place < RUNTIME_FAILING_SERVERS_KEPT && servers->hashes[place] != server) {
        place++;
    }
    return place;
}

int runtime_is_failing_server(const runtime_failing_servers *servers, const char *url) {
    return servers != NULL && place_of(servers, url) < RUNTIME_FAILING_SERVERS_KEPT;
}

void runtime_forget_failing_server(runtime_failing_servers *servers, const char *url) {
    if (runtime_is_failing_server(servers, url)) {
        servers->hashes[place_of(servers, url)] = 0;
    }
}

void runtime_keep_failing_server(runtime_failing_servers *servers, const char *url) {
    if (servers != NULL && !runtime_is_failing_server(servers, url)) {
        servers->hashes[servers->count++ % RUNTIME_FAILING_SERVERS_KEPT] = server_hash(url);
    }
}
