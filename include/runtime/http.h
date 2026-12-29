#ifndef RUNTIME_PUBLIC_HTTP_H
#define RUNTIME_PUBLIC_HTTP_H

/**
 * @file
 * runtime's `spisor.http.2`: one plugin's HTTPS requests, and plain http ones to this machine, over intisy/download,
 * answered in that plugin's scope alone under the id RUNTIME_HTTP_SERVICE, so it can refuse what that plugin may not
 * reach. No library declares it and no function answers it: a scope makes one for each plugin, described by runtime's
 * description of runtime_http. A plugin names the id among the services its plugin.json consumes, so a runtime that
 * offers only another shape of it refuses the plugin instead of calling it wrongly.
 *
 * A stream, read to its end or stopped early, by a plugin that holds the `http` its context answered:
 *
 * @code{.c}
 * static spisor_status copy_until(const runtime_http *http, const char *url, size_t enough, FILE *file) {
 *     runtime_http_request request = SPISOR_INIT(runtime_http_request);
 *     runtime_http_response response = SPISOR_INIT(runtime_http_response);
 *     request.url = url;
 *     request.idle_milliseconds = 60000;
 *     spisor_status status = http->open(http->context, &request, &response, NULL);
 *     runtime_http_body *body = response.body;
 *     if (status == SPISOR_OK && response.status != 200) {
 *         status = SPISOR_REFUSED;
 *     }
 *     http->release_response(http->context, &response);
 *     for (size_t taken = 0; status == SPISOR_OK && taken < enough;) {
 *         runtime_http_chunk chunk = SPISOR_INIT(runtime_http_chunk);
 *         status = http->read(http->context, body, &chunk, NULL);
 *         if (status == SPISOR_OK && fwrite(chunk.bytes, 1, chunk.length, file) != chunk.length) {
 *             status = SPISOR_REFUSED;
 *         }
 *         taken += chunk.length;
 *         http->release_chunk(http->context, &chunk);
 *     }
 *     http->release_body(http->context, body);
 *     return status;
 * }
 * @endcode
 *
 * It answers NONE for a body read to its end, OK for one stopped once at least `enough` bytes were taken, and REFUSED
 * for a status other than 200 and once the file takes no more; what the file still buffers shows only at its `fclose`.
 * Releasing the body is all it takes to stop. A `read` that waits on another thread is ended first, by `cancel` on the
 * cancel the request named.
 *
 * Access. `open` sends nothing to a url whose origin (scheme, host and port, the scheme's port standing in when the
 * url names none) is not the origin of one of the plugin's `network` access entries of mode `connect`. A target
 * `setting:<key>` is the url the plugin's setting `key` holds, or each text of the list it holds, or, for an entry
 * with a `member`, the text each record of that list holds there: `{"target": "setting:places", "member":
 * "baseUrl"}` reaches exactly the origins the user listed, so such a setting has no default but an empty one. It is
 * read through the plugin's own config at each `open` and each redirect, so a changed setting is honoured without a
 * restart, a response already open ending as it would. Any other target is a url itself. A target of either kind
 * counts only as an https url, or as plain http to `localhost`, `127.0.0.1` or `[::1]`, and one the user set in a
 * setting also as plain http to an address of the private network, written as the address (`travels_in_clear` below),
 * which neither a literal target nor a default names; an item that names none is left out, a refusal telling its
 * place and never its value, and the rest count. A host is written there in its ASCII form
 * (`xn--...`), as a request carries it. Such a setting is the user's: the plugin's own `config.set` refuses
 * it, and it is never read from the settings files the plugin is handed, so a plugin cannot grant itself a target. A
 * request through a proxy is checked against its url, and the proxy's own origin must be one of those targets too, in
 * a setting as an http url wherever it stands. A redirect is followed only to an origin the same check allows, so
 * every hop is one the plugin's access names, and never from https to plain http. The request is copied before it is
 * checked, and the copy is what is sent.
 *
 * Routes. A request naming no proxy of its own leaves the way the route registered through runtime's `spisor.routes`
 * (runtime/routes.h) chooses, when one is: directly, or through a proxy the route plugin's access names, every hop's
 * destination still checked against this plugin's access. A route that refuses, fails or chooses a proxy its plugin's
 * access does not name refuses the request, naming the route plugin, so a request meant to leave through a proxy
 * never goes directly. A request naming its own proxy is never routed, nor is any request of the route plugin itself,
 * nor one to this machine, whatever its scheme, or in clear to the private network, which no proxy could carry there.
 * A redirect of such a request to anywhere a route would be asked for is refused while one is registered.
 *
 * Refusals name a url's origin alone, never its path or query, where a key may sit. One for a certificate says what the
 * system found in it, which is judged by the system's own store alone. One for a proxy says that a proxy was used, its
 * address without the login, where it is named (the request, an environment variable by its name, or the system's
 * settings), and whether it cannot be used, was not reached, wants a login or refused the request; of a proxy a route
 * chose it says that alone and no address, which is the route plugin's to tell.
 *
 * A size-prefixed struct is read only up to its `size`. Text the caller hands in is NUL-terminated UTF-8 borrowed for
 * the call; what an answer or a refusal points at is the provider's until the release for its kind. Every operation
 * may be called from any thread. The scope's release waits for every call already running on it; starting a call once
 * the release began is the caller's misuse, as with every service, and answers REFUSED while the scope's memory lives.
 * Every answer and refusal filled with storage, a chunk and a cancel included, keeps the scope and this definition
 * alive until it is released through it, so it may be released after the scope's release.
 */

#include <stddef.h>
#include <stdint.h>

#include "spisor/status.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The id a scope answers runtime_http under. */
#define RUNTIME_HTTP_SERVICE "spisor.http.2"

/**
 * The most bodies one plugin's scope holds open at once: each holds a thread and a connection until its transfer is
 * over and it is released, so an `open` past them is refused until the plugin releases one. A system that lets the
 * process open fewer files, as macOS does unless told otherwise, refuses sooner, and the refusal names its limit.
 * However many it may open, a process on macOS has about 340 answers open at once over all its scopes: each takes three
 * files, and the libcurl macOS ships waits on none numbered 1024 or higher, so an `open` past them is refused without
 * that reason.
 */
#define RUNTIME_HTTP_OPEN_RESPONSES 256

/**
 * A cancel for one request, opened by `open_cancel` and freed by `release_cancel` once the body it serves is released.
 * It serves one request at a time, from its `open` until its body is released, and once cancelled it stays cancelled.
 */
typedef struct runtime_http_cancel runtime_http_cancel;

/**
 * The body of an open response, which `read` takes chunk after chunk until `release_body` lets go of it. It may be
 * handed on: whoever holds it, another plugin too, reads it through its own `http`, and the last to hold it releases it.
 */
typedef struct runtime_http_body runtime_http_body;

/**
 * One request, each member as intisy/download's download_request reads it: `url` https, or plain http to `localhost`,
 * `127.0.0.1` or `[::1]`, or to a private address the user listed, sent straight there and never through a proxy;
 * `method` NULL for GET, else 1 to 16 capital letters; `body` of `body_length` bytes with its `content_type`;
 * `header_lines`, whole `Name: value` lines sent on every hop, which may carry no Authorization, Proxy-Authorization or
 * Cookie; `secret_header_lines`, whole lines sent only to the url's own origin, where an API key belongs; neither may
 * carry Content-Length or Transfer-Encoding, which are sent for the body as it is; `response_header_names`, the headers
 * the response answers by name; `deadline_milliseconds` for the whole transfer, a wait for a place included, and
 * `idle_milliseconds` for any next byte, at least one of them above 0, so an answer that may be silent for long names a long idle limit and no deadline,
 * and `connect_milliseconds` for the connection, 0 for 15 seconds; `limited` 1 bounds the body by `byte_limit`;
 * `proxy`, an `http://host:port` the request is tunnelled through, NULL for none, with `proxy_user` and
 * `proxy_password` sent to it as Basic credentials when given; `cancel`, a handle `open_cancel` made that stops the
 * request at any point, NULL for none; `route_key`, opaque text the route is asked with, such as an account id, NULL
 * for none; and `redirects_answered`, 1 when a GET's redirect is to be the response, as any other method's always is:
 * nothing is followed, and where it leads is its `Location` header. That url may hold a login or a key, so it belongs
 * in no log; and `empty_body_sent`, 1 when the request has a body even if `body_length` is 0, so that it says
 * `Content-Length: 0`, where 0 sends an empty one as no body. A url holds no blank: write one in its path as `%20`.
 * First shape ends at `empty_body_sent`.
 */
typedef struct runtime_http_request {
    uint32_t size;
    const char *url;
    const char *method;
    const uint8_t *body;
    size_t body_length;
    const char *content_type;
    const char *const *header_lines;
    size_t header_line_count;
    const char *const *secret_header_lines;
    size_t secret_header_line_count;
    const char *const *response_header_names;
    size_t response_header_name_count;
    uint32_t deadline_milliseconds;
    uint32_t idle_milliseconds;
    uint32_t connect_milliseconds;
    uint32_t limited;
    uint64_t byte_limit;
    const char *proxy;
    const char *proxy_user;
    const char *proxy_password;
    runtime_http_cancel *cancel;
    const char *route_key;
    uint32_t redirects_answered;
    uint32_t empty_body_sent;
} runtime_http_request;

/** One header: its `name`, and the `value` the response sent, NULL for one the request asked for and it sent none. */
typedef struct runtime_http_header {
    const char *name;
    const char *value;
} runtime_http_header;

/**
 * The head of an open response: its final `status`; `headers`, one per name the request asked for, in its order;
 * `all_headers`, all the response sent, asked for or not, for a plugin that hands it on whole: a name sent more than
 * once stands once for each, in the order sent; and `body`, which `read` takes. The body is the plugin's own from then
 * on: `release_response` frees the headers and empties the response, but leaves the body open. So keep `body` in a
 * variable of its own before that; it is read after it as well as before, and released with `release_body` whether or
 * not it was read. First shape ends at `storage`.
 *
 * On Windows the order of different names and the case of a name may be others than the server sent. A value is the
 * bytes sent, in whatever encoding, and the body is as sent too, never decoded; a binding whose texts are UTF-8, as in
 * TypeScript, hands over U+FFFD for each byte of a value that is none.
 *
 * Some of them belong to the connection the response came over, and whoever hands it on leaves them out: `Connection`
 * and every header it names, `Keep-Alive`, `Transfer-Encoding`, `Trailer`, `Upgrade` and every `Proxy-*`.
 */
typedef struct runtime_http_response {
    uint32_t size;
    int64_t status;
    const runtime_http_header *headers;
    size_t header_count;
    const runtime_http_header *all_headers;
    size_t all_header_count;
    runtime_http_body *body;
    void *storage;
} runtime_http_response;

/** The next `length` bytes of a response's body. First shape ends at `storage`. */
typedef struct runtime_http_chunk {
    uint32_t size;
    const uint8_t *bytes;
    size_t length;
    void *storage;
} runtime_http_chunk;

/**
 * One plugin's http. A body is read in order, one chunk at a time: the transfer holds no more than one chunk the
 * consumer has not taken, and no longer than the request's deadline and idle limit allow. The scope's release ends
 * every transfer still running and waits until the last is over; a body the plugin still holds then answers every read
 * REFUSED; until its own release it keeps its whole scope alive, so a body never released holds the scope too. Every
 * answer and refusal argument is required but the refusal, which may be NULL for none. First shape ends at
 * `clear_note`.
 *
 * @revision 1
 */
typedef struct runtime_http {
    uint32_t size;
    void *context;
    /**
     * Sends the request and answers once the response's head arrived, whatever its status. @blocking it waits on the
     * network.
     *
     * @return OK with the response open; MALFORMED for a request short of its first shape, no url, a NULL array or
     * body beside a count above zero, a NULL line or name, `limited`, `redirects_answered` or `empty_body_sent`
     * other than 0 or 1, or a cancel serving another request whose body is not released; REFUSED, sending nothing,
     * for a url or a proxy whose origin the plugin's access does not name, for a cancel already cancelled, and for a
     * scope already released itself or holding RUNTIME_HTTP_OPEN_RESPONSES (256) bodies nobody released, or as many
     * whose places were not free before the request's deadline; REFUSED once its cancel was cancelled while it waited,
     * its refusal saying so; REFUSED for a redirect to an origin the access does not name, which is never contacted,
     * and for a transfer that ended before its head or whose head HTTP does not allow or is past 64 KiB, saying so
     * when a certificate or the proxy was at fault; REFUSED, sending nothing, naming the route plugin, for a route that
     * refused, failed, ended while it was asked, or chose an unusable way or a proxy its plugin's access does not
     * name; OUT_OF_MEMORY.
     */
    spisor_status (*open)(void *context, const runtime_http_request *request, runtime_http_response *response,
                          spisor_refusal *refusal);
    /**
     * The next chunk of the body. @blocking it waits until the next bytes arrived.
     *
     * @return OK with the chunk; NONE at the end of the body, the chunk left empty; MALFORMED for no body or a chunk
     * that is not empty; REFUSED once the request was cancelled or its scope released, its refusal saying so,
     * for a chunk left untaken past the request's deadline or idle limit, and for a transfer that ended short, past its
     * byte limit or on a failure; OUT_OF_MEMORY.
     */
    spisor_status (*read)(void *context, runtime_http_body *body, runtime_http_chunk *chunk, spisor_refusal *refusal);
    /**
     * Opens a cancel a request names, so it can be stopped from the moment it is sent.
     *
     * @return OK; OUT_OF_MEMORY.
     */
    spisor_status (*open_cancel)(void *context, runtime_http_cancel **cancel, spisor_refusal *refusal);
    /**
     * Cancels from any thread: an `open` waiting for its head or for a place answers REFUSED at once, a `read` waiting
     * on the transfer and every later one answer REFUSED, each refusal saying it was cancelled, and a later `open`
     * naming it is refused.
     *
     * @return OK, also for a cancel already cancelled or serving no request; MALFORMED for no cancel.
     */
    spisor_status (*cancel)(void *context, runtime_http_cancel *cancel, spisor_refusal *refusal);
    /** Frees the response's headers and leaves its body open; also once the scope is gone. */
    void (*release_response)(void *context, runtime_http_response *response);
    /**
     * Lets go of a body no call runs on, exactly once, also once the scope is gone; NULL does nothing. It never waits:
     * a transfer still running is asked to stop, ends by itself soon after, and frees what is left. Only the scope's
     * release waits for one still ending, and an `open` that needs its place, until its cancel or its deadline ends
     * that wait.
     */
    void (*release_body)(void *context, runtime_http_body *body);
    void (*release_chunk)(void *context, runtime_http_chunk *chunk);
    void (*release_cancel)(void *context, runtime_http_cancel *cancel);
    void (*release_refusal)(void *context, spisor_refusal *refusal);
    /**
     * Reports a response as limited by the address it came from, as a server answering too many requests from one
     * address does, so the route that chose its way hears it.
     *
     * @return OK, the route told unless it ended meanwhile; NONE for a response no route chose a way for, which tells
     * no one; MALFORMED for no body; REFUSED once the scope was released.
     * @implNote NONE and not a refusal, so a plugin reports the same way whether or not a route is registered and never
     * has to know.
     */
    spisor_status (*limited)(void *context, runtime_http_body *body, spisor_refusal *refusal);
    /**
     * Whether what a request to `url` sends and reads, a key included, can be read by other devices in the user's
     * network: 1 in `*in_clear` for plain http to an address of the private network, 0 for every other url. A plugin
     * asks it of each url the user listed, so that where it shows or takes one it can warn. It tells of the url alone,
     * whether or not the plugin may reach it.
     *
     * @return OK; MALFORMED for no url or no place for the answer; REFUSED once the scope was released.
     */
    spisor_status (*travels_in_clear)(void *context, const char *url, uint32_t *in_clear, spisor_refusal *refusal);
    /**
     * What the user is told of a url that travels in clear, as config's `note` words it, so a plugin showing what
     * its settings list and the host showing its settings say one text. It lives as long as the library.
     *
     * @return OK with the text in `*note`; NONE, `*note` NULL, for a url that does not; MALFORMED for no url or no place
     * for the answer; REFUSED once the scope was released.
     */
    spisor_status (*clear_note)(void *context, const char *url, const char **note, spisor_refusal *refusal);
} runtime_http;

#ifdef __cplusplus
}
#endif

#endif
