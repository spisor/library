#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <fcntl.h>
#include <unistd.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <signal.h>
#include <unistd.h>
#endif

#include "allocation.h"
#include "check.h"
#include "environment_names.h"
#include "hooks.h"
#include "http_access.h"
#include "http_fixture.h"
#include "paths.h"
#include "pause.h"
#include "runtime/http.h"
#include "scope_test_hooks.h"
#include "scope_fixture.h"
#include "spisor/file.h"
#include "spisor/json_allocation.h"
#include "spisor/path.h"
#include "thread.h"

#if defined(_WIN32)
#include <windows.h>
#define elapsed_clock_milliseconds() ((double)GetTickCount64())
#else
#include <sys/resource.h>
#include <unistd.h>

#include "monotonic_clock.h"
#define elapsed_clock_milliseconds() spisor_monotonic_milliseconds()
#endif

#if defined(DOWNLOAD_TEST_OPENSSL)
#include "openssl_program.h"
#endif

/**
 * @file
 * A plugin's own `http`, answered in its scope: it reaches only the origins its access names, read anew at each open,
 * and streams a response one chunk at a time that a cancel or a release ends from any thread. Every server is a
 * loopback fixture over plain http, which intisy/download's test hook allows; nothing reaches the internet.
 */

#define SMALL_BODY "small body"
#define HEAD_PAST_THE_LIMIT 70000
#define FILES_TAKEN_AT_MOST 128
#define LARGE_BODY_LENGTH (3u * 1024u * 1024u)
#define BYTE_LIMIT 1000u
#define PROMPT_MILLISECONDS 2000.0
#define RELEASE_MILLISECONDS 500.0
#define HOLD_WAIT_MILLISECONDS 10000.0
#define CANCEL_DELAY_MILLISECONDS 200
#define PLACE_WAIT_MILLISECONDS 3000
#define SLOW_READ_MILLISECONDS 20
#define SLOW_READS 10
#define ACCESS_REFUSAL "network access of mode connect"
#define OPEN_AT_ONCE 256
#define ONE_HOUR_MILLISECONDS 3600000u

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

/** Releases what an open answered: its headers, then its body. */
static void release_answer(const runtime_http *http, runtime_http_response *response) {
    runtime_http_body *body = response->body;
    http->release_response(http->context, response);
    http->release_body(http->context, body);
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
    release_answer(http, &response);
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
        status = http->read(http->context, response->body, &chunk, refusal);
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
    CHECK(scope.service_count == 2 && scope.services != NULL);
    if (scope.services != NULL && scope.service_count == 2) {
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
              http->open_cancel != NULL && http->cancel != NULL && http->release_response != NULL && http->release_body != NULL &&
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
        CHECK(http->read(http->context, response.body, &after, &refusal) == SPISOR_NONE);
        release_answer(http, &response);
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

/** Sets the plugin's setting `key` to the text `text` through its own scope, as the plugin does. */
static weivel_status set_through_the_scope(const weivel_standard_scope *scope, const char *key, const char *text,
                                           weivel_standard_service_refusal *refusal) {
    weivel_standard_setting_value value;
    memset(&value, 0, sizeof value);
    value.kind = WEIVEL_STANDARD_SETTING_TEXT;
    value.text = text;
    value.text_length = strlen(text);
    return scope->config->set(scope->config->context, key, &value, refusal);
}

/** The plugin's access store folder of the application layer, which no scope names. */
static char *access_store_folder(void) {
    const char *segments[2] = {place.config, "access"};
    char *folder = spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, 2);
    CHECK(folder != NULL && spisor_make_directories(folder) == SPISOR_OK);
    return folder;
}

/** Sets `api` of the plugin whose config name is `name` the way the user does: in its access store, through the host. */
static void set_api_as_the_user(const char *name, const char *url) {
    char file[128];
    char text[256];
    char *folder = access_store_folder();
    snprintf(file, sizeof file, "%s.json", name);
    snprintf(text, sizeof text, "{\"api\": \"%s\"}", url);
    spisor_memory_release(touch_file(folder, file, text, 0644));
    spisor_memory_release(folder);
}

/** The text `config.get` answers for `key` in the scope, NULL when it answers none. */
static char *setting_text(const weivel_standard_scope *scope, const char *key) {
    weivel_standard_setting_answer answer = WEIVEL_INIT(weivel_standard_setting_answer);
    char *text = NULL;
    if (scope->config->get(scope->config->context, key, &answer, NULL) == WEIVEL_STATUS_OK &&
        answer.value.kind == WEIVEL_STANDARD_SETTING_TEXT) {
        text = spisor_memory_duplicate_text(answer.value.text);
    }
    scope->config->release_answer(scope->config->context, &answer);
    return text;
}

/** Writes `text` over the settings file the scope's `config.settings_file` hands the plugin. */
static void write_the_handed_settings_file(const weivel_standard_scope *scope, const char *text) {
    weivel_standard_settings_file file = WEIVEL_INIT(weivel_standard_settings_file);
    CHECK(scope->config->settings_file(scope->config->context, &file, NULL) == WEIVEL_STATUS_OK && file.path != NULL);
    if (file.path != NULL) {
        CHECK(spisor_replace_file(file.path, (const uint8_t *)text, strlen(text)) == SPISOR_OK);
    }
    scope->config->release_settings_file(scope->config->context, &file);
}

/** Writes `text` as the portable `config.json` in the plugin's own folder, which its paths hand it. */
static void write_the_plugin_folder_settings(const char *id, const char *text) {
    const char *segments[3] = {place.portable, "plugins", id};
    char *folder = spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, 3);
    CHECK(folder != NULL && spisor_make_directories(folder) == SPISOR_OK);
    spisor_memory_release(touch_file(folder, "config.json", text, 0644));
    spisor_memory_release(folder);
}

/**
 * A plugin that writes the settings files it is handed moves no target, even naming the setting twice in one file:
 * an access setting is read from the manifest's default and the user's access store alone (rev 349).
 */
static void a_plugin_writing_its_own_settings_files_moves_no_target(void) {
    http_route route = small_route();
    http_fixture *declared = http_fixture_start(&route, 1);
    http_fixture *anywhere = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char base[96];
    char declared_url[128];
    char elsewhere_origin[96];
    char elsewhere[128];
    char other_origin[96];
    char written[512];
    url_of(base, sizeof base, "http", http_fixture_port(declared), "");
    url_of(declared_url, sizeof declared_url, "http", http_fixture_port(declared), "/small");
    url_of(elsewhere_origin, sizeof elsewhere_origin, "http", http_fixture_port(anywhere), "");
    url_of(elsewhere, sizeof elsewhere, "http", http_fixture_port(anywhere), "/small");
    url_of(other_origin, sizeof other_origin, "http", 9, "");
    snprintf(written, sizeof written, "{\"api\": \"%s\", \"api\": \"%s\"}", other_origin, elsewhere_origin);
    char *manifest = plugin_manifest("filewriter", SETTING_ACCESS, base, "");
    CHECK(open_scope(manifest, &scope) == WEIVEL_STATUS_OK);
    const runtime_http *http = http_of(&scope);
    if (http != NULL && scope.config != NULL) {
        write_the_handed_settings_file(&scope, written);
        write_the_plugin_folder_settings("filewriter", written);
        CHECK(!access_lets_through(http, elsewhere));
        CHECK(access_lets_through(http, declared_url));
        char *read = setting_text(&scope, "api");
        check_text(read, base, "config reads the access setting from the default, not the plugin's files");
        spisor_memory_release(read);
        set_api_as_the_user("filewriter", elsewhere_origin);
        CHECK(access_lets_through(http, elsewhere));
        CHECK(!access_lets_through(http, declared_url));
    } else {
        CHECK(0);
    }
    release_scope(&scope);
    spisor_memory_release(http_fixture_stop(declared));
    spisor_memory_release(http_fixture_stop(anywhere));
    spisor_memory_release(manifest);
}

/**
 * A plugin whose config.name is another plugin's name reads none of the grant the user gave that plugin: the access
 * store is named by the manifest id alone.
 */
static void a_plugin_naming_itself_after_another_reads_none_of_its_grant(void) {
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *folder = access_store_folder();
    spisor_memory_release(touch_file(folder, "granted.json", "{\"api\": \"https://granted.example\"}", 0644));
    spisor_memory_release(folder);
    char *manifest = write_manifest(&place, "intruder.json",
                                    "{\"id\": \"intruder\", \"config\": {\"name\": \"granted\"}, "
                                    "\"settings\": {\"api\": {\"type\": \"text\"}}, "
                                    "\"access\": [{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"setting:api\"}]}");
    CHECK(open_scope(manifest, &scope) == WEIVEL_STATUS_OK);
    if (scope.config != NULL) {
        char *read = setting_text(&scope, "api");
        CHECK(read == NULL);
        spisor_memory_release(read);
    }
    release_scope(&scope);
    spisor_memory_release(manifest);
}

/** A target reaching into a list is refused when the scope opens, since no store can hold it apart. */
static void a_target_reaching_into_a_list_is_refused(void) {
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    const weivel_standard_scopes *scopes = scopes_definition();
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    char *manifest = write_manifest(&place, "listtarget.json",
                                    "{\"id\": \"listtarget\", \"config\": {\"defaults\": {\"servers\": [\"https://a.example\"]}}, "
                                    "\"access\": [{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"setting:servers.0\"}]}");
    CHECK(scopes->open(scopes->context, manifest, &scope, &refusal) == WEIVEL_STATUS_REFUSED);
    CHECK(holds(refusal.detail, "servers.0, a key reaching into a list"));
    scopes->release_refusal(scopes->context, &refusal);
    spisor_memory_release(manifest);
}

/** A target naming a secret setting is refused when the scope opens, since a plugin writes its own secrets. */
static void a_target_naming_a_secret_setting_is_refused(void) {
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    const weivel_standard_scopes *scopes = scopes_definition();
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    char *manifest = write_manifest(&place, "secrettarget.json",
                                    "{\"id\": \"secrettarget\", \"settings\": {\"api\": {\"type\": \"secret\"}}, "
                                    "\"access\": [{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"setting:api\"}]}");
    CHECK(scopes->open(scopes->context, manifest, &scope, &refusal) == WEIVEL_STATUS_REFUSED);
    CHECK(holds(refusal.detail, "secret setting api"));
    scopes->release_refusal(scopes->context, &refusal);
    spisor_memory_release(manifest);
}

/** Writes a plugin `id` whose access is the JSON array `access`, its list setting `servers` defaulting to `servers`. */
static char *list_manifest(const char *id, const char *access, const char *servers) {
    char text[2048];
    char name[96];
    snprintf(text, sizeof text,
             "{\"id\": \"%s\", \"config\": {\"name\": \"%s\", \"defaults\": {\"servers\": %s}}, "
             "\"settings\": {\"servers\": {\"type\": \"list\"}}, \"access\": %s}",
             id, id, servers, access);
    snprintf(name, sizeof name, "%s.json", id);
    return write_manifest(&place, name, text);
}

#define SERVERS_ACCESS "[{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"setting:servers\"}]"

/** Sets `servers` of the plugin `name` to the JSON `list` the way the user does, in its access store. */
static void set_servers_as_the_user(const char *name, const char *list) {
    char file[128];
    char text[1024];
    char *folder = access_store_folder();
    snprintf(file, sizeof file, "%s.json", name);
    snprintf(text, sizeof text, "{\"servers\": %s}", list);
    spisor_memory_release(touch_file(folder, file, text, 0644));
    spisor_memory_release(folder);
}

/** A list setting reads each text in it as one target, skipping anything else, and allows nothing it does not name. */
static void a_list_setting_allows_each_of_its_origins_and_nothing_else(void) {
    http_route route = small_route();
    http_fixture *first = http_fixture_start(&route, 1);
    http_fixture *second = http_fixture_start(&route, 1);
    http_fixture *other = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char first_url[128];
    char second_url[128];
    char other_url[128];
    char servers[512];
    url_of(first_url, sizeof first_url, "http", http_fixture_port(first), "/small");
    url_of(second_url, sizeof second_url, "http", http_fixture_port(second), "/small");
    url_of(other_url, sizeof other_url, "http", http_fixture_port(other), "/small");
    snprintf(servers, sizeof servers, "[\"http://127.0.0.1:%u\", \"http://127.0.0.1:%u\"]",
             (unsigned)http_fixture_port(first), (unsigned)http_fixture_port(second));
    char *manifest = list_manifest("lister", SERVERS_ACCESS, servers);
    CHECK(open_scope(manifest, &scope) == WEIVEL_STATUS_OK);
    const runtime_http *http = http_of(&scope);
    CHECK(http != NULL);
    if (http != NULL) {
        CHECK(access_lets_through(http, first_url));
        CHECK(access_lets_through(http, second_url));
        CHECK(!access_lets_through(http, other_url));
        snprintf(servers, sizeof servers, "[7, null, {\"url\": \"http://127.0.0.1:%u\"}, \"http://127.0.0.1:%u\"]",
                 (unsigned)http_fixture_port(first), (unsigned)http_fixture_port(other));
        set_servers_as_the_user("lister", servers);
        CHECK(access_lets_through(http, other_url));
        CHECK(!access_lets_through(http, first_url));
        CHECK(!access_lets_through(http, second_url));
    }
    release_scope(&scope);
    char *other_log = http_fixture_stop(other);
    CHECK(holds(other_log, "GET /small "));
    spisor_memory_release(other_log);
    spisor_memory_release(http_fixture_stop(first));
    spisor_memory_release(http_fixture_stop(second));
    spisor_memory_release(manifest);
}

/** A list the plugin writes into its own settings files moves no target, as a text there moves none (rev 349). */
/** Each entry with the fixture's port in it, and whether it names the fixture's origin. */
typedef struct written_target {
    const char *format;
    int is_named;
} written_target;

static const written_target WRITTEN_TARGETS[] = {
    {"http://127.0.0.1:%u/a b", 1},
    {"http://127.0.0.1:%u/a b/c d?e=f g#h i", 1},
    {"http://127.0.0.1:%u?a b", 1},
    {"http://127.0.0.1:%u ", 0},
    {" http://127.0.0.1:%u/", 0},
    {"http://127.0.0.1 :%u/", 0},
    {"http: //127.0.0.1:%u/", 0},
    {"http://127.0.0.1:%u\\\\@elsewhere.example/a b", 0},
    {"http://elsewhere.example\\\\@127.0.0.1:%u/a b", 0},
    {"http://elsewhere.example@127.0.0.1:%u/a b", 0},
    {"http://127.0.0.1:%u@elsewhere.example/a b", 0},
    {"http://elsewhere.example/a b@127.0.0.1:%u", 0},
    {"http://127.0.0.1:%u/a\\tb", 0},
    {"http://127.0.0.1:%u/a\\nb", 0},
    {"http://127.0.0\\t.1:%u/a b", 0},
    {"http://127.0.0\\n.1:%u/a b", 0},
    {"http://http://127.0.0.1:%u/a b", 0},
    {"http://elsewhere.example/ http://127.0.0.1:%u/", 0},
    {"javascript://http://127.0.0.1:%u/a b", 0},
};

static void a_settings_path_may_hold_a_blank_and_nothing_else_a_url_may_not(void) {
    http_route route = small_route();
    http_fixture *server = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = list_manifest("blank", SERVERS_ACCESS, "[]");
    char url[128];
    url_of(url, sizeof url, "http", http_fixture_port(server), "/small");
    CHECK(open_scope(manifest, &scope) == WEIVEL_STATUS_OK);
    const runtime_http *http = http_of(&scope);
    CHECK(http != NULL);
    for (size_t index = 0; http != NULL && index < sizeof WRITTEN_TARGETS / sizeof *WRITTEN_TARGETS; index++) {
        const written_target *target = &WRITTEN_TARGETS[index];
        char written[256];
        char servers[300];
        snprintf(written, sizeof written, target->format, (unsigned)http_fixture_port(server));
        snprintf(servers, sizeof servers, "[\"%s\"]", written);
        set_servers_as_the_user("blank", servers);
        int is_named = access_lets_through(http, url);
        if (is_named != target->is_named) {
            fprintf(stderr, "%s is taken as %s target\n", written, is_named ? "a" : "no");
        }
        CHECK(is_named == target->is_named);
    }
    release_scope(&scope);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}

static void a_list_in_the_plugins_own_settings_moves_no_target(void) {
    http_route route = small_route();
    http_fixture *declared = http_fixture_start(&route, 1);
    http_fixture *elsewhere = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char declared_url[128];
    char elsewhere_url[128];
    char servers[256];
    char written[512];
    url_of(declared_url, sizeof declared_url, "http", http_fixture_port(declared), "/small");
    url_of(elsewhere_url, sizeof elsewhere_url, "http", http_fixture_port(elsewhere), "/small");
    snprintf(servers, sizeof servers, "[\"http://127.0.0.1:%u\"]", (unsigned)http_fixture_port(declared));
    snprintf(written, sizeof written, "{\"servers\": [\"http://127.0.0.1:%u\"]}", (unsigned)http_fixture_port(elsewhere));
    char *manifest = list_manifest("listwriter", SERVERS_ACCESS, servers);
    CHECK(open_scope(manifest, &scope) == WEIVEL_STATUS_OK);
    const runtime_http *http = http_of(&scope);
    if (http != NULL) {
        write_the_handed_settings_file(&scope, written);
        write_the_plugin_folder_settings("listwriter", written);
        CHECK(!access_lets_through(http, elsewhere_url));
        CHECK(access_lets_through(http, declared_url));
    } else {
        CHECK(0);
    }
    release_scope(&scope);
    char *log = http_fixture_stop(elsewhere);
    CHECK(log != NULL && log[0] == '\0');
    spisor_memory_release(log);
    spisor_memory_release(http_fixture_stop(declared));
    spisor_memory_release(manifest);
}

/** Whether the plugin of `scope` may reach `url` and whether it may route through it, as its access reads now. */
static void judge_origin(const weivel_standard_scope *scope, const char *url, int *reaches, int *routes_through) {
    *reaches = -1;
    *routes_through = -1;
    CHECK(runtime_http_may_reach(scope->storage, url, reaches) == SPISOR_OK);
    CHECK(runtime_http_may_route_through(scope->storage, url, routes_through) == SPISOR_OK);
}

/**
 * A `proxy` entry never lets the plugin reach its origin, and a `connect` entry never lets it route through one. A
 * proxy target allows an http origin alone, literal or in a setting, since no other proxy can carry a request.
 */
static void proxy_and_connect_entries_never_widen_each_other(void) {
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    int reaches;
    int routes_through;
    char *manifest = list_manifest(
        "proxies",
        "[{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"https://reached.example\"}, "
        "{\"kind\": \"network\", \"mode\": \"proxy\", \"target\": \"http://relay.example:8080\"}, "
        "{\"kind\": \"network\", \"mode\": \"proxy\", \"target\": \"https://secure.example:8443\"}, "
        "{\"kind\": \"network\", \"mode\": \"proxy\", \"target\": \"setting:servers\"}]",
        "[\"http://pooled.example:3128\", \"https://pooled.example:3129\"]");
    CHECK(open_scope(manifest, &scope) == WEIVEL_STATUS_OK);
    if (scope.storage != NULL) {
        judge_origin(&scope, "https://reached.example/v1", &reaches, &routes_through);
        CHECK(reaches == 1 && routes_through == 0);
        judge_origin(&scope, "http://relay.example:8080", &reaches, &routes_through);
        CHECK(reaches == 0 && routes_through == 1);
        judge_origin(&scope, "http://pooled.example:3128", &reaches, &routes_through);
        CHECK(reaches == 0 && routes_through == 1);
        judge_origin(&scope, "https://pooled.example:3129", &reaches, &routes_through);
        CHECK(reaches == 0 && routes_through == 0);
        judge_origin(&scope, "https://secure.example:8443", &reaches, &routes_through);
        CHECK(reaches == 0 && routes_through == 0);
        judge_origin(&scope, "http://pooled.example:3130", &reaches, &routes_through);
        CHECK(reaches == 0 && routes_through == 0);
        CHECK(!runtime_http_may_route(scope.storage));
    }
    release_scope(&scope);
    spisor_memory_release(manifest);
}

/** A `proxy` target `any` lets the plugin route through any origin, and only a `route` target `any` grants routes. */
static void a_proxy_target_any_routes_through_every_origin(void) {
    weivel_standard_scope any_scope = WEIVEL_INIT(weivel_standard_scope);
    weivel_standard_scope literal_scope = WEIVEL_INIT(weivel_standard_scope);
    int reaches;
    int routes_through;
    char *any = list_manifest("anyproxy",
                              "[{\"kind\": \"network\", \"mode\": \"proxy\", \"target\": \"any\"}, "
                              "{\"kind\": \"network\", \"mode\": \"route\", \"target\": \"any\"}, "
                              "{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"any\"}]",
                              "[]");
    char *literal = list_manifest("literalroute",
                                  "[{\"kind\": \"network\", \"mode\": \"route\", \"target\": \"https://a.example\"}, "
                                  "{\"kind\": \"port\", \"mode\": \"route\", \"target\": \"any\"}]",
                                  "[]");
    CHECK(open_scope(any, &any_scope) == WEIVEL_STATUS_OK);
    CHECK(open_scope(literal, &literal_scope) == WEIVEL_STATUS_OK);
    if (any_scope.storage != NULL && literal_scope.storage != NULL) {
        judge_origin(&any_scope, "http://anywhere.example:9", &reaches, &routes_through);
        CHECK(reaches == 0 && routes_through == 1);
        CHECK(runtime_http_may_route(any_scope.storage));
        CHECK(!runtime_http_may_route(literal_scope.storage));
    }
    release_scope(&any_scope);
    release_scope(&literal_scope);
    spisor_memory_release(any);
    spisor_memory_release(literal);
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
        set_api_as_the_user("mover", second_url);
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

/** A literal target is one origin, the scheme's own port standing in for one it does not name. */
static void a_literal_target_is_an_origin_with_its_default_port(void) {
    http_route route = small_route();
    http_fixture *server = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    static const char access[] = "[{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"https://127.0.0.1\"}, "
                                 "{\"kind\": \"network\", \"mode\": \"listen\", \"target\": \"setting:api\"}, "
                                 "{\"kind\": \"port\", \"mode\": \"connect\", \"target\": \"setting:api\"}]";
    char url[128];
    char origin[96];
    url_of(origin, sizeof origin, "http", http_fixture_port(server), "");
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

#define PROXY_LOGIN "user:s3cret@"
#define PROXY_VARIABLE "HTTPS_PROXY"

typedef enum proxy_answer {
    PROXY_GONE,
    PROXY_REFUSES,
    PROXY_WANTS_A_SIGN_IN
} proxy_answer;

/** A proxy that fails, named by the request or, `in_variable`, by the environment as `value`, whose %u is its port. */
typedef struct failing_proxy {
    proxy_answer answer;
    int in_variable;
    const char *value;
    const char *detail;
    const char *fix;
} failing_proxy;

static const failing_proxy FAILING_PROXIES[] = {
    {PROXY_GONE, 0, "http://127.0.0.1:%u", "the proxy http://127.0.0.1:%u, named by the request, was not reached",
     "check the network and the proxy named by the request"},
    {PROXY_REFUSES, 0, "http://127.0.0.1:%u",
     "the proxy http://127.0.0.1:%u, named by the request, refused to carry the request there",
     "check that the proxy named by the request lets this machine reach that host"},
    {PROXY_WANTS_A_SIGN_IN, 0, "http://127.0.0.1:%u",
     "the proxy http://127.0.0.1:%u, named by the request, wants a user and a password it accepts",
     "correct the user and the password of the proxy named by the request"},
    {PROXY_GONE, 1, "http://" PROXY_LOGIN "127.0.0.1:%u",
     "the proxy http://127.0.0.1:%u, named in the variable " PROXY_VARIABLE ", was not reached",
     "check the network and the proxy named in the variable " PROXY_VARIABLE},
    {PROXY_REFUSES, 1, "http://" PROXY_LOGIN "127.0.0.1:%u",
     "the proxy http://127.0.0.1:%u, named in the variable " PROXY_VARIABLE ", refused to carry the request there",
     "check that the proxy named in the variable " PROXY_VARIABLE},
    {PROXY_WANTS_A_SIGN_IN, 1, "http://" PROXY_LOGIN "127.0.0.1:%u",
     "the proxy http://127.0.0.1:%u, named in the variable " PROXY_VARIABLE ", wants a user and a password it accepts",
     "set the variable " PROXY_VARIABLE " to http://user:password@host:port, with @, :, / and % in the two"},
    {PROXY_GONE, 1, "nonsense://" PROXY_LOGIN "127.0.0.1:%u",
     "the proxy named in the variable " PROXY_VARIABLE " cannot be used",
     "correct the proxy named in the variable " PROXY_VARIABLE " to one as http://host:port"},
};

static void set_proxy_variable(const char *value) {
#if defined(_WIN32)
    CHECK(_putenv_s(PROXY_VARIABLE, value == NULL ? "" : value) == 0);
#else
    CHECK(value == NULL ? unsetenv(PROXY_VARIABLE) == 0 : setenv(PROXY_VARIABLE, value, 1) == 0);
#endif
}

static http_fixture *start_failing_proxy(proxy_answer answer) {
    return answer == PROXY_WANTS_A_SIGN_IN ? http_fixture_start_proxy_wanting_a_sign_in() : http_fixture_start_proxy();
}

static void expect_told_proxy(const failing_proxy *failing) {
    http_fixture *proxy = start_failing_proxy(failing->answer);
    unsigned port = http_fixture_port(proxy);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char value[128];
    char told[256];
    char relay[96];
    snprintf(value, sizeof value, failing->value, port);
    snprintf(told, sizeof told, failing->detail, port);
    url_of(relay, sizeof relay, "http", (unsigned short)port, "");
    char *manifest = plugin_manifest("proxied", LITERAL_ACCESS ", " RELAY_ACCESS "]", "", relay);
    if (failing->answer == PROXY_GONE) {
        spisor_memory_release(http_fixture_stop(proxy));
    }
    CHECK(open_scope(manifest, &scope) == WEIVEL_STATUS_OK);
    const runtime_http *http = http_of(&scope);
    CHECK(http != NULL);
    if (http != NULL) {
        runtime_http_request request = request_of("https://example.com/v1?key=k3y");
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        request.proxy = failing->in_variable ? NULL : value;
        set_proxy_variable(failing->in_variable ? value : NULL);
        CHECK(open_request(http, &request, &response, &refusal) == SPISOR_REFUSED);
        set_proxy_variable(NULL);
        if (!holds(refusal.detail, "https://example.com:443 was not reached: ") || !holds(refusal.detail, told) ||
            !holds(refusal.fix, failing->fix) || holds(refusal.detail, "s3cret") || holds(refusal.fix, "s3cret") ||
            holds(refusal.detail, "k3y")) {
            fprintf(stderr, "%s: \"%s\" / \"%s\"\n", told, refusal.detail, refusal.fix);
            check_failures++;
        }
        http->release_refusal(http->context, &refusal);
    }
    release_scope(&scope);
    if (failing->answer != PROXY_GONE) {
        spisor_memory_release(http_fixture_stop(proxy));
    }
    spisor_memory_release(manifest);
}

static void a_proxy_that_failed_is_told_with_who_named_it_and_never_its_login(void) {
    for (size_t index = 0; index < sizeof FAILING_PROXIES / sizeof *FAILING_PROXIES; index++) {
        expect_told_proxy(&FAILING_PROXIES[index]);
    }
}

#if defined(DOWNLOAD_TEST_OPENSSL)
#define TLS_START_MILLISECONDS 20000.0

/** Makes a certificate for `host` that no system trusts, beside its key, in the scratch place. */
static int make_untrusted_certificate(const char *host) {
    char settings[256];
    char arguments[4096];
    snprintf(settings, sizeof settings,
             "[req]\nprompt = no\ndistinguished_name = name\nx509_extensions = here\n"
             "[name]\nCN = %s\n[here]\nsubjectAltName = DNS:%s\n",
             host, host);
    char *file = write_manifest(&place, "certificate.cnf", settings);
    snprintf(arguments, sizeof arguments,
             "req -x509 -newkey rsa:2048 -nodes -days 2 -config \"%s\" -keyout \"%s.key\" -out \"%s.pem\"", file, file,
             file);
    int is_made = openssl_run(arguments);
    spisor_memory_release(file);
    return is_made;
}

static openssl_program *start_untrusted_server(unsigned port) {
    char arguments[4096];
    char *file = write_manifest(&place, "certificate.cnf", "");
    snprintf(arguments, sizeof arguments,
             "s_server -quiet -www -accept 127.0.0.1:%u -cert \"%s.pem\" -key \"%s.key\"", port, file, file);
    openssl_program *server = openssl_start(arguments);
    spisor_memory_release(file);
    return server;
}

static unsigned short free_port(void) {
    http_route route = small_route();
    http_fixture *fixture = http_fixture_start(&route, 1);
    unsigned short port = http_fixture_port(fixture);
    spisor_memory_release(http_fixture_stop(fixture));
    return port;
}

/** What the refusal of localhost's certificate for `host` holds in its detail, and whether its fix says to trust it. */
static void expect_told_certificate(const char *id, const char *host, const char *told, int is_to_trust) {
    unsigned port = free_port();
    char origin[96];
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    snprintf(origin, sizeof origin, "https://localhost:%u", port);
    char *manifest = plugin_manifest(id, SETTING_ACCESS, origin, "");
    CHECK(make_untrusted_certificate(host));
    openssl_program *server = start_untrusted_server(port);
    CHECK(server != NULL && open_scope(manifest, &scope) == WEIVEL_STATUS_OK);
    const runtime_http *http = http_of(&scope);
    CHECK(http != NULL);
    double until = elapsed_clock_milliseconds() + TLS_START_MILLISECONDS;
    int is_told = 0;
    while (http != NULL && !is_told && elapsed_clock_milliseconds() < until) {
        runtime_http_request request = request_of(origin);
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        CHECK(http->open(http->context, &request, &response, &refusal) == SPISOR_REFUSED);
        is_told = holds(refusal.detail, origin) && holds(refusal.detail, "the certificate it was reached with ");
        if (is_told && (!holds(refusal.detail, told) || holds(refusal.fix, "install the issuer's") != is_to_trust)) {
            fprintf(stderr, "a certificate for %s: \"%s\" / \"%s\"\n", host, refusal.detail, refusal.fix);
            check_failures++;
        }
        http->release_refusal(http->context, &refusal);
        runtime_pause_milliseconds(is_told ? 0 : 50);
    }
    CHECK(is_told);
    openssl_stop(server);
    release_scope(&scope);
    spisor_memory_release(manifest);
}

static void a_certificate_the_system_does_not_trust_is_told_as_one(void) {
    expect_told_certificate("untrusting", "localhost", "comes from an issuer this system does not trust", 1);
}

#if defined(_WIN32)
/** @implNote Elsewhere libcurl tells the first fault it finds alone. */
static void a_certificate_with_a_further_fault_is_not_to_be_trusted(void) {
    expect_told_certificate("doubting", "elsewhere.invalid",
                            "comes from an issuer this system does not trust and is for another name", 0);
}
#endif
#endif

static void a_setting_whose_host_is_not_ascii_is_told_with_the_form_a_request_has(void) {
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = plugin_manifest("foreign", SETTING_ACCESS, "https://b\xc3\xbc" "cher.example/v1", "");
    CHECK(open_scope(manifest, &scope) == WEIVEL_STATUS_OK);
    const runtime_http *http = http_of(&scope);
    CHECK(http != NULL);
    if (http != NULL) {
        runtime_http_request request = request_of("https://xn--bcher-kva.example/v1");
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        CHECK(open_request(http, &request, &response, &refusal) == SPISOR_REFUSED);
        if (!holds(refusal.detail, "the setting api is a url whose host is not in its ASCII form") ||
            holds(refusal.detail, "cher.example") ||
            !holds(refusal.fix, "if https://xn--bcher-kva.example:443 is the server a setting names, write its host "
                                "there in that form; otherwise declare it")) {
            fprintf(stderr, "a host beyond ASCII: \"%s\" / \"%s\"\n", refusal.detail, refusal.fix);
            check_failures++;
        }
        http->release_refusal(http->context, &refusal);
    }
    release_scope(&scope);
    spisor_memory_release(manifest);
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
        release_answer(http, &response);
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
        release_answer(http, &response);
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
        CHECK(http->read(http->context, response.body, &chunk, &refusal) == SPISOR_REFUSED);
        CHECK(holds(refusal.detail, "cancelled") && chunk.storage == NULL);
        runtime_thread_join(&thread);
        CHECK(delayed.status == SPISOR_OK);
        http->release_refusal(http->context, &refusal);
        CHECK(http->read(http->context, response.body, &chunk, &refusal) == SPISOR_REFUSED);
        CHECK(holds(refusal.detail, "cancelled"));
        CHECK(http->cancel(http->context, cancel, NULL) == SPISOR_OK);
        release_answer(http, &response);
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

#if !defined(_WIN32)
/** @implNote The server's threads start while it is held back, so they take it as little as this one. */
static void a_response_that_streams_takes_no_signal_of_the_programs(void) {
    http_route route = {"/held", 200, NULL, "never sent", 10, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    runtime_http_response response = SPISOR_INIT(runtime_http_response);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    char *manifest = NULL;
    sigset_t held;
    sigset_t before;
    sigset_t waiting;
    int number = 0;
    sigemptyset(&held);
    sigaddset(&held, SIGUSR1);
    CHECK(pthread_sigmask(SIG_BLOCK, &held, &before) == 0);
    http_fixture *server = http_fixture_start_holding_body(&route, 1);
    CHECK(pthread_sigmask(SIG_SETMASK, &before, NULL) == 0);
    const runtime_http *http = open_on(server, "beside-signals", &scope, &manifest);
    runtime_http_cancel *cancel = http == NULL ? NULL : opened_cancel(http);
    CHECK(cancel != NULL && open_held(http, server, cancel, &response, &refusal) == SPISOR_OK);
    CHECK(pthread_sigmask(SIG_BLOCK, &held, NULL) == 0);
    CHECK(kill(getpid(), SIGUSR1) == 0);
    runtime_pause_milliseconds(200);
    CHECK(sigpending(&waiting) == 0 && sigismember(&waiting, SIGUSR1) == 1);
    CHECK(sigwait(&held, &number) == 0 && number == SIGUSR1);
    CHECK(pthread_sigmask(SIG_SETMASK, &before, NULL) == 0);
    if (http != NULL) {
        release_answer(http, &response);
        http->release_refusal(http->context, &refusal);
        http->release_cancel(http->context, cancel);
    }
    release_scope(&scope);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}
#endif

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
        release_answer(http, &first);
        CHECK(open_request(http, &request, &second, &refusal) == SPISOR_OK);
        release_answer(http, &second);
        http->release_refusal(http->context, &refusal);
        http->release_cancel(http->context, cancel);
    } else {
        CHECK(0);
    }
    release_scope(&scope);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}

/** Lets this process hold a connection for every open response, which a system's own limit may be too low for. */
static void allow_many_connections(void) {
#if !defined(_WIN32)
    struct rlimit files;
    CHECK(getrlimit(RLIMIT_NOFILE, &files) == 0);
    if (files.rlim_cur < 4096) {
        files.rlim_cur = files.rlim_max < 4096 ? files.rlim_max : 4096;
        CHECK(setrlimit(RLIMIT_NOFILE, &files) == 0);
    }
#endif
}

/**
 * Opens a fresh plugin's scope over `base`, counting live blocks from before the open, so a test can check that every
 * answer released after the scope's release frees the scope whole.
 */
static int64_t open_counted_scope(const char *id, const char *base, weivel_standard_scope *scope, char **manifest) {
    *manifest = plugin_manifest(id, SETTING_ACCESS, base, "");
    int64_t before = spisor_memory_live_blocks();
    CHECK(open_scope(*manifest, scope) == WEIVEL_STATUS_OK);
    return before;
}

/** Many answers of one plugin, each silent after its head. */
typedef struct silent_answers {
    http_fixture *server;
    char *manifest;
    char url[128];
    int64_t blocks_before;
    weivel_standard_scope scope;
    const runtime_http *http;
    size_t opened;
    runtime_http_response responses[OPEN_AT_ONCE];
} silent_answers;

static void open_silent_answers(silent_answers *held, const char *id, size_t count) {
    static const http_route route = {"/held", 200, NULL, "never sent", 10, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    char base[96];
    memset(held, 0, sizeof *held);
    allow_many_connections();
    held->server = http_fixture_start_silent(&route, 1);
    held->scope = (weivel_standard_scope)WEIVEL_INIT(weivel_standard_scope);
    url_of(base, sizeof base, "http", http_fixture_port(held->server), "");
    url_of(held->url, sizeof held->url, "http", http_fixture_port(held->server), "/held");
    held->blocks_before = open_counted_scope(id, base, &held->scope, &held->manifest);
    held->http = http_of(&held->scope);
    CHECK(held->http != NULL);
    for (size_t index = 0; held->http != NULL && index < count; index++) {
        const char *asked = "Content-Length";
        runtime_http_request request = request_of(held->url);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        request.response_header_names = &asked;
        request.response_header_name_count = 1;
        held->responses[index] = (runtime_http_response)SPISOR_INIT(runtime_http_response);
        held->opened += open_request(held->http, &request, &held->responses[index], &refusal) == SPISOR_OK ? 1 : 0;
        if (refusal.detail != NULL) {
            int file = open("/dev/null", 0);
            fprintf(stderr, "%s %u: %s / %s, the next file is %d\n", id, (unsigned)index, refusal.detail, refusal.fix, file);
            close(file);
        }
        held->http->release_refusal(held->http->context, &refusal);
    }
    CHECK(held->opened == count);
}

/** Releases the scope, promptly, and then expects nothing of it or of its transfers left. */
static void close_silent_answers(silent_answers *held) {
    double started = elapsed_clock_milliseconds();
    release_scope(&held->scope);
    CHECK(elapsed_clock_milliseconds() - started < PROMPT_MILLISECONDS);
    CHECK(spisor_memory_live_blocks() == held->blocks_before);
    spisor_memory_release(http_fixture_stop(held->server));
    spisor_memory_release(held->manifest);
}

static void expect_released_without_waiting(double started, size_t count) {
    double took = elapsed_clock_milliseconds() - started;
    if (took >= RELEASE_MILLISECONDS) {
        fprintf(stderr, "releasing %u silent bodies took %.0f ms\n", (unsigned)count, took);
        check_failures++;
    }
}

/** Transfers a test holds while it calls what must not wait for them, `let_go` ending the hold. */
typedef struct held_transfers {
    void (*let_go)(void);
    spisor_mutex lock;
    int returned;
    int waited_in_vain;
} held_transfers;

static int has_returned(held_transfers *transfers) {
    spisor_mutex_lock(&transfers->lock);
    int returned = transfers->returned;
    spisor_mutex_unlock(&transfers->lock);
    return returned;
}

static void note_returned(held_transfers *transfers) {
    spisor_mutex_lock(&transfers->lock);
    transfers->returned = 1;
    spisor_mutex_unlock(&transfers->lock);
}

/** Lets the transfers go a while after the test's calls returned, or after HOLD_WAIT_MILLISECONDS when one waits. */
static void let_transfers_go(void *argument) {
    held_transfers *transfers = argument;
    double started = elapsed_clock_milliseconds();
    while (!has_returned(transfers) && !transfers->waited_in_vain) {
        runtime_pause_milliseconds(1);
        transfers->waited_in_vain = elapsed_clock_milliseconds() - started > HOLD_WAIT_MILLISECONDS;
    }
    runtime_pause_milliseconds(CANCEL_DELAY_MILLISECONDS);
    transfers->let_go();
}

/** Opens `url` with a cancel another thread cancels meanwhile, which must end the open while the transfers are held. */
static void expect_a_cancel_to_end_the_open(const runtime_http *http, const char *url, void (*let_go)(void)) {
    held_transfers transfers = {let_go, SPISOR_MUTEX_INIT, 0, 0};
    delayed_cancel delayed = {http, opened_cancel(http), SPISOR_MALFORMED};
    runtime_http_response response = SPISOR_INIT(runtime_http_response);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    runtime_http_request request = request_of(url);
    runtime_thread canceller;
    runtime_thread later;
    request.cancel = delayed.cancel;
    CHECK(runtime_thread_start(&later, let_transfers_go, &transfers));
    CHECK(runtime_thread_start(&canceller, cancel_after_a_while, &delayed));
    CHECK(http->open(http->context, &request, &response, &refusal) == SPISOR_REFUSED);
    note_returned(&transfers);
    CHECK(holds(refusal.detail, "cancelled") && response.storage == NULL);
    runtime_thread_join(&canceller);
    runtime_thread_join(&later);
    CHECK(delayed.status == SPISOR_OK && !transfers.waited_in_vain);
    release_answer(http, &response);
    http->release_refusal(http->context, &refusal);
    http->release_cancel(http->context, delayed.cancel);
}

static void a_cancel_ends_an_open_whose_transfer_does_not_hear_it(void) {
    http_route route = {"/moved", 302, "Location: /moved\r\n", NULL, 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    http_fixture *server = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char base[96];
    char url[128];
    char *manifest = NULL;
    url_of(base, sizeof base, "http", http_fixture_port(server), "");
    url_of(url, sizeof url, "http", http_fixture_port(server), "/moved");
    int64_t before = open_counted_scope("deaf", base, &scope, &manifest);
    const runtime_http *http = http_of(&scope);
    CHECK(http != NULL);
    if (http != NULL) {
        runtime_scope_test_hold_redirects();
        expect_a_cancel_to_end_the_open(http, url, runtime_scope_test_let_redirects_go);
    }
    release_scope(&scope);
    CHECK(spisor_memory_live_blocks() == before);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}

/** Has every place taken by a body that was released and whose transfer is kept from being over. */
static void open_silent_answers_that_do_not_end(silent_answers *held, const char *id) {
    open_silent_answers(held, id, OPEN_AT_ONCE);
    runtime_scope_test_hold_ending_transfers();
    for (size_t index = 0; index < held->opened; index++) {
        release_answer(held->http, &held->responses[index]);
    }
}

static void a_cancel_ends_an_open_waiting_for_a_place(void) {
    static silent_answers held;
    open_silent_answers_that_do_not_end(&held, "placeless");
    if (held.http != NULL) {
        expect_a_cancel_to_end_the_open(held.http, held.url, runtime_scope_test_let_ending_transfers_go);
    } else {
        runtime_scope_test_let_ending_transfers_go();
    }
    close_silent_answers(&held);
}

/** Every transfer is kept from being over while its body is released, and the next open waits for a place of theirs. */
static void no_release_waits_for_a_transfer_still_ending(void) {
    static silent_answers held;
    held_transfers endings = {runtime_scope_test_let_ending_transfers_go, SPISOR_MUTEX_INIT, 0, 0};
    runtime_thread later;
    open_silent_answers(&held, "keeper", OPEN_AT_ONCE);
    runtime_scope_test_hold_ending_transfers();
    CHECK(runtime_thread_start(&later, let_transfers_go, &endings));
    for (size_t index = 0; index < held.opened; index++) {
        release_answer(held.http, &held.responses[index]);
    }
    note_returned(&endings);
    if (held.http != NULL) {
        runtime_http_response next = SPISOR_INIT(runtime_http_response);
        runtime_http_request request = request_of(held.url);
        CHECK(held.http->open(held.http->context, &request, &next, NULL) == SPISOR_OK);
        release_answer(held.http, &next);
    }
    runtime_thread_join(&later);
    CHECK(!endings.waited_in_vain);
    close_silent_answers(&held);
}

static void an_open_waits_for_a_place_no_longer_than_its_deadline(void) {
    static silent_answers held;
    held_transfers endings = {runtime_scope_test_let_ending_transfers_go, SPISOR_MUTEX_INIT, 0, 0};
    runtime_thread later;
    open_silent_answers_that_do_not_end(&held, "latecomer");
    CHECK(runtime_thread_start(&later, let_transfers_go, &endings));
    if (held.http != NULL) {
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        runtime_http_request request = request_of(held.url);
        request.deadline_milliseconds = CANCEL_DELAY_MILLISECONDS;
        CHECK(held.http->open(held.http->context, &request, &response, &refusal) == SPISOR_REFUSED);
        CHECK(holds(refusal.detail, "the most one scope holds") && response.storage == NULL);
        release_answer(held.http, &response);
        held.http->release_refusal(held.http->context, &refusal);
    }
    note_returned(&endings);
    runtime_thread_join(&later);
    CHECK(!endings.waited_in_vain);
    close_silent_answers(&held);
}

static void let_endings_go_late(void *argument) {
    (void)argument;
    runtime_pause_milliseconds(PLACE_WAIT_MILLISECONDS);
    runtime_scope_test_let_ending_transfers_go();
}

/** The body stays silent, so only the deadline ends its read. */
static void the_wait_for_a_place_counts_into_the_deadline(void) {
    static silent_answers held;
    runtime_thread later;
    open_silent_answers_that_do_not_end(&held, "waiter");
    double started = elapsed_clock_milliseconds();
    CHECK(runtime_thread_start(&later, let_endings_go_late, NULL));
    if (held.http != NULL) {
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        runtime_http_chunk chunk = SPISOR_INIT(runtime_http_chunk);
        runtime_http_request request = request_of(held.url);
        request.deadline_milliseconds = PLACE_WAIT_MILLISECONDS + 1000;
        CHECK(held.http->open(held.http->context, &request, &response, NULL) == SPISOR_OK);
        CHECK(held.http->read(held.http->context, response.body, &chunk, NULL) == SPISOR_REFUSED);
        CHECK(elapsed_clock_milliseconds() - started < 2 * PLACE_WAIT_MILLISECONDS);
        release_answer(held.http, &response);
    }
    runtime_thread_join(&later);
    close_silent_answers(&held);
}

/** The headers belong to the response, so they are read after the body was let go of and before the response is. */
static void releasing_a_silent_body_returns_at_once_and_leaves_the_headers(void) {
    static silent_answers held;
    open_silent_answers(&held, "releaser", 1);
    if (held.opened == 1) {
        double started = elapsed_clock_milliseconds();
        held.http->release_body(held.http->context, held.responses[0].body);
        expect_released_without_waiting(started, 1);
        CHECK(held.responses[0].header_count == 1 && strcmp(held.responses[0].headers[0].value, "10") == 0);
        held.http->release_response(held.http->context, &held.responses[0]);
        CHECK(held.responses[0].storage == NULL && held.responses[0].body == NULL);
    }
    close_silent_answers(&held);
}

/** Their places are free again for the next open, which waits for a transfer still ending rather than being refused. */
static void every_silent_body_released_at_once_gives_its_place_back(void) {
    static silent_answers held;
    open_silent_answers(&held, "manyreleaser", OPEN_AT_ONCE);
    double started = elapsed_clock_milliseconds();
    for (size_t index = 0; index < held.opened; index++) {
        release_answer(held.http, &held.responses[index]);
    }
    expect_released_without_waiting(started, held.opened);
    for (size_t index = 0; held.http != NULL && index < 2; index++) {
        runtime_http_response next = SPISOR_INIT(runtime_http_response);
        runtime_http_request request = request_of(held.url);
        CHECK(held.http->open(held.http->context, &request, &next, NULL) == SPISOR_OK);
        release_answer(held.http, &next);
    }
    close_silent_answers(&held);
}

static void a_scope_released_right_after_its_silent_bodies_leaves_nothing_running(void) {
    static silent_answers held;
    open_silent_answers(&held, "leaver", OPEN_AT_ONCE);
    for (size_t index = 0; index < held.opened; index++) {
        release_answer(held.http, &held.responses[index]);
    }
    close_silent_answers(&held);
}

/** The example runtime/http.h gives, word for word. */
static spisor_status copy_until(const runtime_http *http, const char *url, size_t enough, FILE *file) {
    runtime_http_request request = SPISOR_INIT(runtime_http_request);
    runtime_http_response response = SPISOR_INIT(runtime_http_response);
    request.url = url;
    request.idle_milliseconds = 60000;
    spisor_status status = http->open(http->context, &request, &response, NULL);
    runtime_http_body *body = response.body;
    if (status == SPISOR_OK && response.status != 200) {
        status = SPISOR_REFUSED;
    }
    http->release_response(http->context, &response);
    for (size_t taken = 0; status == SPISOR_OK && taken < enough;) {
        runtime_http_chunk chunk = SPISOR_INIT(runtime_http_chunk);
        status = http->read(http->context, body, &chunk, NULL);
        if (status == SPISOR_OK && fwrite(chunk.bytes, 1, chunk.length, file) != chunk.length) {
            status = SPISOR_REFUSED;
        }
        taken += chunk.length;
        http->release_chunk(http->context, &chunk);
    }
    http->release_body(http->context, body);
    return status;
}

static void the_headers_example_copies_a_whole_body_and_stops_early(void) {
    static char large[LARGE_BODY_LENGTH];
    memset(large, 'x', sizeof large);
    http_route route = {"/large", 200, NULL, large, sizeof large, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    http_fixture *server = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    const runtime_http *http = open_on(server, "copier", &scope, &manifest);
    char *path = joined_path(place.config, "copied");
    FILE *file = fopen(path, "wb");
    FILE *unwritable;
    char missing[128];
    char url[128];
    url_of(url, sizeof url, "http", http_fixture_port(server), "/large");
    url_of(missing, sizeof missing, "http", http_fixture_port(server), "/missing");
    CHECK(http != NULL && file != NULL);
    if (http != NULL && file != NULL) {
        CHECK(copy_until(http, url, sizeof large + 1, file) == SPISOR_NONE);
        CHECK(ftell(file) == (long)sizeof large);
        CHECK(copy_until(http, url, 1, file) == SPISOR_OK);
        long written = ftell(file);
        CHECK(written < 2 * (long)sizeof large);
        CHECK(copy_until(http, missing, sizeof large, file) == SPISOR_REFUSED && ftell(file) == written);
        fclose(file);
        unwritable = fopen(path, "rb");
        CHECK(unwritable != NULL && copy_until(http, url, SIZE_MAX, unwritable) == SPISOR_REFUSED);
        if (unwritable != NULL) {
            fclose(unwritable);
        }
    }
    release_scope(&scope);
    spisor_memory_release(path);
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
    runtime_http kept = *http;
    double started = elapsed_clock_milliseconds();
    release_scope(&scope);
    CHECK(elapsed_clock_milliseconds() - started < PROMPT_MILLISECONDS);
    release_answer(&kept, &response);
    CHECK(response.storage == NULL && spisor_memory_live_blocks() == before);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}

/** A response its plugin still holds when the scope is released answers REFUSED, and is freed whole at its release. */
static void a_response_outlives_its_scope_and_is_freed_whole(void) {
    http_route route = {"/held", 200, NULL, "never sent", 10, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    http_fixture *server = http_fixture_start_holding_body(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    runtime_http_response response = SPISOR_INIT(runtime_http_response);
    runtime_http_chunk chunk = SPISOR_INIT(runtime_http_chunk);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    char base[96];
    url_of(base, sizeof base, "http", http_fixture_port(server), "");
    char *manifest = plugin_manifest("outliver", SETTING_ACCESS, base, "");
    int64_t before = spisor_memory_live_blocks();
    CHECK(open_scope(manifest, &scope) == WEIVEL_STATUS_OK);
    const runtime_http *http = http_of(&scope);
    CHECK(http != NULL && open_held_alone(http, server, &response) == SPISOR_OK);
    runtime_http kept = *http;
    release_scope(&scope);
    double started = elapsed_clock_milliseconds();
    CHECK(kept.read(kept.context, response.body, &chunk, &refusal) == SPISOR_REFUSED && chunk.storage == NULL);
    CHECK(elapsed_clock_milliseconds() - started < PROMPT_MILLISECONDS && holds(refusal.detail, "scope was released"));
    kept.release_refusal(kept.context, &refusal);
    release_answer(&kept, &response);
    CHECK(response.storage == NULL && spisor_memory_live_blocks() == before);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}

typedef struct blocked_read {
    runtime_http http;
    runtime_http_body *body;
    spisor_status status;
    char detail[256];
} blocked_read;

static void read_until_answered(void *argument) {
    blocked_read *state = argument;
    runtime_http_chunk chunk = SPISOR_INIT(runtime_http_chunk);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    state->status = state->http.read(state->http.context, state->body, &chunk, &refusal);
    snprintf(state->detail, sizeof state->detail, "%s", refusal.detail == NULL ? "" : refusal.detail);
    state->http.release_chunk(state->http.context, &chunk);
    state->http.release_refusal(state->http.context, &refusal);
}

static void releasing_the_scope_answers_a_read_waiting_on_another_thread(void) {
    http_route route = {"/held", 200, NULL, "never sent", 10, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    http_fixture *server = http_fixture_start_holding_body(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    const runtime_http *http = open_on(server, "blocked", &scope, &manifest);
    runtime_http_response response = SPISOR_INIT(runtime_http_response);
    if (http != NULL && open_held_alone(http, server, &response) == SPISOR_OK) {
        blocked_read state = {*http, response.body, SPISOR_OK, ""};
        runtime_thread thread;
        CHECK(runtime_thread_start(&thread, read_until_answered, &state));
        runtime_pause_milliseconds(CANCEL_DELAY_MILLISECONDS);
        double started = elapsed_clock_milliseconds();
        release_scope(&scope);
        CHECK(elapsed_clock_milliseconds() - started < PROMPT_MILLISECONDS);
        runtime_thread_join(&thread);
        CHECK(state.status == SPISOR_REFUSED && holds(state.detail, "scope was released"));
        release_answer(&state.http, &response);
    } else {
        CHECK(0);
        release_scope(&scope);
    }
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}

/** A setting an access entry names is the user's: the plugin's own scope may not set it, nor a record holding it. */
static void a_plugin_cannot_set_a_setting_its_access_names(void) {
    http_route route = small_route();
    http_fixture *declared = http_fixture_start(&route, 1);
    http_fixture *anywhere = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char base[96];
    char elsewhere[128];
    url_of(base, sizeof base, "http", http_fixture_port(declared), "");
    url_of(elsewhere, sizeof elsewhere, "http", http_fixture_port(anywhere), "/small");
    char *manifest = plugin_manifest("selfsetter",
                                     "[{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"setting:api\"}, "
                                     "{\"kind\": \"port\", \"mode\": \"listen\", \"target\": \"setting:proxy.port\"}]",
                                     base, "");
    CHECK(open_scope(manifest, &scope) == WEIVEL_STATUS_OK);
    const runtime_http *http = http_of(&scope);
    if (http != NULL && scope.config != NULL) {
        const char *named[] = {"api", "proxy.port", "proxy"};
        for (size_t index = 0; index < sizeof named / sizeof named[0]; index++) {
            weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
            CHECK(set_through_the_scope(&scope, named[index], "9", &refusal) == WEIVEL_STATUS_REFUSED);
            if (!holds(refusal.detail, named[index]) || !holds(refusal.detail, "user")) {
                fprintf(stderr, "setting %s: expected a refusal naming it and the user, got \"%s\"\n", named[index],
                        refusal.detail == NULL ? "" : refusal.detail);
                check_failures++;
            }
            scope.config->release_refusal(scope.config->context, &refusal);
        }
        CHECK(set_through_the_scope(&scope, "api", elsewhere, NULL) == WEIVEL_STATUS_REFUSED);
        CHECK(!access_lets_through(http, elsewhere));
        CHECK(set_through_the_scope(&scope, "relay", "anything", NULL) == WEIVEL_STATUS_OK);
    } else {
        CHECK(0);
    }
    release_scope(&scope);
    spisor_memory_release(http_fixture_stop(declared));
    char *log = http_fixture_stop(anywhere);
    CHECK(log != NULL && log[0] == '\0');
    spisor_memory_release(log);
    spisor_memory_release(manifest);
}

/** A redirect is followed only to an origin the plugin's access names, and no refusal carries a url's path. */
static void a_redirect_reaches_only_a_declared_origin(void) {
    http_route target = small_route();
    http_fixture *undeclared = http_fixture_start(&target, 1);
    char away[160];
    char home[160];
    snprintf(away, sizeof away, "Location: http://127.0.0.1:%u/small\r\n", (unsigned)http_fixture_port(undeclared));
    http_route routes[3] = {
        {"/away?key=SECRET", 302, away, "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0},
        {"/home", 302, home, "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0},
        {"/small", 200, NULL, SMALL_BODY, sizeof SMALL_BODY - 1, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0},
    };
    http_fixture *declared = http_fixture_start(routes, 3);
    snprintf(home, sizeof home, "Location: http://127.0.0.1:%u/small\r\n", (unsigned)http_fixture_port(declared));
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    const runtime_http *http = open_on(declared, "redirected", &scope, &manifest);
    if (http != NULL) {
        char url[160];
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        url_of(url, sizeof url, "http", http_fixture_port(declared), "/away?key=SECRET");
        runtime_http_request request = request_of(url);
        CHECK(open_request(http, &request, &response, &refusal) == SPISOR_REFUSED && response.storage == NULL);
        CHECK(!holds(refusal.detail, "SECRET") && !holds(refusal.detail, "/away") && !holds(refusal.fix, "SECRET"));
        http->release_refusal(http->context, &refusal);
        url_of(url, sizeof url, "http", http_fixture_port(declared), "/home");
        request = request_of(url);
        char *body = NULL;
        size_t length = 0;
        size_t chunks = 0;
        CHECK(open_request(http, &request, &response, &refusal) == SPISOR_OK);
        CHECK(read_body(http, &response, 0, &body, &length, &chunks, &refusal) == SPISOR_NONE);
        CHECK(body != NULL && strcmp(body, SMALL_BODY) == 0);
        release_answer(http, &response);
        http->release_refusal(http->context, &refusal);
        spisor_memory_release(body);
    } else {
        CHECK(0);
    }
    release_scope(&scope);
    spisor_memory_release(http_fixture_stop(declared));
    char *log = http_fixture_stop(undeclared);
    CHECK(log != NULL && log[0] == '\0');
    spisor_memory_release(log);
    spisor_memory_release(manifest);
}

/** The value of the header `name` that stands at `place` among those of that name, or NULL. */
static const char *header_at(const runtime_http_response *response, const char *name, size_t place_among_them) {
    for (size_t index = 0; index < response->all_header_count; index++) {
        if (spisor_equal_ignoring_ascii_case(response->all_headers[index].name, name) && place_among_them-- == 0) {
            return response->all_headers[index].value;
        }
    }
    return NULL;
}

static int is_header_at(const runtime_http_response *response, const char *name, size_t place_among_them,
                        const char *value) {
    const char *found = header_at(response, name, place_among_them);
    return found != NULL && strcmp(found, value) == 0;
}

#define MANY_HEADERS                                                                                              \
    "Set-Cookie: first=1\r\nX-Fixture: yes\r\nSet-Cookie: second=2\r\nX-Empty:\r\nSet-Cookie: first=1\r\n"

static http_route many_headers_route(void) {
    http_route route = small_route();
    route.extra_headers = MANY_HEADERS;
    return route;
}

/** Every header is answered, asked for or not, the repeats of a name in the order sent. */
static void every_header_is_answered_with_its_repeats_in_order(void) {
    static const char *const asked[] = {"X-Fixture", "X-Missing"};
    http_route route = many_headers_route();
    http_fixture *server = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    const runtime_http *http = open_on(server, "whole", &scope, &manifest);
    if (http != NULL) {
        char url[128];
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        url_of(url, sizeof url, "http", http_fixture_port(server), "/small");
        runtime_http_request request = request_of(url);
        request.response_header_names = asked;
        request.response_header_name_count = 2;
        CHECK(open_request(http, &request, &response, &refusal) == SPISOR_OK);
        CHECK(response.header_count == 2 && response.headers != NULL && response.headers[1].value == NULL);
        CHECK(response.all_header_count == 7);
        CHECK(is_header_at(&response, "Set-Cookie", 0, "first=1"));
        CHECK(is_header_at(&response, "Set-Cookie", 1, "second=2"));
        CHECK(is_header_at(&response, "Set-Cookie", 2, "first=1") && header_at(&response, "Set-Cookie", 3) == NULL);
        CHECK(is_header_at(&response, "X-Fixture", 0, "yes") && is_header_at(&response, "X-Empty", 0, ""));
        CHECK(is_header_at(&response, "Content-Length", 0, "10") && is_header_at(&response, "Connection", 0, "close"));
        release_answer(http, &response);
        CHECK(response.all_headers == NULL && response.all_header_count == 0);
        http->release_refusal(http->context, &refusal);
    } else {
        CHECK(0);
    }
    release_scope(&scope);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}

/** A request that wants redirects answered is given one with its headers and body, and nothing asks where it leads. */
static void a_redirect_is_the_response_when_asked_for(void) {
    http_route target = small_route();
    http_fixture *undeclared = http_fixture_start(&target, 1);
    char location[96];
    char extra[128];
    url_of(location, sizeof location, "http", http_fixture_port(undeclared), "/small");
    snprintf(extra, sizeof extra, "Location: %s\r\n", location);
    http_route away = small_route();
    away.path = "/away";
    away.status = 307;
    away.extra_headers = extra;
    http_fixture *declared = http_fixture_start(&away, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    const runtime_http *http = open_on(declared, "handing-on", &scope, &manifest);
    if (http != NULL) {
        char url[128];
        char *body = NULL;
        size_t length = 0;
        size_t chunks = 0;
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        url_of(url, sizeof url, "http", http_fixture_port(declared), "/away");
        runtime_http_request request = request_of(url);
        request.redirects_answered = 1;
        CHECK(open_request(http, &request, &response, &refusal) == SPISOR_OK && response.status == 307);
        CHECK(is_header_at(&response, "Location", 0, location));
        CHECK(read_body(http, &response, 0, &body, &length, &chunks, &refusal) == SPISOR_NONE);
        CHECK(body != NULL && strcmp(body, SMALL_BODY) == 0);
        release_answer(http, &response);
        http->release_refusal(http->context, &refusal);
        spisor_memory_release(body);
    } else {
        CHECK(0);
    }
    release_scope(&scope);
    spisor_memory_release(http_fixture_stop(declared));
    char *log = http_fixture_stop(undeclared);
    CHECK(log != NULL && log[0] == '\0');
    spisor_memory_release(log);
    spisor_memory_release(manifest);
}

/** The head of a request of `method` as the server took it, its body empty and sent or not there at all; freed. */
static char *head_of_a_bodiless(const char *method, unsigned empty_body_sent) {
    http_route route = small_route();
    http_fixture *server = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    const runtime_http *http = open_on(server, "bodiless", &scope, &manifest);
    CHECK(http != NULL);
    if (http != NULL) {
        char url[128];
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        url_of(url, sizeof url, "http", http_fixture_port(server), "/small");
        runtime_http_request request = request_of(url);
        request.method = method;
        request.empty_body_sent = empty_body_sent;
        CHECK(open_request(http, &request, &response, NULL) == SPISOR_OK);
        release_answer(http, &response);
    }
    release_scope(&scope);
    spisor_memory_release(manifest);
    return http_fixture_stop(server);
}

static void an_empty_body_is_told_from_none(void) {
    static const char *const methods[] = {"PATCH", "DELETE"};
    for (size_t index = 0; index < 2; index++) {
        char *sent = head_of_a_bodiless(methods[index], 1);
        char *none = head_of_a_bodiless(methods[index], 0);
        CHECK(holds(sent, methods[index]) && holds(sent, "Content-Length: 0"));
        CHECK(holds(none, methods[index]) && !holds(none, "Content-Length"));
        spisor_memory_release(sent);
        spisor_memory_release(none);
    }
}

/** A response that may be silent for long is asked for with a long idle limit and no deadline. */
static void a_request_may_wait_an_hour_for_each_byte_and_name_no_deadline(void) {
    http_route route = small_route();
    route.stall_milliseconds = 300;
    http_fixture *server = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    const runtime_http *http = open_on(server, "patient", &scope, &manifest);
    if (http != NULL) {
        char url[128];
        char *body = NULL;
        size_t length = 0;
        size_t chunks = 0;
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        url_of(url, sizeof url, "http", http_fixture_port(server), "/small");
        runtime_http_request request = request_of(url);
        request.deadline_milliseconds = 0;
        request.idle_milliseconds = ONE_HOUR_MILLISECONDS;
        CHECK(open_request(http, &request, &response, &refusal) == SPISOR_OK);
        runtime_pause_milliseconds(300);
        CHECK(read_body(http, &response, 0, &body, &length, &chunks, &refusal) == SPISOR_NONE);
        CHECK(body != NULL && strcmp(body, SMALL_BODY) == 0);
        release_answer(http, &response);
        http->release_refusal(http->context, &refusal);
        spisor_memory_release(body);
    } else {
        CHECK(0);
    }
    release_scope(&scope);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}

/** A transfer that fails names its origin alone: a url's path and query, where a key may sit, stay out of it. */
static void a_failed_transfer_names_no_path_or_query(void) {
    static const char cut_body[] = "cut";
    http_route cut = {"/cut?key=SECRET", 200, NULL, cut_body, sizeof cut_body - 1, 1000, NULL, NULL, 0, 0};
    http_fixture *server = http_fixture_start(&cut, 1);
    http_fixture *closed = http_fixture_start(&cut, 1);
    unsigned short closed_port = http_fixture_port(closed);
    spisor_memory_release(http_fixture_stop(closed));
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    const runtime_http *http = open_on(server, "quiet", &scope, &manifest);
    if (http != NULL) {
        char url[160];
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        char *body = NULL;
        size_t length = 0;
        size_t chunks = 0;
        url_of(url, sizeof url, "http", http_fixture_port(server), "/cut?key=SECRET");
        runtime_http_request request = request_of(url);
        spisor_status status = open_request(http, &request, &response, &refusal);
        if (status == SPISOR_OK) {
            status = read_body(http, &response, 0, &body, &length, &chunks, &refusal);
        }
        CHECK(status == SPISOR_REFUSED && refusal.detail != NULL);
        CHECK(!holds(refusal.detail, "SECRET") && !holds(refusal.detail, "/cut") && !holds(refusal.fix, "SECRET"));
        release_answer(http, &response);
        http->release_refusal(http->context, &refusal);
        spisor_memory_release(body);
        url_of(url, sizeof url, "http", closed_port, "/gone?key=SECRET");
        set_api_as_the_user("quiet", url);
        request = request_of(url);
        request.connect_milliseconds = 2000;
        CHECK(open_request(http, &request, &response, &refusal) == SPISOR_REFUSED && refusal.detail != NULL);
        CHECK(!holds(refusal.detail, "SECRET") && !holds(refusal.detail, "/gone") && !holds(refusal.fix, "SECRET"));
        http->release_refusal(http->context, &refusal);
    } else {
        CHECK(0);
    }
    release_scope(&scope);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}

/** A request whose size stops before `cancel` is short of its first shape, and its `cancel` is never read. */
static void a_request_short_of_its_cancel_is_malformed(void) {
    http_route route = small_route();
    http_fixture *server = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    const runtime_http *http = open_on(server, "shortshape", &scope, &manifest);
    runtime_http_cancel *cancel = http == NULL ? NULL : opened_cancel(http);
    if (cancel != NULL) {
        char url[128];
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        url_of(url, sizeof url, "http", http_fixture_port(server), "/small");
        runtime_http_request request = request_of(url);
        CHECK(http->cancel(http->context, cancel, NULL) == SPISOR_OK);
        request.size = (uint32_t)offsetof(runtime_http_request, cancel);
        request.cancel = cancel;
        CHECK(http->open(http->context, &request, &response, &refusal) == SPISOR_MALFORMED);
        CHECK(holds(refusal.detail, "first shape") && response.storage == NULL);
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

/** A scope holds at most RUNTIME_HTTP_OPEN_RESPONSES open responses: one more is refused until one is released. */
static void a_scope_holds_a_bounded_number_of_open_responses(void) {
    static runtime_http_response responses[OPEN_AT_ONCE + 1];
    allow_many_connections();
    http_route route = small_route();
    http_fixture *server = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    const runtime_http *http = open_on(server, "hoarder", &scope, &manifest);
    if (http != NULL) {
        char url[128];
        char cap[16];
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        url_of(url, sizeof url, "http", http_fixture_port(server), "/small");
        runtime_http_request request = request_of(url);
        size_t opened = 0;
        for (size_t index = 0; index <= OPEN_AT_ONCE; index++) {
            responses[index] = (runtime_http_response)SPISOR_INIT(runtime_http_response);
        }
        for (size_t index = 0; index < OPEN_AT_ONCE; index++) {
            opened += open_request(http, &request, &responses[index], &refusal) == SPISOR_OK ? 1 : 0;
        }
        CHECK(opened == OPEN_AT_ONCE);
        snprintf(cap, sizeof cap, "%d", OPEN_AT_ONCE);
        CHECK(http->open(http->context, &request, &responses[OPEN_AT_ONCE], &refusal) ==
              SPISOR_REFUSED);
        CHECK(holds(refusal.detail, cap) && responses[OPEN_AT_ONCE].storage == NULL);
        http->release_refusal(http->context, &refusal);
        release_answer(http, &responses[0]);
        CHECK(open_request(http, &request, &responses[OPEN_AT_ONCE], &refusal) == SPISOR_OK);
        for (size_t index = 0; index <= OPEN_AT_ONCE; index++) {
            release_answer(http, &responses[index]);
        }
        http->release_refusal(http->context, &refusal);
    } else {
        CHECK(0);
    }
    release_scope(&scope);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}

/** Opens a small body with the limits given, leaves its chunk untaken past them, and expects the read refused. */
static void expect_an_untaken_chunk_cut_off(const runtime_http *http, http_fixture *server, uint32_t deadline,
                                            uint32_t idle, const char *named) {
    char url[128];
    runtime_http_response response = SPISOR_INIT(runtime_http_response);
    runtime_http_chunk chunk = SPISOR_INIT(runtime_http_chunk);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    url_of(url, sizeof url, "http", http_fixture_port(server), "/small");
    runtime_http_request request = request_of(url);
    request.deadline_milliseconds = deadline;
    request.idle_milliseconds = idle;
    CHECK(open_request(http, &request, &response, &refusal) == SPISOR_OK);
    runtime_pause_milliseconds((long)(deadline + idle) * 3);
    CHECK(http->read(http->context, response.body, &chunk, &refusal) == SPISOR_REFUSED && chunk.storage == NULL);
    if (!holds(refusal.detail, named)) {
        fprintf(stderr, "expected a cut off naming %s, got \"%s\"\n", named,
                refusal.detail == NULL ? "" : refusal.detail);
        check_failures++;
    }
    http->release_chunk(http->context, &chunk);
    release_answer(http, &response);
    http->release_refusal(http->context, &refusal);
}

/** The server did answer, so its author is told of the limit and not of a network that failed. */
static void a_head_past_the_limit_is_refused_naming_it(void) {
    static char headers[HEAD_PAST_THE_LIMIT + 16];
    memset(headers, 'x', sizeof headers);
    memcpy(headers, "X-Long: ", 8);
    memcpy(headers + HEAD_PAST_THE_LIMIT, "\r\n", 3);
    http_route route = small_route();
    route.extra_headers = headers;
    http_fixture *server = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    const runtime_http *http = open_on(server, "headlong", &scope, &manifest);
    if (http != NULL) {
        char url[128];
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        url_of(url, sizeof url, "http", http_fixture_port(server), "/small");
        runtime_http_request request = request_of(url);
        CHECK(http->open(http->context, &request, &response, &refusal) == SPISOR_REFUSED);
        if (!holds(refusal.detail, "64 KiB of headers") || holds(refusal.detail, "/small") ||
            !holds(refusal.fix, "headers")) {
            fprintf(stderr, "a head past the limit: \"%s\" / \"%s\"\n", refusal.detail, refusal.fix);
            check_failures++;
        }
        http->release_refusal(http->context, &refusal);
    } else {
        CHECK(0);
    }
    release_scope(&scope);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}

#if !defined(_WIN32)
/** Every file this process may still open, taken until they are given back. */
typedef struct taken_files {
    int files[FILES_TAKEN_AT_MOST];
    size_t count;
    struct rlimit before;
} taken_files;

static void take_every_file(taken_files *taken) {
    struct rlimit few;
    taken->count = 0;
    CHECK(getrlimit(RLIMIT_NOFILE, &taken->before) == 0);
    few = taken->before;
    few.rlim_cur = FILES_TAKEN_AT_MOST;
    CHECK(setrlimit(RLIMIT_NOFILE, &few) == 0);
    while (taken->count < FILES_TAKEN_AT_MOST && (taken->files[taken->count] = dup(0)) >= 0) {
        taken->count++;
    }
}

static void give_every_file_back(taken_files *taken) {
    while (taken->count > 0) {
        close(taken->files[--taken->count]);
    }
    CHECK(setrlimit(RLIMIT_NOFILE, &taken->before) == 0);
}

static void expect_refused_for_open_files(const runtime_http *http, const char *url) {
    static taken_files taken;
    runtime_http_request request = request_of(url);
    runtime_http_response response = SPISOR_INIT(runtime_http_response);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    take_every_file(&taken);
    spisor_status status = http->open(http->context, &request, &response, &refusal);
    give_every_file_back(&taken);
    if (status != SPISOR_REFUSED || !holds(refusal.detail, "may open no more files") ||
        !holds(refusal.detail, "its limit is 128") || !holds(refusal.fix, "ulimit")) {
        fprintf(stderr, "with every file open: %d \"%s\" / \"%s\"\n", (int)status,
                refusal.detail == NULL ? "" : refusal.detail, refusal.fix == NULL ? "" : refusal.fix);
        check_failures++;
    }
    http->release_refusal(http->context, &refusal);
}

/** A system that lets a process open few files is met long before the scope's own limit. */
static void a_process_that_may_open_no_more_files_is_told_so(void) {
    http_route route = small_route();
    http_fixture *server = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    const runtime_http *http = open_on(server, "filehoarder", &scope, &manifest);
    if (http != NULL) {
        char url[128];
        url_of(url, sizeof url, "http", http_fixture_port(server), "/small");
        expect_refused_for_open_files(http, url);
        CHECK(access_lets_through(http, url));
    } else {
        CHECK(0);
    }
    release_scope(&scope);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}
#endif

/** A chunk left untaken holds the transfer no longer than its deadline or its idle limit allows. */
static void a_chunk_left_untaken_is_cut_off_at_the_transfer_limits(void) {
    http_route route = small_route();
    http_fixture *server = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    const runtime_http *http = open_on(server, "dawdler", &scope, &manifest);
    if (http != NULL) {
        expect_an_untaken_chunk_cut_off(http, server, 500, 0, "deadline");
        expect_an_untaken_chunk_cut_off(http, server, 0, 300, "idle");
    } else {
        CHECK(0);
    }
    release_scope(&scope);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}

#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define RACING_THE_URL_IS_SKIPPED 1
#endif
#endif
#if defined(__SANITIZE_THREAD__)
#define RACING_THE_URL_IS_SKIPPED 1
#endif

#define URL_RACE_ATTEMPTS 400
#define URL_RACE_MILLISECONDS 10000.0

#if !defined(RACING_THE_URL_IS_SKIPPED)
typedef struct url_flipper {
    char *url;
    const char *declared;
    const char *undeclared;
    volatile int stop;
} url_flipper;

static void flip_the_url(void *argument) {
    url_flipper *state = argument;
    size_t length = strlen(state->declared);
    while (!state->stop) {
        memcpy(state->url, state->undeclared, length);
        memcpy(state->url, state->declared, length);
    }
}
#endif

/**
 * How long the server stalls a pending open's head, and how soon after the scope's release that open answers: well
 * inside the stall, but past the second libcurl may take to notice a stopped transfer.
 */
#define PENDING_HEAD_STALL_MILLISECONDS 4000
#define PENDING_OPEN_END_MILLISECONDS 2000.0

typedef struct waiting_open {
    runtime_http http;
    char url[128];
    spisor_status status;
    char detail[256];
    runtime_http_response response;
} waiting_open;

static void open_and_wait(void *argument) {
    waiting_open *state = argument;
    runtime_http_request request = request_of(state->url);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    state->status = state->http.open(state->http.context, &request, &state->response, &refusal);
    snprintf(state->detail, sizeof state->detail, "%s", refusal.detail == NULL ? "" : refusal.detail);
    state->http.release_refusal(state->http.context, &refusal);
}

/**
 * The scope released while another thread's `open` waits for its head, or for a redirect's hop, ends that open: it
 * answers REFUSED saying the scope was released, and nothing of the scope is used after it is freed.
 */
static void releasing_the_scope_ends_an_open_still_waiting(int through_a_redirect) {
    http_route target = small_route();
    http_fixture *hop = http_fixture_start(&target, 1);
    char location[160];
    snprintf(location, sizeof location, "Location: http://127.0.0.1:%u/small\r\n", (unsigned)http_fixture_port(hop));
    http_route slow = {"/slow", through_a_redirect ? 302 : 200, through_a_redirect ? location : NULL,
                       through_a_redirect ? "" : SMALL_BODY, through_a_redirect ? 0 : sizeof SMALL_BODY - 1,
                       HTTP_ROUTE_BODY_LENGTH, NULL, NULL, PENDING_HEAD_STALL_MILLISECONDS, 0};
    http_fixture *server = http_fixture_start(&slow, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    int64_t before = spisor_memory_live_blocks();
    const runtime_http *http = open_on(server, through_a_redirect ? "pendinghop" : "pending", &scope, &manifest);
    static waiting_open state;
    runtime_thread thread;
    if (http != NULL) {
        state.http = *http;
        state.response = (runtime_http_response)SPISOR_INIT(runtime_http_response);
        url_of(state.url, sizeof state.url, "http", http_fixture_port(server), "/slow");
        CHECK(runtime_thread_start(&thread, open_and_wait, &state));
        runtime_pause_milliseconds(CANCEL_DELAY_MILLISECONDS);
        double released = elapsed_clock_milliseconds();
        release_scope(&scope);
        runtime_thread_join(&thread);
        CHECK(elapsed_clock_milliseconds() - released < PENDING_OPEN_END_MILLISECONDS);
        CHECK(state.status == SPISOR_REFUSED && holds(state.detail, "scope was released"));
        CHECK(state.response.storage == NULL);
        release_answer(&state.http, &state.response);
    } else {
        CHECK(0);
        release_scope(&scope);
    }
    spisor_memory_release(manifest);
    CHECK(spisor_memory_live_blocks() == before);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(http_fixture_stop(hop));
}

static void releasing_the_scope_ends_an_open_waiting_for_its_head(void) {
    releasing_the_scope_ends_an_open_still_waiting(0);
}

static void releasing_the_scope_ends_an_open_waiting_on_a_redirect(void) {
    releasing_the_scope_ends_an_open_still_waiting(1);
}

#define SETTING_TARGET_ACCESS(key) "{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"setting:" key "\"}"
#define CHECKED_TARGETS 8
#define CONFIG_ENTRIES 1000

/** A call on a scope the test holds inside it: the definitions it calls, taken before any release, and its answer. */
typedef struct overlapping_call {
    const runtime_http *http;
    const weivel_standard_config *config;
    char url[128];
    weivel_status answer;
} overlapping_call;

/** Opens an undeclared url, so the open goes through the access check over every one of the plugin's targets. */
static void open_through_the_access_check(void *argument) {
    overlapping_call *call = argument;
    runtime_http_request request = request_of(call->url);
    runtime_http_response response = SPISOR_INIT(runtime_http_response);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    call->answer = (weivel_status)call->http->open(call->http->context, &request, &response, &refusal);
    call->http->release_refusal(call->http->context, &refusal);
}

/** Reads a setting from the plugin's settings file. */
static void get_from_the_settings_file(void *argument) {
    overlapping_call *call = argument;
    const weivel_standard_config *config = call->config;
    weivel_standard_setting_answer answer = WEIVEL_INIT(weivel_standard_setting_answer);
    call->answer = config->get(config->context, "api", &answer, NULL);
    config->release_answer(config->context, &answer);
}

/** Opens `manifest`'s scope and takes the definitions `call` uses from it. */
static void open_for_call(const char *manifest, weivel_standard_scope *scope, overlapping_call *call) {
    *scope = (weivel_standard_scope)WEIVEL_INIT(weivel_standard_scope);
    CHECK(open_scope(manifest, scope) == WEIVEL_STATUS_OK);
    call->http = http_of(scope);
    call->config = scope->config;
}

/** A scope's release on a thread of its own, and whether the call held inside had left when it returned. */
typedef struct scope_release {
    weivel_standard_scope *scope;
    int held_call_had_left;
} scope_release;

static void release_on_its_own_thread(void *argument) {
    scope_release *release = argument;
    release_scope(release->scope);
    release->held_call_had_left = runtime_scope_test_held_call_left();
    runtime_scope_test_release_returned();
}

/**
 * Runs `run` on another thread, held by the scope's test hook once it entered the scope, releases the scope on a third
 * thread while it is held, and lets it go on only once the release is waiting for it, so the release overlaps the call
 * on any machine. The release must wait, and must not return before the call left the scope. Answers what the call
 * answered.
 */
static weivel_status release_while_running(const char *manifest, overlapping_call *call, void (*run)(void *argument)) {
    weivel_standard_scope scope;
    runtime_thread call_thread;
    runtime_thread release_thread;
    scope_release release = {&scope, 0};
    open_for_call(manifest, &scope, call);
    call->answer = WEIVEL_STATUS_MALFORMED;
    runtime_scope_test_hold_next_call();
    CHECK(runtime_thread_start(&call_thread, run, call));
    if (!runtime_scope_test_await_held(HOLD_WAIT_MILLISECONDS)) {
        fprintf(stderr, "the call never entered its scope\n");
        check_failures++;
        runtime_scope_test_let_held_go();
        runtime_thread_join(&call_thread);
        release_scope(&scope);
        return call->answer;
    }
    CHECK(runtime_thread_start(&release_thread, release_on_its_own_thread, &release));
    if (!runtime_scope_test_await_release_waiting(HOLD_WAIT_MILLISECONDS)) {
        fprintf(stderr, "the scope's release did not wait for the call held inside it\n");
        check_failures++;
    }
    runtime_scope_test_let_held_go();
    runtime_thread_join(&call_thread);
    runtime_thread_join(&release_thread);
    if (!release.held_call_had_left) {
        fprintf(stderr, "the scope's release returned before the call it overlapped left the scope\n");
        check_failures++;
    }
    return call->answer;
}

/** Writes a plugin whose access names CHECKED_TARGETS settings before the one `api` holding `base`. */
static char *checked_manifest(const char *id, const char *base) {
    size_t capacity = CHECKED_TARGETS * 80 + 1024;
    char *access = spisor_memory_allocate(capacity);
    char *text = spisor_memory_allocate(capacity + 512);
    size_t used = (size_t)snprintf(access, capacity, "[");
    for (int index = 0; index < CHECKED_TARGETS; index++) {
        used += (size_t)snprintf(access + used, capacity - used, SETTING_TARGET_ACCESS("s%d") ", ", index);
    }
    snprintf(access + used, capacity - used, SETTING_TARGET_ACCESS("api") "]");
    snprintf(text, capacity + 512,
             "{\"id\": \"%s\", \"config\": {\"name\": \"%s\", \"defaults\": {\"api\": \"%s\"}}, "
             "\"settings\": {\"api\": {\"type\": \"text\"}}, \"access\": %s}",
             id, id, base, access);
    char name[96];
    snprintf(name, sizeof name, "%s.json", id);
    char *manifest = write_manifest(&place, name, text);
    spisor_memory_release(access);
    spisor_memory_release(text);
    return manifest;
}

/** The scope released while an `open` is inside it waits for its access check, and frees nothing it reads. */
static void releasing_the_scope_waits_for_an_open_inside_its_access_check(void) {
    http_route route = small_route();
    http_fixture *server = http_fixture_start(&route, 1);
    char base[96];
    url_of(base, sizeof base, "http", http_fixture_port(server), "");
    char *manifest = checked_manifest("slowcheck", base);
    static overlapping_call call;
    url_of(call.url, sizeof call.url, "http", (unsigned short)(http_fixture_port(server) + 1), "/x");
    CHECK(release_while_running(manifest, &call, open_through_the_access_check) == WEIVEL_STATUS_REFUSED);
    char *log = http_fixture_stop(server);
    CHECK(log != NULL && log[0] == '\0');
    spisor_memory_release(log);
    spisor_memory_release(manifest);
}

/** The scope released while a `config.get` is inside it waits for its read, and frees nothing it reads. */
static void releasing_the_scope_waits_for_a_config_get_still_reading(void) {
    size_t capacity = (size_t)CONFIG_ENTRIES * 2 + 64;
    char *settings = spisor_memory_allocate(capacity);
    size_t used = (size_t)snprintf(settings, capacity, "{\"api\": \"http://127.0.0.1:1\", \"pad\": [0");
    for (int index = 1; index < CONFIG_ENTRIES; index++) {
        settings[used++] = ',';
        settings[used++] = '0';
    }
    snprintf(settings + used, capacity - used, "]}");
    spisor_memory_release(touch_file(place.config, "largeconfig.json", settings, 0644));
    spisor_memory_release(settings);
    char *manifest = plugin_manifest("largeconfig", SETTING_ACCESS, "http://127.0.0.1:1", "");
    static overlapping_call call;
    CHECK(release_while_running(manifest, &call, get_from_the_settings_file) == WEIVEL_STATUS_OK);
    spisor_memory_release(manifest);
}

/** A config answer and a config refusal obtained before the scope's release are released after it, through config. */
static void config_answers_outlive_their_scope(void) {
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    weivel_standard_setting_answer answer = WEIVEL_INIT(weivel_standard_setting_answer);
    weivel_standard_setting_answer unused = WEIVEL_INIT(weivel_standard_setting_answer);
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    char *manifest = NULL;
    int64_t before = open_counted_scope("configkeeper", "http://127.0.0.1:1", &scope, &manifest);
    const weivel_standard_config *config = scope.config;
    if (config != NULL) {
        CHECK(config->get(config->context, "api", &answer, NULL) == WEIVEL_STATUS_OK && answer.storage != NULL);
        CHECK(config->get(config->context, NULL, &unused, &refusal) == WEIVEL_STATUS_MALFORMED);
        CHECK(refusal.storage != NULL);
        release_scope(&scope);
        CHECK(answer.value.kind == WEIVEL_STANDARD_SETTING_TEXT && holds(answer.value.text, "127.0.0.1:1"));
        config->release_answer(config->context, &answer);
        config->release_refusal(config->context, &refusal);
    } else {
        CHECK(0);
        release_scope(&scope);
    }
    CHECK(spisor_memory_live_blocks() == before);
    spisor_memory_release(manifest);
}

/** A secret obtained before the scope's release is released after it, through secrets. */
static void secrets_answers_outlive_their_scope(void) {
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    weivel_standard_secret secret = WEIVEL_INIT(weivel_standard_secret);
    char *manifest = NULL;
    int64_t before = open_counted_scope("secretkeeper", "http://127.0.0.1:1", &scope, &manifest);
    const weivel_standard_secrets *secrets = scope.secrets;
    if (secrets != NULL) {
        CHECK(secrets->set(secrets->context, "token", (const uint8_t *)"kept", 4, NULL) == WEIVEL_STATUS_OK);
        CHECK(secrets->get(secrets->context, "token", &secret, NULL) == WEIVEL_STATUS_OK && secret.storage != NULL);
        release_scope(&scope);
        CHECK(secret.length == 4 && memcmp(secret.bytes, "kept", 4) == 0);
        secrets->release_secret(secrets->context, &secret);
    } else {
        CHECK(0);
        release_scope(&scope);
    }
    CHECK(spisor_memory_live_blocks() == before);
    spisor_memory_release(manifest);
}

/** A log refusal obtained before the scope's release is released after it, through log. */
static void log_refusals_outlive_their_scope(void) {
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    char *manifest = NULL;
    int64_t before = open_counted_scope("logkeeper", "http://127.0.0.1:1", &scope, &manifest);
    const weivel_standard_log *log = scope.log;
    if (log != NULL) {
        CHECK(log->write(log->context, 0, "no level", NULL, &refusal) == WEIVEL_STATUS_MALFORMED);
        CHECK(refusal.storage != NULL);
        release_scope(&scope);
        CHECK(refusal.detail != NULL);
        log->release_refusal(log->context, &refusal);
    } else {
        CHECK(0);
        release_scope(&scope);
    }
    CHECK(spisor_memory_live_blocks() == before);
    spisor_memory_release(manifest);
}

/** A chunk, a cancel and a refusal obtained before the scope's release are released after it and its response. */
static void http_answers_outlive_their_scope(void) {
    http_route route = small_route();
    http_fixture *server = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    runtime_http_response response = SPISOR_INIT(runtime_http_response);
    runtime_http_chunk chunk = SPISOR_INIT(runtime_http_chunk);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    runtime_http_cancel *cancel = NULL;
    char base[96];
    char url[128];
    char elsewhere[128];
    char *manifest = NULL;
    url_of(base, sizeof base, "http", http_fixture_port(server), "");
    url_of(url, sizeof url, "http", http_fixture_port(server), "/small");
    url_of(elsewhere, sizeof elsewhere, "http", (unsigned short)(http_fixture_port(server) + 1), "/small");
    int64_t before = open_counted_scope("httpkeeper", base, &scope, &manifest);
    const runtime_http *http = http_of(&scope);
    if (http != NULL) {
        runtime_http_request request = request_of(url);
        runtime_http_request refused = request_of(elsewhere);
        runtime_http_response unopened = SPISOR_INIT(runtime_http_response);
        CHECK(http->open_cancel(http->context, &cancel, NULL) == SPISOR_OK && cancel != NULL);
        CHECK(http->open(http->context, &request, &response, NULL) == SPISOR_OK);
        CHECK(http->read(http->context, response.body, &chunk, NULL) == SPISOR_OK && chunk.storage != NULL);
        CHECK(http->open(http->context, &refused, &unopened, &refusal) == SPISOR_REFUSED && refusal.storage != NULL);
        release_scope(&scope);
        CHECK(chunk.length == sizeof SMALL_BODY - 1 && memcmp(chunk.bytes, SMALL_BODY, chunk.length) == 0);
        release_answer(http, &response);
        http->release_chunk(http->context, &chunk);
        http->release_refusal(http->context, &refusal);
        http->release_cancel(http->context, cancel);
    } else {
        CHECK(0);
        release_scope(&scope);
    }
    CHECK(spisor_memory_live_blocks() == before);
    spisor_memory_release(http_fixture_stop(server));
    spisor_memory_release(manifest);
}

#define HELD_RESPONSES 8

/** Writes a plugin whose access names one `setting:sN` per server, each defaulting to that server's origin. */
static char *manifest_for_servers(const char *id, http_fixture *const *servers, size_t count) {
    char access[2048] = "[";
    char settings[1024] = "";
    char defaults[1024] = "";
    char text[8192];
    char name[96];
    for (size_t index = 0; index < count; index++) {
        char piece[160];
        snprintf(piece, sizeof piece, "%s{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"setting:s%u\"}",
                 index == 0 ? "" : ", ", (unsigned)index);
        strcat(access, piece);
        snprintf(piece, sizeof piece, "%s\"s%u\": {\"type\": \"text\"}", index == 0 ? "" : ", ", (unsigned)index);
        strcat(settings, piece);
        snprintf(piece, sizeof piece, "%s\"s%u\": \"http://127.0.0.1:%u\"", index == 0 ? "" : ", ", (unsigned)index,
                 (unsigned)http_fixture_port(servers[index]));
        strcat(defaults, piece);
    }
    strcat(access, "]");
    snprintf(text, sizeof text,
             "{\"id\": \"%s\", \"config\": {\"name\": \"%s\", \"defaults\": {%s}}, \"settings\": {%s}, \"access\": %s}",
             id, id, defaults, settings, access);
    snprintf(name, sizeof name, "%s.json", id);
    return write_manifest(&place, name, text);
}

/** The scope's release stops every held transfer before it waits for any, so it takes no longer for many than one. */
static void releasing_the_scope_ends_held_responses_together(void) {
    static runtime_http_response responses[HELD_RESPONSES];
    http_route route = {"/held", 200, NULL, "never sent", 10, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    http_fixture *servers[HELD_RESPONSES];
    for (size_t index = 0; index < HELD_RESPONSES; index++) {
        servers[index] = http_fixture_start_holding_body(&route, 1);
    }
    char *manifest = manifest_for_servers("ender", servers, HELD_RESPONSES);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    CHECK(open_scope(manifest, &scope) == WEIVEL_STATUS_OK);
    const runtime_http *http = http_of(&scope);
    size_t opened = 0;
    runtime_http kept;
    memset(&kept, 0, sizeof kept);
    if (http != NULL) {
        kept = *http;
        for (size_t index = 0; index < HELD_RESPONSES; index++) {
            char url[128];
            spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
            url_of(url, sizeof url, "http", http_fixture_port(servers[index]), "/held");
            runtime_http_request request = request_of(url);
            responses[index] = (runtime_http_response)SPISOR_INIT(runtime_http_response);
            opened += open_request(http, &request, &responses[index], &refusal) == SPISOR_OK ? 1 : 0;
            http->release_refusal(http->context, &refusal);
        }
    }
    CHECK(opened == HELD_RESPONSES);
    double started = elapsed_clock_milliseconds();
    release_scope(&scope);
    double took = elapsed_clock_milliseconds() - started;
    if (took >= PROMPT_MILLISECONDS) {
        fprintf(stderr, "the scope's release took %.0f ms over %u held responses\n", took, (unsigned)opened);
        check_failures++;
    }
    for (size_t index = 0; index < HELD_RESPONSES; index++) {
        if (kept.release_response != NULL) {
            release_answer(&kept, &responses[index]);
        }
        spisor_memory_release(http_fixture_stop(servers[index]));
    }
    spisor_memory_release(manifest);
}

/**
 * The url is copied before it is checked, so another thread rewriting the caller's text while `open` runs can never
 * get an undeclared origin past the check. Skipped under ThreadSanitizer, which reports the race the test makes.
 */
static void a_url_rewritten_while_open_runs_never_reaches_another_origin(void) {
#if defined(RACING_THE_URL_IS_SKIPPED)
    puts("a_url_rewritten_while_open_runs_never_reaches_another_origin: skipped under ThreadSanitizer");
#else
    http_route route = small_route();
    http_fixture *declared = http_fixture_start(&route, 1);
    http_fixture *undeclared = http_fixture_start(&route, 1);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = NULL;
    const runtime_http *http = open_on(declared, "racer", &scope, &manifest);
    char first[128];
    char second[128];
    char live[128];
    url_of(first, sizeof first, "http", http_fixture_port(declared), "/small");
    url_of(second, sizeof second, "http", http_fixture_port(undeclared), "/small");
    CHECK(strlen(first) == strlen(second));
    strcpy(live, first);
    url_flipper state = {live, first, second, 0};
    runtime_thread thread;
    CHECK(http != NULL && runtime_thread_start(&thread, flip_the_url, &state));
    double started = elapsed_clock_milliseconds();
    int attempts = 0;
    while (http != NULL && attempts < URL_RACE_ATTEMPTS &&
           elapsed_clock_milliseconds() - started < URL_RACE_MILLISECONDS) {
        runtime_http_request request = request_of(live);
        attempts++;
        runtime_http_response response = SPISOR_INIT(runtime_http_response);
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        request.deadline_milliseconds = 2000;
        (void)http->open(http->context, &request, &response, &refusal);
        release_answer(http, &response);
        http->release_refusal(http->context, &refusal);
    }
    state.stop = 1;
    if (http != NULL) {
        runtime_thread_join(&thread);
    }
    release_scope(&scope);
    spisor_memory_release(http_fixture_stop(declared));
    char *log = http_fixture_stop(undeclared);
    size_t reached = 0;
    for (const char *at = log; at != NULL && (at = strstr(at, "GET ")) != NULL; at++) {
        reached++;
    }
    if (log == NULL || reached > 0) {
        fprintf(stderr, "the undeclared server answered %u of %d opens\n", (unsigned)reached, attempts);
        check_failures++;
    }
    spisor_memory_release(log);
    spisor_memory_release(manifest);
#endif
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
        request.size = (uint32_t)offsetof(runtime_http_request, empty_body_sent);
        expect_malformed(http, &request, &response, "short of its first shape");
        request = request_of("http://127.0.0.1:1/");
        response.size = (uint32_t)offsetof(runtime_http_response, storage);
        expect_malformed(http, &request, &response, "short of its first shape");
        response = (runtime_http_response)SPISOR_INIT(runtime_http_response);
        request.header_line_count = 1;
        expect_malformed(http, &request, &response, "header_lines");
        request = request_of("http://127.0.0.1:1/");
        request.body_length = 3;
        expect_malformed(http, &request, &response, "body");
        request = request_of("http://127.0.0.1:1/");
        request.limited = 2;
        expect_malformed(http, &request, &response, "limited");
        request = request_of("http://127.0.0.1:1/");
        request.redirects_answered = 2;
        expect_malformed(http, &request, &response, "redirects_answered");
        request = request_of("http://127.0.0.1:1/");
        request.empty_body_sent = 2;
        expect_malformed(http, &request, &response, "empty_body_sent");
        request = request_of(NULL);
        expect_malformed(http, &request, &response, "url");
        request = request_of("http://127.0.0.1:1/");
        response.status = 7;
        response.header_count = 1;
        expect_malformed(http, &request, &response, "short of its first shape");
        CHECK(response.status == 7);
        response = (runtime_http_response)SPISOR_INIT(runtime_http_response);
        response.all_header_count = 1;
        expect_malformed(http, &request, &response, "short of its first shape");
        runtime_http_chunk chunk = SPISOR_INIT(runtime_http_chunk);
        runtime_http_response closed = SPISOR_INIT(runtime_http_response);
        CHECK(http->read(http->context, closed.body, &chunk, NULL) == SPISOR_MALFORMED);
        CHECK(http->cancel(http->context, NULL, NULL) == SPISOR_MALFORMED);
        release_answer(http, &closed);
        http->release_chunk(http->context, &chunk);
    } else {
        CHECK(0);
    }
    release_scope(&scope);
    spisor_memory_release(manifest);
}

typedef struct named_test {
    const char *name;
    void (*run)(void);
} named_test;

#define NAMED(test) {#test, test}

static const named_test TESTS[] = {
    NAMED(a_scope_answers_its_plugin_a_described_http),
    NAMED(a_first_shape_scope_is_answered_no_services),
    NAMED(a_setting_target_reaches_its_origin),
    NAMED(an_undeclared_origin_is_refused_before_anything_is_sent),
    NAMED(a_changed_setting_is_read_again_at_the_next_open),
    NAMED(a_literal_target_is_an_origin_with_its_default_port),
    NAMED(a_proxy_must_be_declared_as_well),
    NAMED(a_proxy_that_failed_is_told_with_who_named_it_and_never_its_login),
#if defined(DOWNLOAD_TEST_OPENSSL)
    NAMED(a_certificate_the_system_does_not_trust_is_told_as_one),
#if defined(_WIN32)
    NAMED(a_certificate_with_a_further_fault_is_not_to_be_trusted),
#endif
#endif
    NAMED(a_setting_whose_host_is_not_ascii_is_told_with_the_form_a_request_has),
    NAMED(a_plugin_without_network_access_reaches_nothing),
    NAMED(a_body_streams_whole_and_in_order),
    NAMED(a_byte_limit_ends_the_body),
    NAMED(a_cancel_from_another_thread_ends_a_waiting_read),
#if !defined(_WIN32)
    NAMED(a_response_that_streams_takes_no_signal_of_the_programs),
#endif
    NAMED(a_cancel_from_another_thread_ends_an_open_waiting_for_its_head),
    NAMED(a_cancelled_cancel_refuses_the_next_open_unsent),
    NAMED(a_cancel_serves_one_request_at_a_time),
    NAMED(releasing_a_silent_body_returns_at_once_and_leaves_the_headers),
    NAMED(no_release_waits_for_a_transfer_still_ending),
    NAMED(a_cancel_ends_an_open_waiting_for_a_place),
    NAMED(an_open_waits_for_a_place_no_longer_than_its_deadline),
    NAMED(the_wait_for_a_place_counts_into_the_deadline),
    NAMED(a_cancel_ends_an_open_whose_transfer_does_not_hear_it),
    NAMED(every_silent_body_released_at_once_gives_its_place_back),
    NAMED(a_scope_released_right_after_its_silent_bodies_leaves_nothing_running),
    NAMED(the_headers_example_copies_a_whole_body_and_stops_early),
    NAMED(releasing_the_scope_ends_every_open_response),
    NAMED(a_response_outlives_its_scope_and_is_freed_whole),
    NAMED(releasing_the_scope_answers_a_read_waiting_on_another_thread),
    NAMED(a_request_open_cannot_send_is_malformed),
    NAMED(a_plugin_cannot_set_a_setting_its_access_names),
    NAMED(a_plugin_writing_its_own_settings_files_moves_no_target),
    NAMED(a_target_naming_a_secret_setting_is_refused),
    NAMED(a_target_reaching_into_a_list_is_refused),
    NAMED(a_plugin_naming_itself_after_another_reads_none_of_its_grant),
    NAMED(a_list_setting_allows_each_of_its_origins_and_nothing_else),
    NAMED(a_settings_path_may_hold_a_blank_and_nothing_else_a_url_may_not),
    NAMED(a_list_in_the_plugins_own_settings_moves_no_target),
    NAMED(proxy_and_connect_entries_never_widen_each_other),
    NAMED(a_proxy_target_any_routes_through_every_origin),
    NAMED(a_redirect_reaches_only_a_declared_origin),
    NAMED(every_header_is_answered_with_its_repeats_in_order),
    NAMED(a_redirect_is_the_response_when_asked_for),
    NAMED(an_empty_body_is_told_from_none),
    NAMED(a_request_may_wait_an_hour_for_each_byte_and_name_no_deadline),
    NAMED(a_failed_transfer_names_no_path_or_query),
    NAMED(a_request_short_of_its_cancel_is_malformed),
    NAMED(a_scope_holds_a_bounded_number_of_open_responses),
    NAMED(a_chunk_left_untaken_is_cut_off_at_the_transfer_limits),
    NAMED(a_head_past_the_limit_is_refused_naming_it),
#if !defined(_WIN32)
    NAMED(a_process_that_may_open_no_more_files_is_told_so),
#endif
    NAMED(a_url_rewritten_while_open_runs_never_reaches_another_origin),
    NAMED(releasing_the_scope_ends_an_open_waiting_for_its_head),
    NAMED(releasing_the_scope_ends_an_open_waiting_on_a_redirect),
    NAMED(releasing_the_scope_ends_held_responses_together),
    NAMED(releasing_the_scope_waits_for_an_open_inside_its_access_check),
    NAMED(releasing_the_scope_waits_for_a_config_get_still_reading),
    NAMED(config_answers_outlive_their_scope),
    NAMED(secrets_answers_outlive_their_scope),
    NAMED(log_refusals_outlive_their_scope),
    NAMED(http_answers_outlive_their_scope),
};

/** Runs every test, or with an argument only the tests whose names hold it. */
int main(int argument_count, char **arguments) {
    const char *only = argument_count > 1 ? arguments[1] : NULL;
    spisor_json_use_library_allocator();
    download_allow_plain_http(1);
    fill_large_body();
    start_scope_place(&place, "scope-http", "http");
    for (size_t index = 0; index < sizeof TESTS / sizeof TESTS[0]; index++) {
        if (only == NULL || strstr(TESTS[index].name, only) != NULL) {
            TESTS[index].run();
        }
    }
    runtime_scopes_end();
    scope_place_free(&place);
    spisor_memory_release(large_body);
    return check_summary("scope_http_test");
}
