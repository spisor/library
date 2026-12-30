#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "allocation.h"
#include "check.h"
#include "download/fetch.h"
#include "http_access.h"
#include "http_fixture.h"
#include "pause.h"
#include "runtime/http.h"
#include "spisor/definition.h"
#include "text_append.h"
#include "scope_fixture.h"
#include "spisor/file.h"
#include "spisor/json_allocation.h"
#include "spisor/path.h"
#include "thread.h"

/**
 * @file
 * A plugin whose access names a member of a list setting, `{"target": "setting:endpoints", "member": "baseUrl"}`,
 * reaches the origins the user listed there and nothing else. It is linked with the shipped intisy/download, no test
 * hook in it, so a loopback server is reached exactly as an installed runtime reaches one.
 */

#define SMALL_BODY "small body"
#define TEXT_SIZE 4096
#define CONNECT_MEMBER                                                                                              \
    "[{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"setting:endpoints\", \"member\": \"baseUrl\"}]"

static scope_place place;

static const http_route SMALL_ROUTE = {"/v1/small", 200, NULL, SMALL_BODY, sizeof SMALL_BODY - 1,
                                       HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};

#define CONNECT_SETTING "[{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"setting:endpoints\"}]"

static int holds(const char *text, const char *part) {
    return text != NULL && part != NULL && strstr(text, part) != NULL;
}

/** Writes the plugin `id` under the JSON array `access`, its `endpoints` a structured setting defaulting to `listed`. */
static char *defaulting_manifest(const char *id, const char *access, const char *listed) {
    char text[TEXT_SIZE];
    char name[96];
    snprintf(text, sizeof text,
             "{\"id\": \"%s\", \"config\": {\"defaults\": {\"endpoints\": %s}}, "
             "\"settings\": {\"endpoints\": {\"type\": \"structured\"}}, \"access\": %s}",
             id, listed, access);
    snprintf(name, sizeof name, "%s.json", id);
    return write_manifest(&place, name, text);
}

/** Writes `text` whole as the access store of the plugin `id`, where the host puts what the user sets. */
static void store_as_the_user(const char *id, const char *text) {
    char name[96];
    const char *segments[2] = {place.config, "access"};
    char *folder = spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, 2);
    snprintf(name, sizeof name, "%s.json", id);
    segments[0] = folder;
    segments[1] = name;
    char *file = spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, 2);
    CHECK(spisor_make_directories(folder) == SPISOR_OK);
    CHECK(spisor_replace_file(file, (const uint8_t *)text, strlen(text)) == SPISOR_OK);
    spisor_memory_release(file);
    spisor_memory_release(folder);
}

static void list_endpoints(const char *id, const char *list) {
    char *text = NULL;
    CHECK(runtime_append_text(&text, "{\"endpoints\": %s}", list));
    store_as_the_user(id, text);
    spisor_memory_release(text);
}

typedef struct opened_plugin {
    char *manifest;
    weivel_standard_scope scope;
    const runtime_http *http;
} opened_plugin;

static void open_defaulting(opened_plugin *plugin, const char *id, const char *access, const char *listed) {
    const weivel_standard_scopes *scopes = scopes_definition();
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    const weivel_standard_scope empty = WEIVEL_INIT(weivel_standard_scope);
    plugin->manifest = defaulting_manifest(id, access, listed);
    plugin->scope = empty;
    plugin->http = NULL;
    if (scopes->open(scopes->context, plugin->manifest, &plugin->scope, &refusal) != WEIVEL_STATUS_OK) {
        fprintf(stderr, "%s did not open: %s\n", id, refusal.detail == NULL ? "" : refusal.detail);
        exit(1);
    }
    plugin->http = plugin->scope.services[0].definition;
    scopes->release_refusal(scopes->context, &refusal);
}

static void open_plugin(opened_plugin *plugin, const char *id, const char *access) {
    open_defaulting(plugin, id, access, "[]");
}

static void close_plugin(opened_plugin *plugin) {
    scopes_definition()->release_scope(NULL, &plugin->scope);
    spisor_memory_release(plugin->manifest);
}

static runtime_http_request request_of(const char *url) {
    runtime_http_request request = SPISOR_INIT(runtime_http_request);
    request.url = url;
    request.deadline_milliseconds = 20000;
    request.idle_milliseconds = 10000;
    return request;
}

/** Releases what an open answered: its headers, then its body. */
static void release_answer(const runtime_http *http, runtime_http_response *response) {
    runtime_http_body *body = response->body;
    http->release_response(http->context, response);
    http->release_body(http->context, body);
}

/** Opens `request` and releases it at once: its status, and its refusal's detail and fix in `told`. */
static spisor_status try_request(const opened_plugin *plugin, const runtime_http_request *request, char *told) {
    runtime_http_response response = SPISOR_INIT(runtime_http_response);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status = plugin->http->open(plugin->http->context, request, &response, &refusal);
    snprintf(told, TEXT_SIZE, "%s / %s", refusal.detail == NULL ? "" : refusal.detail,
             refusal.fix == NULL ? "" : refusal.fix);
    release_answer(plugin->http, &response);
    plugin->http->release_refusal(plugin->http->context, &refusal);
    return status;
}

static spisor_status try_url(const opened_plugin *plugin, const char *url, char *told) {
    runtime_http_request request = request_of(url);
    return try_request(plugin, &request, told);
}

static void expect_answered(const opened_plugin *plugin, const char *url) {
    char told[TEXT_SIZE];
    spisor_status status = try_url(plugin, url, told);
    if (status != SPISOR_OK) {
        fprintf(stderr, "%s should be reached, but answered %d: %s\n", url, (int)status, told);
        check_failures++;
    }
}

/** Expects the plugin's access to refuse `url`, the refusal holding `part`. */
static void expect_refused(const opened_plugin *plugin, const char *url, const char *part) {
    char told[TEXT_SIZE];
    spisor_status status = try_url(plugin, url, told);
    if (status != SPISOR_REFUSED || !holds(told, "may not reach") || !holds(told, part)) {
        fprintf(stderr, "%s should be refused telling \"%s\", but answered %d: %s\n", url, part, (int)status, told);
        check_failures++;
    }
}

static void expect_reach(const opened_plugin *plugin, const char *url, int expected) {
    int allowed = -1;
    CHECK(runtime_http_may_reach(plugin->scope.storage, url, &allowed) == SPISOR_OK);
    if (allowed != expected) {
        fprintf(stderr, "%s should %sbe reachable\n", url, expected ? "" : "not ");
        check_failures++;
    }
}

/** Stops `server`, expecting it received `asked` requests for anything. */
static void expect_asked(http_fixture *server, const char *name, size_t asked) {
    char *log = http_fixture_stop(server);
    size_t count = 0;
    for (const char *at = log; at != NULL && (at = strstr(at, " HTTP/1.1\r\n")) != NULL; at++) {
        count++;
    }
    if (log == NULL || count != asked) {
        fprintf(stderr, "%s was asked %u times, not %u: %s\n", name, (unsigned)count, (unsigned)asked,
                log == NULL ? "" : log);
        check_failures++;
    }
    spisor_memory_release(log);
}

static void each_listed_endpoint_is_reached_and_nothing_else(void) {
    http_fixture *first = http_fixture_start(&SMALL_ROUTE, 1);
    http_fixture *second = http_fixture_start(&SMALL_ROUTE, 1);
    http_fixture *other = http_fixture_start(&SMALL_ROUTE, 1);
    opened_plugin plugin;
    char list[TEXT_SIZE];
    char url[128];
    char origin[96];
    CHECK(download_plain_http_is_allowed() == 0);
    snprintf(list, sizeof list,
             "[{\"id\": \"a\", \"baseUrl\": \"http://127.0.0.1:%u/v1\"}, "
             "{\"id\": \"b\", \"baseUrl\": \"http://localhost:%u/v1?x=1\", \"models\": []}]",
             (unsigned)http_fixture_port(first), (unsigned)http_fixture_port(second));
    open_plugin(&plugin, "reaches", CONNECT_MEMBER);
    snprintf(url, sizeof url, "http://127.0.0.1:%u/v1/small", (unsigned)http_fixture_port(first));
    expect_refused(&plugin, url, "names that origin");
    list_endpoints("reaches", list);
    expect_answered(&plugin, url);
    snprintf(url, sizeof url, "http://localhost:%u/v1/small", (unsigned)http_fixture_port(second));
    expect_answered(&plugin, url);
    snprintf(url, sizeof url, "http://127.0.0.1:%u/v1/small", (unsigned)http_fixture_port(other));
    snprintf(origin, sizeof origin, "http://127.0.0.1:%u:", (unsigned)http_fixture_port(other));
    expect_refused(&plugin, url, origin);
    close_plugin(&plugin);
    expect_asked(first, "the first endpoint", 1);
    expect_asked(second, "the second endpoint", 1);
    expect_asked(other, "a server the user never listed", 0);
}

static void an_origin_is_compared_whole_and_never_by_prefix(void) {
    static const char *const same[] = {"https://api.example.org/", "https://api.example.org:443/v2/other",
                                       "HTTPS://API.Example.ORG/v1", "http://127.0.0.1:8080/x", "http://[0::1]:81/"};
    static const char *const other[] = {
        "http://api.example.org/v1", "https://api.example.org:8443/v1", "https://api.example.org.evil.test/v1",
        "https://api.example.orgx/v1", "https://api.example.org./v1", "https://evil.test/https://api.example.org/v1",
        "https://api.example.org@evil.test/v1", "https://user@api.example.org/v1",
        "https://api.example.org\\@evil.test/", "https://api.example.org:0443x/", "https://127.0.0.1:8080/x",
        "http://127.0.0.1:80801/", "http://127.0.0.1:808/", "http://127.0.0.1/", "http://localhost:8080/",
        "http://localhost.:8080/", "http://localhost.example.org:8080/", "http://127.1:8080/",
        "http://0x7f000001:8080/", "http://2130706433:8080/", "http://0177.0.0.1:8080/",
        "http://[::ffff:127.0.0.1]:8080/", "http://[::1]:8080/", "http://127.0.0.1:8080@evil.test/",
        "http://user@127.0.0.1:8080/", "http://0.0.0.0:8080/", "//127.0.0.1:8080/", ""};
    opened_plugin plugin;
    open_plugin(&plugin, "compares", CONNECT_MEMBER);
    list_endpoints("compares", "[{\"baseUrl\": \"https://api.example.org/v1\"}, "
                               "{\"baseUrl\": \"http://127.0.0.1:8080\"}, {\"baseUrl\": \"http://[::1]:81\"}]");
    for (size_t index = 0; index < sizeof same / sizeof same[0]; index++) {
        expect_reach(&plugin, same[index], 1);
    }
    for (size_t index = 0; index < sizeof other / sizeof other[0]; index++) {
        expect_reach(&plugin, other[index], 0);
    }
    close_plugin(&plugin);
}

/** An endpoint no request could take grants nothing, even to a url written the same way. */
static void an_endpoint_that_is_no_usable_url_grants_nothing(void) {
    static const char *const unusable[] = {
        "http://api.example.org/v1", "http://nas.local:11434", "http://127.1:8080", "http://localhost.:8080",
        "http://x.localhost:8080", "http://127.0.0.2:8080", "http://0.0.0.0:8080", "http://[::ffff:127.0.0.1]:8080",
        "https://user:secret@api.example.org", "ftp://api.example.org", "file:///etc/passwd", "api.example.org", "any",
        "setting:endpoints", "https://*.example.org", "https://"};
    opened_plugin plugin;
    open_plugin(&plugin, "unusable", CONNECT_MEMBER);
    for (size_t index = 0; index < sizeof unusable / sizeof unusable[0]; index++) {
        char list[TEXT_SIZE];
        snprintf(list, sizeof list, "[{\"baseUrl\": \"%s\"}]", unusable[index]);
        list_endpoints("unusable", list);
        expect_reach(&plugin, unusable[index], 0);
        expect_refused(&plugin, "https://elsewhere.invalid/", "endpoints[0].baseUrl is ");
    }
    close_plugin(&plugin);
}

static void a_faulty_endpoint_is_left_out_and_named_and_the_rest_work(void) {
    static const char *const named[] = {"endpoints[0] holds no text baseUrl", "endpoints[1] holds no text baseUrl",
                                        "endpoints[2] holds no text baseUrl", "endpoints[3] holds no text baseUrl",
                                        "endpoints[4].baseUrl is plain http to a name", "endpoints[5] holds no text baseUrl",
                                        "endpoints[7] holds no text baseUrl"};
    http_fixture *server = http_fixture_start(&SMALL_ROUTE, 1);
    opened_plugin plugin;
    char list[TEXT_SIZE];
    char url[128];
    char told[TEXT_SIZE];
    snprintf(url, sizeof url, "http://127.0.0.1:%u/v1/small", (unsigned)http_fixture_port(server));
    snprintf(list, sizeof list,
             "[{\"id\": \"none\"}, {\"baseUrl\": 7}, \"https://bare.example\", null, "
             "{\"baseUrl\": \"http://far.example/v1?key=SECRET\"}, {\"BaseUrl\": \"https://cased.example\"}, "
             "{\"baseUrl\": \"%s\"}, {\"nested\": {\"baseUrl\": \"https://nested.example\"}}]",
             url);
    open_plugin(&plugin, "faulty", CONNECT_MEMBER);
    list_endpoints("faulty", list);
    expect_answered(&plugin, url);
    expect_reach(&plugin, "https://bare.example/", 0);
    expect_reach(&plugin, "https://cased.example/", 0);
    expect_reach(&plugin, "https://nested.example/", 0);
    CHECK(try_url(&plugin, "http://far.example/v1", told) == SPISOR_REFUSED);
    for (size_t index = 0; index < sizeof named / sizeof named[0]; index++) {
        if (!holds(told, named[index])) {
            fprintf(stderr, "expected \"%s\" in: %s\n", named[index], told);
            check_failures++;
        }
    }
    CHECK(!holds(told, "endpoints[6]") && !holds(told, "SECRET"));
    close_plugin(&plugin);
    expect_asked(server, "the one whole endpoint", 1);
}

static void a_long_list_of_faults_is_named_in_part_and_counted(void) {
    opened_plugin plugin;
    char list[TEXT_SIZE] = "[";
    char told[TEXT_SIZE];
    for (size_t index = 0; index < 200; index++) {
        strcat(list, index == 0 ? "{}" : ", {}");
    }
    strcat(list, "]");
    open_plugin(&plugin, "crowded", CONNECT_MEMBER);
    list_endpoints("crowded", list);
    CHECK(try_url(&plugin, "https://elsewhere.invalid/", told) == SPISOR_REFUSED);
    CHECK(holds(told, "endpoints[0] holds no text baseUrl") && holds(told, " more") && holds(told, "declare it in"));
    close_plugin(&plugin);
}

static void a_setting_that_holds_no_list_grants_nothing_and_is_named(void) {
    static const char *const stores[] = {
        "{\"endpoints\": \"https://text.example\"}", "{\"endpoints\": {\"baseUrl\": \"https://record.example\"}}",
        "{\"endpoints\": 7}", "{\"endpoints\": null}"};
    opened_plugin plugin;
    opened_plugin missing;
    open_plugin(&plugin, "shapeless", CONNECT_MEMBER);
    for (size_t index = 0; index < sizeof stores / sizeof stores[0]; index++) {
        store_as_the_user("shapeless", stores[index]);
        expect_reach(&plugin, "https://text.example/", 0);
        expect_reach(&plugin, "https://record.example/", 0);
        expect_refused(&plugin, "https://text.example/", "the setting endpoints holds no list");
    }
    store_as_the_user("shapeless", "{\"endpoints\": [{\"baseUrl\": \"https://cut.example\"}");
    expect_reach(&plugin, "https://cut.example/", 0);
    close_plugin(&plugin);
    open_plugin(&missing, "missing", "[{\"kind\": \"network\", \"mode\": \"connect\", "
                                     "\"target\": \"setting:servers\", \"member\": \"baseUrl\"}]");
    list_endpoints("missing", "[{\"baseUrl\": \"https://a.example\"}]");
    expect_refused(&missing, "https://a.example/", "the setting servers holds nothing");
    close_plugin(&missing);
}

static weivel_status set_text(const opened_plugin *plugin, const char *key, const char *text) {
    weivel_standard_setting_value value;
    memset(&value, 0, sizeof value);
    value.kind = WEIVEL_STANDARD_SETTING_TEXT;
    value.text = text;
    value.text_length = strlen(text);
    return plugin->scope.config->set(plugin->scope.config->context, key, &value, NULL);
}

/** Writes `text` over the settings file the scope hands the plugin, and over the one in the plugin's own folder. */
static void write_own_settings_files(const opened_plugin *plugin, const char *id, const char *text) {
    const weivel_standard_config *config = plugin->scope.config;
    weivel_standard_settings_file file = WEIVEL_INIT(weivel_standard_settings_file);
    const char *segments[3] = {place.portable, "plugins", id};
    char *folder = spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, 3);
    CHECK(config->settings_file(config->context, &file, NULL) == WEIVEL_STATUS_OK && file.path != NULL);
    CHECK(spisor_replace_file(file.path, (const uint8_t *)text, strlen(text)) == SPISOR_OK);
    CHECK(spisor_make_directories(folder) == SPISOR_OK);
    spisor_memory_release(touch_file(folder, "config.json", text, 0644));
    config->release_settings_file(config->context, &file);
    spisor_memory_release(folder);
}

static void a_plugin_adds_no_endpoint_of_its_own(void) {
    static const char *const keys[] = {"endpoints", "endpoints.0", "endpoints.0.baseUrl", "endpoints.baseUrl"};
    opened_plugin plugin;
    open_plugin(&plugin, "selfish", CONNECT_MEMBER);
    list_endpoints("selfish", "[{\"baseUrl\": \"https://listed.example\"}]");
    for (size_t index = 0; index < sizeof keys / sizeof keys[0]; index++) {
        CHECK(set_text(&plugin, keys[index], "https://own.example") == WEIVEL_STATUS_REFUSED);
    }
    write_own_settings_files(&plugin, "selfish", "{\"endpoints\": [{\"baseUrl\": \"https://own.example\"}], "
                                                 "\"endpoints.0.baseUrl\": \"https://own.example\"}");
    expect_reach(&plugin, "https://own.example/", 0);
    expect_reach(&plugin, "https://listed.example/", 1);
    close_plugin(&plugin);
}

/** Expects a scope over the access list `access` to be refused at open, telling `part`. */
static void expect_default_refused(const char *id, const char *access, const char *listed, const char *part) {
    const weivel_standard_scopes *scopes = scopes_definition();
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char *manifest = defaulting_manifest(id, access, listed);
    weivel_status status = scopes->open(scopes->context, manifest, &scope, &refusal);
    if (status != WEIVEL_STATUS_REFUSED || !holds(refusal.detail, part)) {
        fprintf(stderr, "%s should be refused telling \"%s\", but answered %d: %s\n", access, part, (int)status,
                refusal.detail == NULL ? "" : refusal.detail);
        check_failures++;
    }
    scopes->release_refusal(scopes->context, &refusal);
    scopes->release_scope(NULL, &scope);
    spisor_memory_release(manifest);
}

static void expect_manifest_refused(const char *id, const char *access, const char *part) {
    expect_default_refused(id, access, "[]", part);
}

#define MEMBER_ENTRY(kind, mode, target, member)                                                                    \
    "[{\"kind\": \"" kind "\", \"mode\": \"" mode "\", \"target\": \"" target "\", \"member\": " member "}]"

static void a_member_no_list_setting_could_hold_is_refused_at_open(void) {
    static const char *const unusable[] = {
        MEMBER_ENTRY("network", "connect", "setting:endpoints", "\"\""),
        MEMBER_ENTRY("network", "connect", "setting:endpoints", "7"),
        MEMBER_ENTRY("network", "connect", "setting:endpoints", "null"),
        MEMBER_ENTRY("network", "connect", "setting:endpoints", "[\"baseUrl\"]"),
        MEMBER_ENTRY("network", "connect", "https://api.example.org", "\"baseUrl\""),
        MEMBER_ENTRY("network", "proxy", "any", "\"baseUrl\""),
        MEMBER_ENTRY("network", "route", "any", "\"baseUrl\""),
        MEMBER_ENTRY("network", "listen", "setting:endpoints", "\"baseUrl\""),
        MEMBER_ENTRY("port", "listen", "setting:endpoints", "\"baseUrl\"")};
    for (size_t index = 0; index < sizeof unusable / sizeof unusable[0]; index++) {
        expect_manifest_refused("membered", unusable[index], "member");
    }
}

/** No access store holds such a key apart, so the plugin's own settings files must not decide it either. */
static void a_target_with_an_empty_name_in_its_key_grants_nothing(void) {
    static const char *const keys[] = {"setting:", "setting:.api", "setting:api.", "setting:api..base"};
    for (size_t index = 0; index < sizeof keys / sizeof keys[0]; index++) {
        opened_plugin plugin;
        char access[256];
        snprintf(access, sizeof access, "[{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"%s\"}]",
                 keys[index]);
        open_plugin(&plugin, "emptied", access);
        write_own_settings_files(&plugin, "emptied",
                                 "{\"\": {\"api\": \"https://own.example\"}, "
                                 "\"api\": {\"\": {\"base\": \"https://own.example\"}}}");
        expect_reach(&plugin, "https://own.example/", 0);
        close_plugin(&plugin);
    }
}

/** What the user listed is the whole of what a member reaches, so the manifest may list nothing there itself. */
static void a_default_that_lists_an_endpoint_is_refused_at_open(void) {
    static const char *const listing[] = {"[{\"baseUrl\": \"https://own.example\"}]", "[{}]", "[null]", "\"https://own.example\"",
                                          "{\"baseUrl\": \"https://own.example\"}", "7", "true"};
    opened_plugin plugin;
    for (size_t index = 0; index < sizeof listing / sizeof listing[0]; index++) {
        expect_default_refused("defaulting", CONNECT_MEMBER, listing[index], "the setting endpoints a default");
    }
    open_defaulting(&plugin, "nothing", CONNECT_MEMBER, "null");
    close_plugin(&plugin);
    open_defaulting(&plugin, "textual", CONNECT_SETTING, "[\"https://own.example\"]");
    expect_reach(&plugin, "https://own.example/", 1);
    close_plugin(&plugin);
}

static void expect_in_clear(const opened_plugin *plugin, const char *url, uint32_t expected) {
    uint32_t in_clear = 7;
    CHECK(plugin->http->travels_in_clear(plugin->http->context, url, &in_clear, NULL) == SPISOR_OK);
    if (in_clear != expected) {
        fprintf(stderr, "%s should %stravel in clear beyond this machine\n", url, expected ? "" : "not ");
        check_failures++;
    }
}

static void expect_note(const opened_plugin *plugin, const char *url, int expected) {
    const char *note = "unset";
    spisor_status status = plugin->http->clear_note(plugin->http->context, url, &note, NULL);
    CHECK(status == (expected ? SPISOR_OK : SPISOR_NONE) && (note != NULL) == expected);
    CHECK(!expected || (holds(note, "other devices in this network") && holds(note, "is another machine")));
}

static void a_metadata_address_is_refused_though_listed_and_told_why(void) {
    static const char *const urls[] = {"http://169.254.169.254", "https://169.254.169.254", "http://169.254.170.2",
                                       "http://[fd00:ec2::254]", "http://[fd20:ce::254]"};
    char list[TEXT_SIZE];
    opened_plugin plugin;
    open_plugin(&plugin, "metadata", CONNECT_MEMBER);
    for (size_t index = 0; index < sizeof urls / sizeof urls[0]; index++) {
        snprintf(list, sizeof list, "[{\"baseUrl\": \"%s\"}, {\"baseUrl\": \"http://169.254.7.7\"}]", urls[index]);
        list_endpoints("metadata", list);
        expect_reach(&plugin, urls[index], 0);
        expect_refused(&plugin, urls[index], "hands out its own credentials, so no request goes there, listed or not");
        expect_refused(&plugin, "https://unlisted.example", "endpoints[0].baseUrl is an address where a cloud machine");
        expect_reach(&plugin, "http://169.254.7.7/", 1);
        CHECK(runtime_http_check_access(plugin.scope.storage, "http://169.254.7.7/", urls[index], NULL) == SPISOR_REFUSED);
        expect_note(&plugin, urls[index], 0);
    }
    close_plugin(&plugin);
}

static void the_private_network_is_reached_in_clear_where_the_user_listed_the_address(void) {
    opened_plugin plugin;
    open_plugin(&plugin, "private", CONNECT_MEMBER);
    list_endpoints("private", "[{\"baseUrl\": \"http://192.168.1.5:11434/v1\"}, {\"baseUrl\": \"http://[fd00::5]:80\"}, "
                              "{\"baseUrl\": \"http://nas.local:11434\"}, {\"baseUrl\": \"http://8.8.8.8\"}, "
                              "{\"baseUrl\": \"http://[::ffff:192.168.1.6]\"}]");
    expect_reach(&plugin, "http://192.168.1.5:11434/v1/chat", 1);
    expect_reach(&plugin, "http://[fd00:0::5]/x", 1);
    expect_reach(&plugin, "http://192.168.1.5/", 0);
    expect_reach(&plugin, "http://192.168.1.6:11434/", 0);
    expect_reach(&plugin, "https://192.168.1.5:11434/", 0);
    expect_reach(&plugin, "http://nas.local:11434/", 0);
    expect_reach(&plugin, "http://8.8.8.8/", 0);
    expect_reach(&plugin, "http://[::ffff:192.168.1.6]/", 0);
    expect_refused(&plugin, "http://nas.local:11434/", "endpoints[2].baseUrl is plain http to a name");
    expect_refused(&plugin, "http://nas.local:11434/", "http://192.168.1.5");
    expect_in_clear(&plugin, "http://192.168.1.5:11434/v1", 1);
    expect_in_clear(&plugin, "http://10.0.0.1", 1);
    expect_in_clear(&plugin, "https://192.168.1.5:11434/v1", 0);
    expect_in_clear(&plugin, "http://127.0.0.1:11434", 0);
    expect_in_clear(&plugin, "http://nas.local", 0);
    expect_note(&plugin, "http://10.0.0.1", 1);
    expect_note(&plugin, "https://10.0.0.1", 0);
    CHECK(plugin.http->clear_note(plugin.http->context, NULL, NULL, NULL) == SPISOR_MALFORMED);
    CHECK(plugin.http->travels_in_clear(plugin.http->context, NULL, NULL, NULL) == SPISOR_MALFORMED);
    close_plugin(&plugin);
}

/** A manifest names no private address for the user: neither as a target nor as a setting's default. */
static void the_private_network_is_never_reached_in_clear_on_the_manifests_word(void) {
    opened_plugin plugin;
    open_plugin(&plugin, "literalnet", "[{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"http://192.168.1.5\"}]");
    expect_reach(&plugin, "http://192.168.1.5/", 0);
    expect_refused(&plugin, "http://192.168.1.5/", "a default or a target the plugin.json gives does not count");
    close_plugin(&plugin);
    open_defaulting(&plugin, "defaultnet", CONNECT_SETTING, "\"http://192.168.1.5\"");
    expect_reach(&plugin, "http://192.168.1.5/", 0);
    expect_refused(&plugin, "http://192.168.1.5/", "the setting endpoints is a default, which does not count as listed");
    expect_refused(&plugin, "http://192.168.1.5/", "a default or a target the plugin.json gives does not count");
    list_endpoints("defaultnet", "[\"http://192.168.1.6\", \"http://127.0.0.1:81\"]");
    expect_reach(&plugin, "http://192.168.1.5/", 0);
    expect_reach(&plugin, "http://192.168.1.6/", 1);
    list_endpoints("defaultnet", "\"http://192.168.1.5\"");
    expect_reach(&plugin, "http://192.168.1.5/", 1);
    char told[TEXT_SIZE];
    CHECK(try_url(&plugin, "http://192.168.1.8/", told) == SPISOR_REFUSED && !holds(told, "is a default"));
    write_own_settings_files(&plugin, "defaultnet", "{\"endpoints\": \"http://192.168.1.7\"}");
    expect_reach(&plugin, "http://192.168.1.7/", 0);
    close_plugin(&plugin);
}

/** The proxy a request names is no url it reaches: it is judged as an http proxy, wherever it stands. */
static void a_requests_own_proxy_may_stand_on_another_machine(void) {
    static const struct {
        const char *proxy;
        spisor_status expected;
    } judged[] = {{"http://192.0.2.7:3128", SPISOR_OK},        {"http://proxy.example:3128", SPISOR_OK},
                  {"http://127.0.0.1:3128", SPISOR_OK},        {"http://192.0.2.7:3129", SPISOR_REFUSED},
                  {"https://api.example:443", SPISOR_REFUSED}, {"http://literal.example:3128", SPISOR_REFUSED}};
    opened_plugin plugin;
    open_plugin(&plugin, "relayed", "[{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"setting:endpoints\"}, "
                                    "{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"http://literal.example:3128\"}]");
    list_endpoints("relayed", "[\"https://api.example\", \"http://192.0.2.7:3128\", \"http://proxy.example:3128\", "
                              "\"http://127.0.0.1:3128\"]");
    for (size_t index = 0; index < sizeof judged / sizeof judged[0]; index++) {
        spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
        spisor_status status = runtime_http_check_access(plugin.scope.storage, "https://api.example/v1", judged[index].proxy,
                                                         &refusal);
        if (status != judged[index].expected) {
            fprintf(stderr, "the proxy %s answered %d: %s\n", judged[index].proxy, (int)status,
                    refusal.detail == NULL ? "" : refusal.detail);
            check_failures++;
        }
        spisor_refusal_release(&refusal);
    }
    expect_reach(&plugin, "http://192.0.2.7:3128/", 0);
    close_plugin(&plugin);
    open_defaulting(&plugin, "defaultrelay", CONNECT_SETTING, "[\"https://api.example\", \"http://192.168.1.9:3128\"]");
    CHECK(runtime_http_check_access(plugin.scope.storage, "https://api.example/v1", "http://192.168.1.9:3128", NULL) ==
          SPISOR_OK);
    expect_reach(&plugin, "http://192.168.1.9:3128/", 0);
    close_plugin(&plugin);
}

typedef struct waiting_open {
    const opened_plugin *plugin;
    const char *url;
    spisor_status status;
    char told[TEXT_SIZE];
} waiting_open;

static void open_and_wait(void *argument) {
    waiting_open *waiting = argument;
    waiting->status = try_url(waiting->plugin, waiting->url, waiting->told);
}

/** An endpoint the user removes while a request waits is not followed to by a redirect that comes after. */
static void an_endpoint_removed_while_a_request_runs_is_not_redirected_to(void) {
    http_fixture *removed = http_fixture_start(&SMALL_ROUTE, 1);
    char location[128];
    char list[TEXT_SIZE];
    char url[128];
    opened_plugin plugin;
    waiting_open waiting = {&plugin, url, SPISOR_OK, ""};
    runtime_thread thread;
    snprintf(location, sizeof location, "Location: http://127.0.0.1:%u/v1/small\r\n",
             (unsigned)http_fixture_port(removed));
    http_route slow = {"/slow", 302, location, "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 1500, 0};
    http_fixture *kept = http_fixture_start(&slow, 1);
    snprintf(url, sizeof url, "http://127.0.0.1:%u/slow", (unsigned)http_fixture_port(kept));
    open_plugin(&plugin, "changing", CONNECT_MEMBER);
    snprintf(list, sizeof list, "[{\"baseUrl\": \"%s\"}, {\"baseUrl\": \"http://127.0.0.1:%u\"}]", url,
             (unsigned)http_fixture_port(removed));
    list_endpoints("changing", list);
    CHECK(runtime_thread_start(&thread, open_and_wait, &waiting));
    runtime_pause_milliseconds(500);
    snprintf(list, sizeof list, "[{\"baseUrl\": \"%s\"}]", url);
    list_endpoints("changing", list);
    runtime_thread_join(&thread);
    CHECK(waiting.status == SPISOR_REFUSED);
    CHECK(holds(waiting.told, "redirected to") && holds(waiting.told, "access does not name"));
    close_plugin(&plugin);
    expect_asked(kept, "the endpoint that redirects", 1);
    expect_asked(removed, "the endpoint removed meanwhile", 0);
}

/** A response already open ends as it would; only the next request asks the changed setting. */
static void a_response_already_open_outlives_its_endpoint(void) {
    http_fixture *server = http_fixture_start(&SMALL_ROUTE, 1);
    runtime_http_response response = SPISOR_INIT(runtime_http_response);
    runtime_http_chunk chunk = SPISOR_INIT(runtime_http_chunk);
    opened_plugin plugin;
    char list[TEXT_SIZE];
    char url[128];
    snprintf(url, sizeof url, "http://127.0.0.1:%u/v1/small", (unsigned)http_fixture_port(server));
    snprintf(list, sizeof list, "[{\"baseUrl\": \"%s\"}]", url);
    open_plugin(&plugin, "outliving", CONNECT_MEMBER);
    list_endpoints("outliving", list);
    runtime_http_request request = request_of(url);
    CHECK(plugin.http->open(plugin.http->context, &request, &response, NULL) == SPISOR_OK);
    list_endpoints("outliving", "[]");
    CHECK(plugin.http->read(plugin.http->context, response.body, &chunk, NULL) == SPISOR_OK && chunk.length > 0);
    plugin.http->release_chunk(plugin.http->context, &chunk);
    release_answer(plugin.http, &response);
    expect_refused(&plugin, url, "names that origin");
    close_plugin(&plugin);
    expect_asked(server, "the endpoint removed later", 1);
}

static void a_redirect_reaches_listed_endpoints_alone_and_carries_no_key(void) {
    http_fixture *listed = http_fixture_start(&SMALL_ROUTE, 1);
    http_fixture *unlisted = http_fixture_start(&SMALL_ROUTE, 1);
    const char *key = "X-Key: s3cret";
    opened_plugin plugin;
    char to_listed[128];
    char to_unlisted[128];
    char list[TEXT_SIZE];
    char told[TEXT_SIZE];
    char url[128];
    snprintf(to_listed, sizeof to_listed, "Location: http://127.0.0.1:%u/v1/small\r\n",
             (unsigned)http_fixture_port(listed));
    snprintf(to_unlisted, sizeof to_unlisted, "Location: http://localhost:%u/v1/small\r\n",
             (unsigned)http_fixture_port(unlisted));
    http_route routes[] = {
        {"/listed", 302, to_listed, "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0},
        {"/unlisted", 302, to_unlisted, "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0},
        {"/remote", 302, "Location: http://far.example/v1\r\n", "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0},
        {"/private", 302, "Location: http://192.168.1.5:9/v1\r\n", "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0}};
    http_fixture *start = http_fixture_start(routes, sizeof routes / sizeof routes[0]);
    snprintf(list, sizeof list,
             "[{\"baseUrl\": \"http://127.0.0.1:%u\"}, {\"baseUrl\": \"http://127.0.0.1:%u\"}, "
             "{\"baseUrl\": \"http://far.example\"}]",
             (unsigned)http_fixture_port(start), (unsigned)http_fixture_port(listed));
    open_plugin(&plugin, "redirected", CONNECT_MEMBER);
    list_endpoints("redirected", list);
    snprintf(url, sizeof url, "http://127.0.0.1:%u/listed", (unsigned)http_fixture_port(start));
    runtime_http_request request = request_of(url);
    request.secret_header_lines = &key;
    request.secret_header_line_count = 1;
    CHECK(try_request(&plugin, &request, told) == SPISOR_OK);
    snprintf(url, sizeof url, "http://127.0.0.1:%u/unlisted", (unsigned)http_fixture_port(start));
    CHECK(try_url(&plugin, url, told) == SPISOR_REFUSED && holds(told, "redirected to"));
    snprintf(url, sizeof url, "http://127.0.0.1:%u/remote", (unsigned)http_fixture_port(start));
    CHECK(try_url(&plugin, url, told) == SPISOR_REFUSED);
    snprintf(url, sizeof url, "http://127.0.0.1:%u/private", (unsigned)http_fixture_port(start));
    CHECK(try_url(&plugin, url, told) == SPISOR_REFUSED && holds(told, "redirected to http://192.168.1.5:9"));
    close_plugin(&plugin);
    expect_asked(start, "the endpoint that redirects", 4);
    expect_asked(unlisted, "a server the user never listed", 0);
    char *log = http_fixture_stop(listed);
    CHECK(holds(log, "GET /v1/small ") && !holds(log, "s3cret"));
    spisor_memory_release(log);
}

/** A plain http endpoint is this machine's, so a proxy, though declared, never carries a request to it. */
static void a_plain_http_endpoint_is_never_sent_through_a_proxy(void) {
    http_fixture *server = http_fixture_start(&SMALL_ROUTE, 1);
    http_fixture *proxy = http_fixture_start_proxy();
    opened_plugin plugin;
    char list[TEXT_SIZE];
    char told[TEXT_SIZE];
    char url[128];
    char relay[96];
    snprintf(url, sizeof url, "http://127.0.0.1:%u/v1/small", (unsigned)http_fixture_port(server));
    snprintf(relay, sizeof relay, "http://127.0.0.1:%u", (unsigned)http_fixture_port(proxy));
    snprintf(list, sizeof list, "[{\"baseUrl\": \"%s\"}, {\"baseUrl\": \"%s\"}]", url, relay);
    open_plugin(&plugin, "proxied", CONNECT_MEMBER);
    list_endpoints("proxied", list);
    runtime_http_request request = request_of(url);
    request.proxy = relay;
    CHECK(try_request(&plugin, &request, told) == SPISOR_REFUSED);
    close_plugin(&plugin);
    expect_asked(server, "the endpoint", 0);
    expect_asked(proxy, "the proxy", 0);
}

/** A `proxy` entry reads its member the same way, and widens no `connect`. */
static void a_proxy_entry_names_a_member_as_well(void) {
    static const struct {
        const char *url;
        int routes;
    } judged[] = {{"http://pool.example:3128", 1}, {"https://pool.example:3129", 0}, {"http://pool.example:3130", 0}};
    opened_plugin plugin;
    open_plugin(&plugin, "pooled", MEMBER_ENTRY("network", "proxy", "setting:endpoints", "\"proxy\""));
    list_endpoints("pooled", "[{\"proxy\": \"http://pool.example:3128\"}, {\"proxy\": \"https://pool.example:3129\"}, "
                             "{\"baseUrl\": \"http://pool.example:3130\"}]");
    for (size_t index = 0; index < sizeof judged / sizeof judged[0]; index++) {
        int allowed = -1;
        CHECK(runtime_http_may_route_through(plugin.scope.storage, judged[index].url, &allowed) == SPISOR_OK);
        CHECK(allowed == judged[index].routes);
        expect_reach(&plugin, judged[index].url, 0);
    }
    close_plugin(&plugin);
}

/** A literal target follows the rule a listed one does: https, or plain http to a named loopback host. */
static void a_literal_target_reaches_plain_http_on_loopback_alone(void) {
    opened_plugin plugin;
    open_plugin(&plugin, "literal",
                "[{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"http://127.0.0.1:8080\"}, "
                "{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"http://far.example\"}]");
    expect_reach(&plugin, "http://127.0.0.1:8080/x", 1);
    expect_reach(&plugin, "http://127.0.0.1:8081/x", 0);
    expect_reach(&plugin, "http://far.example/", 0);
    close_plugin(&plugin);
}

int main(void) {
    spisor_json_use_library_allocator();
    start_scope_place(&place, "scope-endpoints", "endpoints");
    each_listed_endpoint_is_reached_and_nothing_else();
    an_origin_is_compared_whole_and_never_by_prefix();
    an_endpoint_that_is_no_usable_url_grants_nothing();
    a_faulty_endpoint_is_left_out_and_named_and_the_rest_work();
    a_long_list_of_faults_is_named_in_part_and_counted();
    a_setting_that_holds_no_list_grants_nothing_and_is_named();
    a_plugin_adds_no_endpoint_of_its_own();
    a_member_no_list_setting_could_hold_is_refused_at_open();
    a_target_with_an_empty_name_in_its_key_grants_nothing();
    a_default_that_lists_an_endpoint_is_refused_at_open();
    the_private_network_is_reached_in_clear_where_the_user_listed_the_address();
    a_metadata_address_is_refused_though_listed_and_told_why();
    the_private_network_is_never_reached_in_clear_on_the_manifests_word();
    a_requests_own_proxy_may_stand_on_another_machine();
    an_endpoint_removed_while_a_request_runs_is_not_redirected_to();
    a_response_already_open_outlives_its_endpoint();
    a_redirect_reaches_listed_endpoints_alone_and_carries_no_key();
    a_plain_http_endpoint_is_never_sent_through_a_proxy();
    a_proxy_entry_names_a_member_as_well();
    a_literal_target_reaches_plain_http_on_loopback_alone();
    runtime_scopes_end();
    scope_place_free(&place);
    return check_summary("scope_endpoints_test");
}
