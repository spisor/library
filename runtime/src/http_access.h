#ifndef RUNTIME_HTTP_ACCESS_H
#define RUNTIME_HTTP_ACCESS_H

#include "plugin_scope.h"
#include "spisor/status.h"

/**
 * Whether the plugin of `scope` may reach `url`, through `proxy` when it is not NULL: each must share its origin with
 * one of the plugin's `network` access entries of mode `connect`, a `setting:<key>` target read through the plugin's
 * config now, as a text, as a list whose texts are each one target, or, for an entry naming a `member`, as a list whose
 * records each hold one there. A target counts for `url` only as https, as plain http to `localhost`, `127.0.0.1` or
 * `[::1]`, or, in a setting and not by its default, as plain http to an address of the private network, which only the
 * user may name. For `proxy` a setting's target counts as an http url, wherever it stands.
 *
 * @return OK; REFUSED naming the origin it may not reach, the access entry that would allow it, and by its place each
 * item of those settings that names no such url; OUT_OF_MEMORY.
 *
 * @implNote Origins are read and compared by intisy/download's own origin reader (download/origin.h), so the access
 * check reads a url exactly as the transfer that sends it does: a second reader could take a host differently.
 */
spisor_status runtime_http_check_access(const runtime_plugin_scope *scope, const char *url, const char *proxy,
                                        spisor_refusal *refusal);

/** Whether the plugin of `scope` may reach `url`, as runtime_http_check_access judges a url, into `*allowed`. */
spisor_status runtime_http_may_reach(const runtime_plugin_scope *scope, const char *url, int *allowed);

/**
 * Whether the plugin of `scope` may answer a route with `proxy`, into `*allowed`: its origin must be one of the
 * plugin's `network` access entries of mode `proxy` alone, whose target is `any`, an http url, or a `setting:<key>` read
 * as runtime_http_check_access reads one, each text in it allowing only as an http url. @return OK; OUT_OF_MEMORY.
 */
spisor_status runtime_http_may_route_through(const runtime_plugin_scope *scope, const char *proxy, int *allowed);

/** Whether the plugin of `scope` may register a route: its access holds `network` of mode `route`, target `any`. */
int runtime_http_may_route(const runtime_plugin_scope *scope);

#endif
