#ifndef RUNTIME_HTTP_ACCESS_H
#define RUNTIME_HTTP_ACCESS_H

#include "plugin_scope.h"
#include "spisor/status.h"

/**
 * Whether the plugin of `scope` may reach `url`, through `proxy` when it is not NULL: each must share its origin with
 * one of the plugin's `network` access entries of mode `connect`, a `setting:<key>` target read through the plugin's
 * config now, any other target taken only as an https url.
 *
 * @return OK; REFUSED naming the origin it may not reach and the access entry that would allow it; OUT_OF_MEMORY.
 *
 * @implNote Origins are read and compared by intisy/download's own origin reader (download/origin.h), so the access
 * check reads a url exactly as the transfer that sends it does: a second reader could take a host differently.
 */
spisor_status runtime_http_check_access(const runtime_plugin_scope *scope, const char *url, const char *proxy,
                                        spisor_refusal *refusal);

/** Whether the plugin of `scope` may reach `url`, as runtime_http_check_access judges a url, into `*allowed`. */
spisor_status runtime_http_may_reach(const runtime_plugin_scope *scope, const char *url, int *allowed);

#endif
