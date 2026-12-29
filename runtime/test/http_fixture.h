#ifndef RUNTIME_TEST_HTTP_FIXTURE_H
#define RUNTIME_TEST_HTTP_FIXTURE_H

#include <stddef.h>

#define HTTP_ROUTE_BODY_LENGTH (-1LL)
#define HTTP_ROUTE_UNTIL_CLOSE (-2LL)
#define HTTP_ROUTE_LIMITED_COUNT 128
#define HTTP_FIXTURE_SILENT_CONNECTIONS 512

/**
 * How the fixture answers a GET of path. declared_length is the Content-Length it sends:
 * HTTP_ROUTE_BODY_LENGTH sends the body's own, HTTP_ROUTE_UNTIL_CLOSE sends none and ends the body by
 * closing, and any larger number makes the answer end early, as a connection cut mid-body does. A
 * request whose If-None-Match equals etag, or whose If-Modified-Since equals last_modified, is answered
 * 304 with no body. A route with an answer_limit above zero answers that many requests and is then skipped, so a
 * later route with the same path answers next; at most HTTP_ROUTE_LIMITED_COUNT routes can be limited.
 */
typedef struct http_route {
    const char *path;
    int status;
    const char *extra_headers;
    const char *body;
    size_t body_length;
    long long declared_length;
    const char *etag;
    const char *last_modified;
    unsigned stall_milliseconds;
    unsigned answer_limit;
} http_route;

typedef struct http_fixture http_fixture;

/** A loopback HTTP/1.1 server on its own thread, one connection at a time, closing each after one answer. */
http_fixture *http_fixture_start(const http_route *routes, size_t count);

/**
 * http_fixture_start's server, but answering each route's head alone and holding its body until the fixture is
 * stopped, as a server that stalls mid-answer does, and closing it after ten seconds at the latest.
 */
http_fixture *http_fixture_start_holding_body(const http_route *routes, size_t count);

/**
 * http_fixture_start's server, but leaving each connection open after the head and going on to the next, up to
 * HTTP_FIXTURE_SILENT_CONNECTIONS of them until it is stopped, as many answers that are silent at once are.
 */
http_fixture *http_fixture_start_silent(const http_route *routes, size_t count);

/** http_fixture_start's server, but holding each route's whole answer, its head too, as the body is held above. */
http_fixture *http_fixture_start_holding_head(const http_route *routes, size_t count);

/**
 * A loopback proxy that records each request and refuses it with 502, so a test can see whether a client
 * sent a CONNECT for an https url and for which authority.
 */
http_fixture *http_fixture_start_proxy(void);

/** http_fixture_start_proxy's proxy, but answering 407, as one that wants a user and a password. */
http_fixture *http_fixture_start_proxy_wanting_a_sign_in(void);

/**
 * A loopback proxy that records each request head and carries every request to the loopback server on `port`, whatever
 * host it names, so a request for a name no resolver knows is answered by that server and only through this proxy: a
 * CONNECT is answered 200 and tunnelled there, and an absolute-form request, as a client sends plain http to a proxy,
 * is forwarded there in origin form; either way the server's answer is relayed back until one side closes.
 */
http_fixture *http_fixture_start_carrying_proxy(unsigned short port);

unsigned short http_fixture_port(const http_fixture *fixture);

/** Stops the thread and answers every request head it received, in order, freed. */
char *http_fixture_stop(http_fixture *fixture);

#endif
