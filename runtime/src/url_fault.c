#include "url_fault.h"

#include <string.h>

#include "download/origin.h"
#include "network_entry.h"

#define URL_FAULT "neither an https url nor plain http to this machine or a private address"
#define PLAIN_NAME_FAULT                                                                                          \
    "plain http to a name or to the internet: use https, or for a device in your own network write its address, as in " \
    "http://192.168.1.5, since a name can lead elsewhere"
#define PROXY_FAULT "no http url"
#define PAST_ASCII_FAULT "a url whose host is not in its ASCII form, as in https://xn--bcher-kva.example"
#define METADATA_FAULT "an address " RUNTIME_METADATA_REASON

int runtime_is_http_url(const char *url) {
    char origin[DOWNLOAD_ORIGIN_TEXT_SIZE];
    return download_origin_text(url, origin, sizeof origin) && strncmp(origin, "http://", 7) == 0;
}

int runtime_is_host_past_ascii(const char *url) {
    const char *scheme_end = strstr(url, "://");
    const char *authority = scheme_end == NULL ? "" : scheme_end + 3;
    size_t length = strcspn(authority, "/?#");
    for (size_t index = 0; index < length; index++) {
        if ((unsigned char)authority[index] > 0x7f) {
            return 1;
        }
    }
    return 0;
}

const char *runtime_fault_of_url(const char *url) {
    if (download_is_metadata_url(url)) {
        return METADATA_FAULT;
    }
    if (runtime_is_host_past_ascii(url)) {
        return PAST_ASCII_FAULT;
    }
    if (download_may_request(url) || download_travels_in_clear(url)) {
        return NULL;
    }
    return runtime_is_http_url(url) ? PLAIN_NAME_FAULT : URL_FAULT;
}

const char *runtime_fault_of_proxy(const char *url) {
    if (download_is_metadata_url(url)) {
        return METADATA_FAULT;
    }
    return runtime_is_http_url(url) ? NULL : PROXY_FAULT;
}

const char *runtime_entry_fault(const cJSON *entry, const char *value) {
    if (runtime_is_network_entry(entry, RUNTIME_CONNECT_MODE)) {
        return runtime_fault_of_url(value);
    }
    return runtime_is_network_entry(entry, RUNTIME_PROXY_MODE) ? runtime_fault_of_proxy(value) : NULL;
}
