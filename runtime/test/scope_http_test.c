#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "allocation.h"
#include "check.h"
#include "hooks.h"
#include "http_fixture.h"
#include "pause.h"
#include "runtime/http.h"
#include "scope_fixture.h"
#include "spisor/json_allocation.h"
#include "thread.h"

#if defined(_WIN32)
#include <windows.h>
#define elapsed_clock_milliseconds() ((double)GetTickCount64())
#else
#include "monotonic_clock.h"
#define elapsed_clock_milliseconds() runtime_monotonic_milliseconds()
#endif

/**
 * @file
 * A plugin's own `http`, answered in its scope: it reaches only the origins its access names, read anew at each open,
 * and streams a response one chunk at a time that a cancel or a release ends from any thread. Every server is a
 * loopback fixture over plain http, which intisy/download's test hook allows; nothing reaches the internet.
 */

#define SMALL_BODY "small body"
#define LARGE_BODY_LENGTH (3u * 1024u * 1024u)
#define BYTE_LIMIT 1000u
#define PROMPT_MILLISECONDS 2000.0
#define CANCEL_DELAY_MILLISECONDS 200
#define SLOW_READ_MILLISECONDS 20
#define SLOW_READS 10
#define ACCESS_REFUSAL "network access of mode connect"

static scope_place place;
static char *large_body;

static int holds(const char *text, const char *part) {
    return text != NULL && part != NULL && strstr(text, part) != NULL;
}

static void fill_large_body(void) {
    large_body = spisor_memory_allocate(LARGE_BODY_LENGTH);
    CHECK(large_body != NULL);
    for (size_t index = 0; large_body != NULL && index < LARGE_BODY_LENGTH; index++) {
        large_body[index] = (char)('a' + (index * 7 + index / 4093) % 26);
    }
}

static http_route small_route(void) {
    http_route route = {"/small", 200, "X-Fixture: yes\r\n", SMALL_BODY, sizeof SMALL_BODY - 1, HTTP_ROUTE_BODY_LENGTH,
                        NULL, NULL, 0, 0};
    return route;
}

static http_route large_route(const char *path, long long declared) {
    http_route route = {path, 200, NULL, large_body, LARGE_BODY_LENGTH, declared, NULL, NULL, 0, 0};
    return route;
}

static void url_of(char *url, size_t capacity, const char *scheme, unsigned short port, const char *path) {
    snprintf(url, capacity, "%s://127.0.0.1:%u%s", scheme, (unsigned)port, path);
}

/** Writes a plugin `id` whose access is the JSON array `access`, its settings `api` and `relay` defaulting as given. */
static char *plugin_manifest(const char *id, const char *access, const char *api, const char *relay) {
    char text[2048];
    char name[96];
    snprintf(text, sizeof text,
             "{\"id\": \"%s\", \"config\": {\"name\": \"%s\", \"defaults\": {\"api\": \"%s\", \"relay\": \"%s\"}}, "
             "\"settings\": {\"api\": {\"type\": \"text\"}, \"relay\": {\"type\": \"text\"}}, \"access\": %s}",
             id, id, api, relay, access);
    snprintf(name, sizeof name, "%s.json", id);
    return write_manifest(&place, name, text);
}

#define LITERAL_ACCESS "[{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"https://example.com\"}"
#define RELAY_ACCESS "{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"setting:relay\"}"

static const char *const SETTING_ACCESS =
    "[{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"setting:api\"}]";

static weivel_status open_scope(const char *manifest, weivel_standard_scope *scope) {
    const weivel_standard_scopes *scopes = scopes_definition();
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    weivel_status status = scopes->open(scopes->context, manifest, scope, &refusal);
    if (status != WEIVEL_STATUS_OK) {
        fprintf(stderr, "the scope of %s did not open: %d \"%s\"\n", manifest, (int)status,
                refusal.detail == NULL ? "" : refusal.detail);
    }
    scopes->release_refusal(scopes->context, &refusal);
    return status;
}

static void release_scope(weivel_standard_scope *scope) {
    scopes_definition()->release_scope(NULL, scope);
}

static const runtime_http *http_of(const weivel_standard_scope *scope) {
    for (size_t index = 0; scope->services != NULL && index < scope->service_count; index++) {
        if (strcmp(scope->services[index].id, RUNTIME_HTTP_SERVICE) == 0) {
            return scope->services[index].definition;
        }
    }
    return NULL;
}

static runtime_http_request request_of(const char *url) {
    runtime_http_request request = SPISOR_INIT(runtime_http_request);
    request.url = url;
    request.deadline_milliseconds = 20000;
    request.idle_milliseconds = 10000;
    return request;
}

static spisor_status open_request(const runtime_http *http, const runtime_http_request *request,
                                  runtime_http_response *response, spisor_refusal *refusal) {
    spisor_status status = http->open(http->context, request, response, refusal);
    if (status != SPISOR_OK && refusal->detail == NULL) {
        fprintf(stderr, "open %s answered %d with no refusal\n", request->url, (int)status);
    }
    return status;
}

/** Opens `url`, expecting the plugin's access to refuse it before anything is sent, naming `reach` and `origin`. */
static void expect_access_refused(const runtime_http *http, const runtime_http_request *request, const char *reach,
                                  const char *origin) {
    runtime_http_response response = SPISOR_INIT(runtime_http_response);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    CHECK(open_request(http, request, &response, &refusal) == SPISOR_REFUSED);
    if (!holds(refusal.detail, reach) || !holds(refusal.detail, origin) || !holds(refusal.fix, "access")) {
        fprintf(stderr, "expected a refusal to %s %s, got \"%s\" / \"%s\"\n", reach, origin,
                refusal.detail == NULL ? "" : refusal.detail, refusal.fix == NULL ? "" : refusal.fix);
        check_failures++;
    }
    CHECK(response.storage == NULL);
    http->release_refusal(http->context, &refusal);
}

/** Opens `url` and answers whether the plugin's access let it through, whatever the transfer then did. */
static int access_lets_through(const runtime_http *http, const char *url) {
    runtime_http_request request = request_of(url);
    runtime_http_response response = SPISOR_INIT(runtime_http_response);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    int through;
    request.deadline_milliseconds = 3000;
    request.connect_milliseconds = 2000;
    through = open_request(http, &request, &response, &refusal) == SPISOR_OK || !holds(refusal.detail, ACCESS_REFUSAL);
    http->release_response(http->context, &response);
    http->release_refusal(http->context, &refusal);
    return through;
}

/**
 * Reads the whole body into a new block of `*length` bytes, answering the status the last read gave. Each of the first
 * `slow_reads` reads waits a while first, so a transfer that did not wait for its chunk to be taken would overwrite it.
 */
static spisor_status read_body(const runtime_http *http, const runtime_http_response *response, size_t slow_reads,
                               char **body, size_t *length, size_t *chunks, spisor_refusal *refusal) {
    spisor_status status;
    *body = NULL;
    *length = 0;
    *chunks = 0;
    for (;;) {
        runtime_http_chunk chunk = SPISOR_INIT(runtime_http_chunk);
        if (*chunks < slow_reads) {
            runtime_pause_milliseconds(SLOW_READ_MILLISECONDS);
        }
        status = http->read(http->context, response, &chunk, refusal);
        if (status != SPISOR_OK) {
            CHECK(chunk.storage == NULL && chunk.bytes == NULL && chunk.length == 0);
            return status;
        }
        char *grown = spisor_memory_reallocate(*body, *length + chunk.length + 1);
        CHECK(grown != NULL && chunk.length > 0);
        if (grown != NULL) {
            memcpy(grown + *length, chunk.bytes, chunk.length);
            *body = grown;
            *length += chunk.length;
            (*body)[*length] = 0;
            (*chunks)++;
        }
        http->release_chunk(http->context, &chunk);
        CHECK(chunk.storage == NULL && chunk.bytes == NULL && chunk.length == 0);
    }
}

static void a_scope_answers_its_plugin_a_described_http(void) {
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = plugin_manifest("described", SETTING_ACCESS, "http://127.0.0.1:1", "");
    CHECK(open_scope(manifest, &scope) == WEIVEL_STATUS_OK);
    CHECK(scope.service_count == 1 && scope.services != NULL);
    if (scope.services != NULL && scope.service_count == 1) {
        const weivel_standard_scope_service *service = &scope.services[0];
        const runtime_http *http = service->definition;
        CHECK(strcmp(service->id, RUNTIME_HTTP_SERVICE) == 0 && http != NULL);
        CHECK(service->description != NULL &&
              weivel_standard_description_check(service->description, NULL) == WEIVEL_STATUS_OK);
        CHECK(service->description != NULL && strcmp(service->description->definition, "runtime_http") == 0);
        CHECK(service->description != NULL && service->description->blocking_count == 2 &&
              strcmp(service->description->blocking[0], "open") == 0 &&
              strcmp(service->description->blocking[1], "read") == 0);
        CHECK(http != NULL && http->size == sizeof *http && http->open != NULL && http->read != NULL &&
              http->open_cancel != NULL && http->cancel != NULL && http->release_response != NULL &&
              http->release_chunk != NULL && http->release_cancel != NULL && http->release_refusal != NULL);
    }
    release_scope(&scope);
    CHECK(scope.services == NULL && scope.service_count == 0);
    spisor_memory_release(manifest);
}

/** A consumer built before scope services hands in a scope of the first shape, and nothing past it is written. */
static void a_first_shape_scope_is_answered_no_services(void) {
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    const weivel_standard_scope_service sentinel = {"sentinel", NULL, NULL};
    char *manifest = plugin_manifest("older", SETTING_ACCESS, "http://127.0.0.1:1", "");
    scope.size = (uint32_t)(offsetof(weivel_standard_scope, storage) + sizeof scope.storage);
    scope.services = &sentinel;
    scope.service_count = 7;
    CHECK(open_scope(manifest, &scope) == WEIVEL_STATUS_OK);
    CHECK(scope.storage != NULL && scope.services == &sentinel && scope.service_count == 7);
    release_scope(&scope);
    CHECK(scope.storage == NULL && scope.services == &sentinel && scope.service_count == 7);
    spisor_memory_release(manifest);
}

static void a_setting_target_reaches_its_origin(void) {
    http_route route = small_route();
    http_fixture *server = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char base[96];
    char url[128];
    url_of(base, sizeof base, "http", http_fixture_port(server), "/v1");
    url_of(url, sizeof url, "http", http_fixture_port(server), "/small");
    char *manifest = plugin_manifest("reacher", SETTING_ACCESS, base, "");
    CHECK(open_scope(manifest, &scope) == WEIVEL_STATUS_OK);
    const runtime_http *http = http_of(&scope);
    CHECK(http != NULL);
    if (http != NULL) {
        const char *names[] = {"X-Fixture", "X-Absent"};
        const char *secrets[] = {"X-Key: s3cret"};
        runtime_http_request request = request_of(url);
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        char *body = NULL;
        size_t length = 0;
        size_t chunks = 0;
        request.response_header_names = names;
        request.response_header_name_count = 2;
        request.secret_header_lines = secrets;
        request.secret_header_line_count = 1;
        CHECK(open_request(http, &request, &response, &refusal) == SPISOR_OK);
        CHECK(response.status == 200 && response.header_count == 2 && response.headers != NULL);
        if (response.headers != NULL && response.header_count == 2) {
            CHECK(strcmp(response.headers[0].name, "X-Fixture") == 0 && holds(response.headers[0].value, "yes"));
            CHECK(strcmp(response.headers[1].name, "X-Absent") == 0 && response.headers[1].value == NULL);
        }
        CHECK(read_body(http, &response, 0, &body, &length, &chunks, &refusal) == SPISOR_NONE);
        CHECK(body != NULL && length == sizeof SMALL_BODY - 1 && memcmp(body, SMALL_BODY, length) == 0);
        runtime_http_chunk after = SPISOR_INIT(runtime_http_chunk);
        CHECK(http->read(http->context, &response, &after, &refusal) == SPISOR_NONE);
        http->release_response(http->context, &response);
        CHECK(response.storage == NULL && response.headers == NULL && response.header_count == 0);
        http->release_refusal(http->context, &refusal);
        spisor_memory_release(body);
    }
    release_scope(&scope);
    char *log = http_fixture_stop(server);
    CHECK(holds(log, "GET /small ") && holds(log, "X-Key: s3cret"));
    spisor_memory_release(log);
    spisor_memory_release(manifest);
}

static void an_undeclared_origin_is_refused_before_anything_is_sent(void) {
    http_route route = small_route();
    http_fixture *declared = http_fixture_start(&route, 1);
    http_fixture *other = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char base[96];
    char url[128];
    char origin[96];
    url_of(base, sizeof base, "http", http_fixture_port(declared), "");
    char *manifest = plugin_manifest("confined", SETTING_ACCESS, base, "");
    CHECK(open_scope(manifest, &scope) == WEIVEL_STATUS_OK);
    const runtime_http *http = http_of(&scope);
    CHECK(http != NULL);
    if (http != NULL) {
        url_of(url, sizeof url, "http", http_fixture_port(other), "/small");
        url_of(origin, sizeof origin, "http", http_fixture_port(other), "");
        runtime_http_request request = request_of(url);
        expect_access_refused(http, &request, "may not reach", origin);
        url_of(url, sizeof url, "https", http_fixture_port(declared), "/small");
        url_of(origin, sizeof origin, "https", http_fixture_port(declared), "");
        request = request_of(url);
        expect_access_refused(http, &request, "may not reach", origin);
    }
    release_scope(&scope);
    char *declared_log = http_fixture_stop(declared);
    char *other_log = http_fixture_stop(other);
    CHECK(declared_log != NULL && declared_log[0] == '\0' && other_log != NULL && other_log[0] == '\0');
    spisor_memory_release(declared_log);
    spisor_memory_release(other_log);
    spisor_memory_release(manifest);
}

static spisor_status set_api(const weivel_standard_scope *scope, const char *url) {
    weivel_standard_setting_value value;
    memset(&value, 0, sizeof value);
    value.kind = WEIVEL_STANDARD_SETTING_TEXT;
    value.text = url;
    value.text_length = strlen(url);
    return (spisor_status)scope->config->set(scope->config->context, "api", &value, NULL);
}

static void a_changed_setting_is_read_again_at_the_next_open(void) {
    http_route route = small_route();
    http_fixture *first = http_fixture_start(&route, 1);
    http_fixture *second = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char first_url[128];
    char second_url[128];
    char first_origin[96];
    url_of(first_url, sizeof first_url, "http", http_fixture_port(first), "/small");
    url_of(second_url, sizeof second_url, "http", http_fixture_port(second), "/small");
    url_of(first_origin, sizeof first_origin, "http", http_fixture_port(first), "");
    char *manifest = plugin_manifest("mover", SETTING_ACCESS, first_origin, "");
    CHECK(open_scope(manifest, &scope) == WEIVEL_STATUS_OK);
    const runtime_http *http = http_of(&scope);
    CHECK(http != NULL);
    if (http != NULL) {
        CHECK(access_lets_through(http, first_url));
        CHECK(!access_lets_through(http, second_url));
        CHECK(set_api(&scope, second_url) == SPISOR_OK);
        runtime_http_request request = request_of(first_url);
        expect_access_refused(http, &request, "may not reach", first_origin);
        CHECK(access_lets_through(http, second_url));
    }
    release_scope(&scope);
    char *first_log = http_fixture_stop(first);
    char *second_log = http_fixture_stop(second);
    CHECK(holds(first_log, "GET /small ") && strstr(strstr(first_log, "GET") + 3, "GET") == NULL);
    CHECK(holds(second_log, "GET /small "));
    spisor_memory_release(first_log);
    spisor_memory_release(second_log);
    spisor_memory_release(manifest);
}

/** A literal target is an https url, the scheme's own port standing in for one it does not name. */
static void a_literal_target_is_an_https_origin_with_its_default_port(void) {
    http_route route = small_route();
    http_fixture *server = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char access[512];
    char url[128];
    char origin[96];
    url_of(origin, sizeof origin, "http", http_fixture_port(server), "");
    snprintf(access, sizeof access,
             "[{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"https://127.0.0.1\"}, "
             "{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"%s\"}, "
             "{\"kind\": \"network\", \"mode\": \"listen\", \"target\": \"setting:api\"}, "
             "{\"kind\": \"port\", \"mode\": \"connect\", \"target\": \"setting:api\"}]",
             origin);
    char *manifest = plugin_manifest("literal", access, origin, "");
    CHECK(open_scope(manifest, &scope) == WEIVEL_STATUS_OK);
    const runtime_http *http = http_of(&scope);
    CHECK(http != NULL);
    if (http != NULL) {
        CHECK(access_lets_through(http, "https://127.0.0.1:443/x"));
        CHECK(access_lets_through(http, "https://127.0.0.1/x"));
        runtime_http_request request = request_of("https://127.0.0.1:444/x");
        expect_access_refused(http, &request, "may not reach", "https://127.0.0.1:444");
        url_of(url, sizeof url, "http", http_fixture_port(server), "/small");
        request = request_of(url);
        expect_access_refused(http, &request, "may not reach", origin);
    }
    release_scope(&scope);
    char *log = http_fixture_stop(server);
    CHECK(log != NULL && log[0] == '\0');
    spisor_memory_release(log);
    spisor_memory_release(manifest);
}

static void a_proxy_must_be_declared_as_well(void) {
    http_fixture *proxy = http_fixture_start_proxy();
    weivel_standard_scope undeclared_scope = WEIVEL_INIT(weivel_standard_scope);
    weivel_standard_scope declared_scope = WEIVEL_INIT(weivel_standard_scope);
    char relay[96];
    url_of(relay, sizeof relay, "http", http_fixture_port(proxy), "");
    char *undeclared = plugin_manifest("unrelayed", LITERAL_ACCESS "]", "", relay);
    char *declared = plugin_manifest("relayed", LITERAL_ACCESS ", " RELAY_ACCESS "]", "", relay);
    CHECK(open_scope(undeclared, &undeclared_scope) == WEIVEL_STATUS_OK);
    CHECK(open_scope(declared, &declared_scope) == WEIVEL_STATUS_OK);
    const runtime_http *refused = http_of(&undeclared_scope);
    const runtime_http *relayed = http_of(&declared_scope);
    CHECK(refused != NULL && relayed != NULL);
    if (refused != NULL && relayed != NULL) {
        runtime_http_request request = request_of("https://example.com/v1");
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        request.proxy = relay;
        expect_access_refused(refused, &request, "may not send through the proxy", relay);
        CHECK(open_request(relayed, &request, &response, &refusal) == SPISOR_REFUSED);
        CHECK(!holds(refusal.detail, ACCESS_REFUSAL));
        relayed->release_refusal(relayed->context, &refusal);
    }
    release_scope(&undeclared_scope);
    release_scope(&declared_scope);
    char *log = http_fixture_stop(proxy);
    CHECK(holds(log, "CONNECT example.com:443") && strstr(strstr(log, "CONNECT") + 7, "CONNECT") == NULL);
    spisor_memory_release(log);
    spisor_memory_release(undeclared);
    spisor_memory_release(declared);
}

static void a_plugin_without_network_access_reaches_nothing(void) {
    http_route route = small_route();
    http_fixture *server = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char url[128];
    char origin[96];
    url_of(url, sizeof url, "http", http_fixture_port(server), "/small");
    url_of(origin, sizeof origin, "http", http_fixture_port(server), "");
    char *manifest = write_manifest(&place, "silent.json", "{\"id\": \"silent\"}");
    CHECK(open_scope(manifest, &scope) == WEIVEL_STATUS_OK);
    const runtime_http *http = http_of(&scope);
    CHECK(http != NULL);
    if (http != NULL) {
        runtime_http_request request = request_of(url);
        expect_access_refused(http, &request, "may not reach", origin);
    }
    release_scope(&scope);
    char *log = http_fixture_stop(server);
    CHECK(log != NULL && log[0] == '\0');
    spisor_memory_release(log);
    spisor_memory_release(manifest);
}

/** Opens `path` on `server` through a plugin allowed to reach it, into `scope`, answering its http. */
static const runtime_http *open_on(http_fixture *server, const char *id, weivel_standard_scope *scope,
                                   char **manifest) {
    char base[96];
    url_of(base, sizeof base, "http", http_fixture_port(server), "");
    *manifest = plugin_manifest(id, SETTING_ACCESS, base, "");
    CHECK(open_scope(*manifest, scope) == WEIVEL_STATUS_OK);
    const runtime_http *http = http_of(scope);
    CHECK(http != NULL);
    return http;
}

static void a_body_streams_whole_and_in_order(void) {
    http_route route = large_route("/large", HTTP_ROUTE_BODY_LENGTH);
    http_fixture *server = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    const runtime_http *http = open_on(server, "streamer", &scope, &manifest);
    if (http != NULL) {
        char url[128];
        url_of(url, sizeof url, "http", http_fixture_port(server), "/large");
        runtime_http_request request = request_of(url);
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        char *body = NULL;
        size_t length = 0;
        size_t chunks = 0;
        CHECK(open_request(http, &request, &response, &refusal) == SPISOR_OK);
        CHECK(read_body(http, &response, SLOW_READS, &body, &length, &chunks, &refusal) == SPISOR_NONE);
        CHECK(length == LARGE_BODY_LENGTH && body != NULL && memcmp(body, large_body, LARGE_BODY_LENGTH) == 0);
        CHECK(chunks > SLOW_READS);
        http->release_response(http->context, &response);
        http->release_refusal(http->context, &refusal);
        spisor_memory_release(body);
    }
    release_scope(&scope);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}

static void a_byte_limit_ends_the_body(void) {
    http_route route = large_route("/unbounded", HTTP_ROUTE_UNTIL_CLOSE);
    http_fixture *server = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    const runtime_http *http = open_on(server, "limited", &scope, &manifest);
    if (http != NULL) {
        char url[128];
        url_of(url, sizeof url, "http", http_fixture_port(server), "/unbounded");
        runtime_http_request request = request_of(url);
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        char *body = NULL;
        size_t length = 0;
        size_t chunks = 0;
        spisor_status status;
        request.limited = 1;
        request.byte_limit = BYTE_LIMIT;
        status = open_request(http, &request, &response, &refusal);
        if (status == SPISOR_OK) {
            status = read_body(http, &response, 0, &body, &length, &chunks, &refusal);
        }
        CHECK(status == SPISOR_REFUSED && refusal.detail != NULL && length <= BYTE_LIMIT);
        http->release_response(http->context, &response);
        http->release_refusal(http->context, &refusal);
        spisor_memory_release(body);
    }
    release_scope(&scope);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}

/** A response the server holds, opened through `http` and stopped by `cancel` when it is not NULL. */
static spisor_status open_held(const runtime_http *http, http_fixture *server, runtime_http_cancel *cancel,
                               runtime_http_response *response, spisor_refusal *refusal) {
    char url[128];
    url_of(url, sizeof url, "http", http_fixture_port(server), "/held");
    runtime_http_request request = request_of(url);
    request.cancel = cancel;
    return http->open(http->context, &request, response, refusal);
}

static spisor_status open_held_alone(const runtime_http *http, http_fixture *server, runtime_http_response *response) {
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status = open_held(http, server, NULL, response, &refusal);
    http->release_refusal(http->context, &refusal);
    return status;
}

static runtime_http_cancel *opened_cancel(const runtime_http *http) {
    runtime_http_cancel *cancel = NULL;
    CHECK(http->open_cancel(http->context, &cancel, NULL) == SPISOR_OK && cancel != NULL);
    return cancel;
}

typedef struct delayed_cancel {
    const runtime_http *http;
    runtime_http_cancel *cancel;
    spisor_status status;
} delayed_cancel;

static void cancel_after_a_while(void *argument) {
    delayed_cancel *delayed = argument;
    runtime_pause_milliseconds(CANCEL_DELAY_MILLISECONDS);
    delayed->status = delayed->http->cancel(delayed->http->context, delayed->cancel, NULL);
}

static void a_cancel_from_another_thread_ends_a_waiting_read(void) {
    http_route route = {"/held", 200, NULL, "never sent", 10, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    http_fixture *server = http_fixture_start_holding_body(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    const runtime_http *http = open_on(server, "canceller", &scope, &manifest);
    runtime_http_response response = SPISOR_INIT(runtime_http_response);
    runtime_http_cancel *cancel = http == NULL ? NULL : opened_cancel(http);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    if (cancel != NULL && open_held(http, server, cancel, &response, &refusal) == SPISOR_OK) {
        delayed_cancel delayed = {http, cancel, SPISOR_MALFORMED};
        runtime_thread thread;
        runtime_http_chunk chunk = SPISOR_INIT(runtime_http_chunk);
        CHECK(runtime_thread_start(&thread, cancel_after_a_while, &delayed));
        CHECK(http->read(http->context, &response, &chunk, &refusal) == SPISOR_REFUSED);
        CHECK(holds(refusal.detail, "cancelled") && chunk.storage == NULL);
        runtime_thread_join(&thread);
        CHECK(delayed.status == SPISOR_OK);
        http->release_refusal(http->context, &refusal);
        CHECK(http->read(http->context, &response, &chunk, &refusal) == SPISOR_REFUSED);
        CHECK(holds(refusal.detail, "cancelled"));
        CHECK(http->cancel(http->context, cancel, NULL) == SPISOR_OK);
        http->release_response(http->context, &response);
    } else {
        CHECK(0);
    }
    http->release_refusal(http->context, &refusal);
    if (http != NULL) {
        http->release_cancel(http->context, cancel);
    }
    release_scope(&scope);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}

static void a_cancel_from_another_thread_ends_an_open_waiting_for_its_head(void) {
    http_route route = {"/held", 200, NULL, "never sent", 10, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    http_fixture *server = http_fixture_start_holding_head(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    const runtime_http *http = open_on(server, "headless", &scope, &manifest);
    runtime_http_response response = SPISOR_INIT(runtime_http_response);
    runtime_http_cancel *cancel = http == NULL ? NULL : opened_cancel(http);
    if (cancel != NULL) {
        delayed_cancel delayed = {http, cancel, SPISOR_MALFORMED};
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        runtime_thread thread;
        double started = elapsed_clock_milliseconds();
        CHECK(runtime_thread_start(&thread, cancel_after_a_while, &delayed));
        CHECK(open_held(http, server, cancel, &response, &refusal) == SPISOR_REFUSED);
        CHECK(elapsed_clock_milliseconds() - started < PROMPT_MILLISECONDS);
        CHECK(holds(refusal.detail, "cancelled") && response.storage == NULL);
        runtime_thread_join(&thread);
        CHECK(delayed.status == SPISOR_OK);
        http->release_refusal(http->context, &refusal);
        http->release_cancel(http->context, cancel);
    } else {
        CHECK(0);
    }
    release_scope(&scope);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}

static void a_cancelled_cancel_refuses_the_next_open_unsent(void) {
    http_route route = small_route();
    http_fixture *server = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    const runtime_http *http = open_on(server, "precancelled", &scope, &manifest);
    runtime_http_cancel *cancel = http == NULL ? NULL : opened_cancel(http);
    if (cancel != NULL) {
        char url[128];
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        url_of(url, sizeof url, "http", http_fixture_port(server), "/small");
        runtime_http_request request = request_of(url);
        request.cancel = cancel;
        CHECK(http->cancel(http->context, cancel, NULL) == SPISOR_OK);
        CHECK(http->open(http->context, &request, &response, &refusal) == SPISOR_REFUSED);
        CHECK(holds(refusal.detail, "cancelled") && response.storage == NULL);
        http->release_refusal(http->context, &refusal);
        http->release_cancel(http->context, cancel);
    } else {
        CHECK(0);
    }
    release_scope(&scope);
    char *log = http_fixture_stop(server);
    CHECK(log != NULL && log[0] == '\0');
    spisor_memory_release(log);
    spisor_memory_release(manifest);
}

/** A cancel serves the request whose response is open, and once that response is released it serves the next. */
static void a_cancel_serves_one_request_at_a_time(void) {
    http_route route = small_route();
    http_fixture *server = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    const runtime_http *http = open_on(server, "sharer", &scope, &manifest);
    runtime_http_cancel *cancel = http == NULL ? NULL : opened_cancel(http);
    if (cancel != NULL) {
        char url[128];
        runtime_http_response first = SPISOR_INIT(runtime_http_response);
        runtime_http_response second = SPISOR_INIT(runtime_http_response);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        url_of(url, sizeof url, "http", http_fixture_port(server), "/small");
        runtime_http_request request = request_of(url);
        request.cancel = cancel;
        CHECK(open_request(http, &request, &first, &refusal) == SPISOR_OK);
        CHECK(http->open(http->context, &request, &second, &refusal) == SPISOR_MALFORMED);
        CHECK(holds(refusal.detail, "cancel") && second.storage == NULL);
        http->release_refusal(http->context, &refusal);
        http->release_response(http->context, &first);
        CHECK(open_request(http, &request, &second, &refusal) == SPISOR_OK);
        http->release_response(http->context, &second);
        http->release_refusal(http->context, &refusal);
        http->release_cancel(http->context, cancel);
    } else {
        CHECK(0);
    }
    release_scope(&scope);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}

static void releasing_a_running_response_stops_it_at_once(void) {
    http_route route = {"/held", 200, NULL, "never sent", 10, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    http_fixture *server = http_fixture_start_holding_body(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    const runtime_http *http = open_on(server, "releaser", &scope, &manifest);
    runtime_http_response response = SPISOR_INIT(runtime_http_response);
    int64_t before = spisor_memory_live_blocks();
    if (http != NULL && open_held_alone(http, server, &response) == SPISOR_OK) {
        double started = elapsed_clock_milliseconds();
        http->release_response(http->context, &response);
        CHECK(elapsed_clock_milliseconds() - started < PROMPT_MILLISECONDS);
        CHECK(response.storage == NULL && spisor_memory_live_blocks() == before);
    } else {
        CHECK(0);
    }
    release_scope(&scope);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}

static void releasing_the_scope_ends_every_open_response(void) {
    http_route route = {"/held", 200, NULL, "never sent", 10, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    http_fixture *server = http_fixture_start_holding_body(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    runtime_http_response response = SPISOR_INIT(runtime_http_response);
    char base[96];
    url_of(base, sizeof base, "http", http_fixture_port(server), "");
    char *manifest = plugin_manifest("abandoner", SETTING_ACCESS, base, "");
    int64_t before = spisor_memory_live_blocks();
    CHECK(open_scope(manifest, &scope) == WEIVEL_STATUS_OK);
    const runtime_http *http = http_of(&scope);
    CHECK(http != NULL && open_held_alone(http, server, &response) == SPISOR_OK);
    double started = elapsed_clock_milliseconds();
    release_scope(&scope);
    CHECK(elapsed_clock_milliseconds() - started < PROMPT_MILLISECONDS);
    CHECK(spisor_memory_live_blocks() == before);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}

static void expect_malformed(const runtime_http *http, const runtime_http_request *request,
                             runtime_http_response *response, const char *member) {
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    CHECK(http->open(http->context, request, response, &refusal) == SPISOR_MALFORMED);
    if (member != NULL && !holds(refusal.detail, member)) {
        fprintf(stderr, "expected a refusal naming %s, got \"%s\"\n", member,
                refusal.detail == NULL ? "" : refusal.detail);
        check_failures++;
    }
    http->release_refusal(http->context, &refusal);
}

static void a_request_open_cannot_send_is_malformed(void) {
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = plugin_manifest("malformed", SETTING_ACCESS, "http://127.0.0.1:1", "");
    CHECK(open_scope(manifest, &scope) == WEIVEL_STATUS_OK);
    const runtime_http *http = http_of(&scope);
    if (http != NULL) {
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        runtime_http_request request = request_of("http://127.0.0.1:1/");
        expect_malformed(http, NULL, &response, "short of its first shape");
        request.header_line_count = 1;
        expect_malformed(http, &request, &response, "header_lines");
        request = request_of("http://127.0.0.1:1/");
        request.body_length = 3;
        expect_malformed(http, &request, &response, "body");
        request = request_of("http://127.0.0.1:1/");
        request.limited = 2;
        expect_malformed(http, &request, &response, "limited");
        request = request_of(NULL);
        expect_malformed(http, &request, &response, "url");
        request = request_of("http://127.0.0.1:1/");
        response.status = 7;
        response.header_count = 1;
        expect_malformed(http, &request, &response, "short of its first shape");
        CHECK(response.status == 7);
        runtime_http_chunk chunk = SPISOR_INIT(runtime_http_chunk);
        runtime_http_response closed = SPISOR_INIT(runtime_http_response);
        CHECK(http->read(http->context, &closed, &chunk, NULL) == SPISOR_MALFORMED);
        CHECK(http->cancel(http->context, NULL, NULL) == SPISOR_MALFORMED);
        http->release_response(http->context, &closed);
        http->release_chunk(http->context, &chunk);
    } else {
        CHECK(0);
    }
    release_scope(&scope);
    spisor_memory_release(manifest);
}

int main(void) {
    spisor_json_use_library_allocator();
    download_allow_plain_http(1);
    fill_large_body();
    start_scope_place(&place, "scope-http", "http");
    a_scope_answers_its_plugin_a_described_http();
    a_first_shape_scope_is_answered_no_services();
    a_setting_target_reaches_its_origin();
    an_undeclared_origin_is_refused_before_anything_is_sent();
    a_changed_setting_is_read_again_at_the_next_open();
    a_literal_target_is_an_https_origin_with_its_default_port();
    a_proxy_must_be_declared_as_well();
    a_plugin_without_network_access_reaches_nothing();
    a_body_streams_whole_and_in_order();
    a_byte_limit_ends_the_body();
    a_cancel_from_another_thread_ends_a_waiting_read();
    a_cancel_from_another_thread_ends_an_open_waiting_for_its_head();
    a_cancelled_cancel_refuses_the_next_open_unsent();
    a_cancel_serves_one_request_at_a_time();
    releasing_a_running_response_stops_it_at_once();
    releasing_the_scope_ends_every_open_response();
    a_request_open_cannot_send_is_malformed();
    runtime_scopes_end();
    scope_place_free(&place);
    spisor_memory_release(large_body);
    return check_summary("scope_http_test");
}
