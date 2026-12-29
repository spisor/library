#ifndef RUNTIME_URL_FAULT_H
#define RUNTIME_URL_FAULT_H

#include "cJSON.h"

#define RUNTIME_METADATA_REASON                                                                                     \
    "where a cloud machine hands out its own credentials, so no request goes there, listed or not"

/**
 * Whether `url` is a plain http url.
 *
 * @implNote intisy/download tunnels only through an `http://host:port` proxy, so a proxy target of any other scheme
 * could never carry a request and allows nothing.
 */
int runtime_is_http_url(const char *url);

/** Whether `url` writes its host with bytes past ASCII, as `https://` and a name in its own letters does. */
int runtime_is_host_past_ascii(const char *url);

/** Why no request may go to `url`, a target a user set, to follow "is"; NULL when one may. */
const char *runtime_fault_of_url(const char *url);

/** Why no request may go through the proxy `url`, as runtime_fault_of_url. */
const char *runtime_fault_of_proxy(const char *url);

/** The fault of `value` as a target of the access `entry`; NULL for none, and for an entry that names no url. */
const char *runtime_entry_fault(const cJSON *entry, const char *value);

#endif
