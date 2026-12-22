#ifndef RUNTIME_NETWORK_ENTRY_H
#define RUNTIME_NETWORK_ENTRY_H

#include "cJSON.h"

#define RUNTIME_CONNECT_MODE "connect"
#define RUNTIME_PROXY_MODE "proxy"
#define RUNTIME_ROUTE_MODE "route"

/** Whether an entry of a manifest's access list is a `network` one of `mode`. */
int runtime_is_network_entry(const cJSON *entry, const char *mode);

/** The key an access entry's `setting:<key>` target names, NULL for any other target. */
const char *runtime_entry_setting(const cJSON *entry);

#endif
