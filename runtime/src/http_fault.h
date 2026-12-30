#ifndef RUNTIME_HTTP_FAULT_H
#define RUNTIME_HTTP_FAULT_H

#include "download/fetch.h"
#include "spisor/definition.h"

/**
 * What intisy/download said of a transfer that failed on a certificate or at its proxy, 0 where it did not. `proxy` is
 * never told with its login; `is_routed` is set when a route chose it, whose address is that route's plugin's to tell.
 */
typedef struct runtime_http_fault {
    unsigned certificate_faults;
    download_proxy_fault proxy_fault;
    download_proxy_source proxy_source;
    char proxy_variable[DOWNLOAD_PROXY_VARIABLE_SIZE];
    char proxy[DOWNLOAD_PROXY_SIZE];
    int is_routed;
} runtime_http_fault;

void runtime_http_fault_keep(runtime_http_fault *fault, const download_answer *answer);

/** Refuses a transfer to `origin` for its certificate or its proxy; NONE when neither was at fault. */
spisor_status runtime_http_fault_refuse(const runtime_http_fault *fault, const char *origin, spisor_refusal *refusal);

#endif
