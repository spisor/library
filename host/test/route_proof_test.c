/**
 * @file
 * forebay's proxy-pool, built from the checkout repo.json pins, run by spisor-host in the c-host layer beside the C
 * fixture plugin as a provider asking through its scope's `http`. The provider reaches a name no resolver knows over
 * plain http, so only a proxy can carry it there: each listed proxy is a loopback fixture carrying every request to
 * one loopback server, and its log shows which one carried a request. A world without proxy-pool shows the provider
 * making the same calls unaware: its request goes directly and `limited` answers NONE.
 */

#include "c_plugin_fixture.h"

#include "http_fixture.h"
#include "runtime/http.h"

#define PROVIDER "fixture-provider"
#define POOL "proxy-pool"
#define POOL_VERSION "0.1.0"
#define ROUTE_KEY "account-1"
#define TARGET_HOST "tunnel-target.invalid"
#define GREETING "hello through the pool"
#define STORE "plugins/" POOL "/" POOL ".json"
#define ACTION_BYTES 1024
#define MEMBER_BYTES 4096

/** The loopback server every request reaches, and the two proxies the pool lists, in its order. */
typedef struct loopback {
    http_fixture *server;
    http_fixture *first;
    http_fixture *second;
} loopback;

static http_fixture *start_greeting_server(void) {
    static const http_route route = {"/greeting", 200, NULL, GREETING, sizeof GREETING - 1, HTTP_ROUTE_BODY_LENGTH,
                                     NULL, NULL, 0, 0};
    return http_fixture_start(&route, 1);
}

static void origin_of(const http_fixture *fixture, char *origin, size_t capacity) {
    snprintf(origin, capacity, "http://127.0.0.1:%u", (unsigned)http_fixture_port(fixture));
}

/** An action calling the provider's fetch-routed for url with the route key, reporting the response limited if asked. */
static void routed_action(char *text, size_t capacity, const char *name, const char *url, int limited) {
    snprintf(text, capacity,
             "\"%s\": {\"call\": {\"service\": \"" PROVIDER ":fetcher\", \"method\": \"fetch-routed\", "
             "\"argument\": {\"url\": \"%s\", \"key\": \"" ROUTE_KEY "\"%s}}}",
             name, url, limited ? ", \"limited\": \"yes\"" : "");
}

/**
 * The C fixture plugin as PROVIDER: its access one network connect target, `setting:api`, the setting naming url's
 * origin, and two actions, fetch-limited reporting its response limited and fetch-again not.
 */
static void list_provider(host_world *world, const char *api, const char *url) {
    char limited[ACTION_BYTES];
    char again[ACTION_BYTES];
    char members[MEMBER_BYTES];
    routed_action(limited, sizeof limited, "fetch-limited", url, 1);
    routed_action(again, sizeof again, "fetch-again", url, 0);
    snprintf(members, sizeof members,
             ", \"config\": {\"name\": \"" PROVIDER "\", \"defaults\": {\"api\": \"%s\"}}, "
             "\"settings\": {\"api\": {\"type\": \"text\"}}, "
             "\"access\": [{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"setting:api\"}], "
             "\"actions\": {%s, %s}",
             api, limited, again);
    list_c_plugin(world, PROVIDER, "c", "fetcher", "[\"" RUNTIME_HTTP_SERVICE "\"]", members);
}

/**
 * proxy-pool's own plugin.json with the user's settings as its defaults: both proxies listed, each placed in the
 * provider's scope, which alone is automatic, so a pool that read no setting, or placed every proxy in the global
 * scope, would choose none.
 */
static void list_pool(host_world *world, const loopback *proxies) {
    install_base *base = &world->base;
    char first[64];
    char second[64];
    origin_of(proxies->first, first, sizeof first);
    origin_of(proxies->second, second, sizeof second);
    char *manifest_text = read_text_file(PROXY_POOL_MANIFEST_PATH);
    cJSON *manifest = manifest_text == NULL ? NULL : cJSON_Parse(manifest_text);
    CHECK(manifest != NULL);
    cJSON *defaults = cJSON_CreateObject();
    cJSON *listed = cJSON_AddArrayToObject(defaults, "proxies");
    cJSON_AddItemToArray(listed, cJSON_CreateString(first));
    cJSON_AddItemToArray(listed, cJSON_CreateString(second));
    cJSON *modes = cJSON_AddObjectToObject(defaults, "modes");
    cJSON_AddStringToObject(modes, "default", "disabled");
    cJSON_AddStringToObject(modes, "provider:" PROVIDER, "automatic");
    cJSON_AddObjectToObject(defaults, "manualSelection");
    cJSON *scopes = cJSON_AddObjectToObject(defaults, "scopes");
    cJSON_AddStringToObject(scopes, first, "provider:" PROVIDER);
    cJSON_AddStringToObject(scopes, second, "provider:" PROVIDER);
    cJSON_ReplaceItemInObjectCaseSensitive(cJSON_GetObjectItemCaseSensitive(manifest, "config"), "defaults", defaults);
    char *written = cJSON_Print(manifest);
    char *folder = runtime_joined(base->root, "inputs/" POOL);
    write_in(folder, "plugin.json", written);
    char *manifest_path = runtime_joined(folder, "plugin.json");
    cJSON *item = catalog_item(base, POOL, "plugin", "c", POOL_VERSION);
    list_platform_copy(base, item, POOL, POOL_VERSION, "plugin.json", manifest_path);
    list_platform_copy(base, item, POOL, POOL_VERSION, file_name_of(PROXY_POOL_PLUGIN_PATH), PROXY_POOL_PLUGIN_PATH);
    spisor_memory_release(manifest_path);
    spisor_memory_release(folder);
    cJSON_free(written);
    cJSON_Delete(manifest);
    spisor_memory_release(manifest_text);
}

/** A loader requiring the plugins `required` names, run by the build's c-host over the runtime that takes plain http. */
static void install_world(host_world *world, const char *label, const char *required, const loopback *proxies,
                          const char *api, const char *url) {
    start_world_at(world, "proxy-pool-proof", label);
    install_fake_application(world);
    install_base *base = &world->base;
    list_native_spisor_host(base, "1.0.0");
    char *runtime_folder = runtime_joined(PLAIN_HTTP_BUNDLES_PATH, "runtime");
    list_runtime_staged_in(base, runtime_folder);
    spisor_memory_release(runtime_folder);
    cJSON *application = application_json(APPLICATION_ID, APPLICATION_ID, "{\"fake\": \"fixture-pkg\"}");
    list_loader_requiring(base, LOADER_ID, "1.0.0", application, "[]", 0, "[]", required);
    list_provider(world, api, url);
    if (proxies != NULL) {
        list_pool(world, proxies);
    }
    list_file(base, catalog_item(base, "forebay-library", "library", NULL, "0.1.2"), "forebay-library", "0.1.2",
              "package.json", "{\"version\": \"0.1.2\"}", 1);
    list_staged_c_host(base);
    write_catalog(base);
    CHECK(world_install(world, NULL, world->bin) == 0);
}

/** Runs the provider's action, expecting it to answer the greeting and, when `limited` is given, that line too. */
static void expect_action(host_world *world, const char *action, const char *limited, const char *label) {
    program run;
    int code = run_action(world, &run, PROVIDER, action);
    if (code != 0) {
        fprintf(stderr, "%s: %s answered %d: %s\n%s\n", label, action, code, run.out, run.err);
        check_failures++;
    }
    expect_contains(run.out, GREETING, label);
    if (limited != NULL) {
        expect_contains(run.out, limited, label);
    }
    program_free(&run);
}

/** How many requests for the target a proxy's log holds, each a CONNECT or an absolute-form request. */
static size_t requests_for_target(const char *log) {
    size_t count = 0;
    for (const char *at = log == NULL ? NULL : strstr(log, TARGET_HOST); at != NULL; at = strstr(at + 1, TARGET_HOST)) {
        size_t before = (size_t)(at - log);
        count += (before >= strlen("CONNECT ") && strncmp(at - strlen("CONNECT "), "CONNECT ", strlen("CONNECT ")) == 0) ||
                 (before >= strlen(" http://") && strncmp(at - strlen(" http://"), " http://", strlen(" http://")) == 0);
    }
    return count;
}

static size_t occurrences(const char *text, const char *needle) {
    size_t count = 0;
    for (const char *at = text == NULL ? NULL : strstr(text, needle); at != NULL; at = strstr(at + 1, needle)) {
        count++;
    }
    return count;
}

static double stat_of(const cJSON *store, const char *proxy, const char *name) {
    const cJSON *stats = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(store, "stats"), proxy);
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(stats, name);
    return cJSON_IsNumber(value) ? value->valuedouble : -1;
}

/**
 * (1) proxy-pool activates, reads its settings through the real config and registers through the real routes, and
 * (2) the provider's request is answered through the proxy it chose, the first listed; (3) the provider reports that
 * response limited, and its next request goes through the second; (4) the pool's deactivation ends its route, which
 * the host answers OK: only then does it write what the store does not hold yet, the second proxy's success, heard
 * within ten seconds of the write its assignment made.
 */
static void requests_leave_through_the_pools_proxies_and_a_limit_moves_the_next(void) {
    loopback proxies;
    proxies.server = start_greeting_server();
    proxies.first = http_fixture_start_carrying_proxy(http_fixture_port(proxies.server));
    proxies.second = http_fixture_start_carrying_proxy(http_fixture_port(proxies.server));
    char url[160];
    char api[160];
    snprintf(url, sizeof url, "http://" TARGET_HOST ":%u/greeting", (unsigned)http_fixture_port(proxies.server));
    snprintf(api, sizeof api, "http://" TARGET_HOST ":%u", (unsigned)http_fixture_port(proxies.server));
    host_world world;
    install_world(&world, "pooled", "[\"" POOL "\", \"" PROVIDER "\"]", &proxies, api, url);
    expect_action(&world, "fetch-limited", "limited: OK", "the first request, reported limited");
    expect_action(&world, "fetch-again", NULL, "the next request");
    char second[64];
    origin_of(proxies.second, second, sizeof second);
    char first[64];
    origin_of(proxies.first, first, sizeof first);
    cJSON *store = json_in(world.base.cache, STORE);
    if (stat_of(store, second, "checks") != 1) {
        fprintf(stderr, "the store holds %.0f checks for the second proxy, expected the one heard before the route "
                        "ended\n", stat_of(store, second, "checks"));
        check_failures++;
    }
    CHECK(stat_of(store, first, "ipRateLimitHits") == 1);
    cJSON_Delete(store);
    finish_world(&world);
    char *first_log = http_fixture_stop(proxies.first);
    char *second_log = http_fixture_stop(proxies.second);
    char *server_log = http_fixture_stop(proxies.server);
    if (requests_for_target(first_log) != 1 || requests_for_target(second_log) != 1) {
        fprintf(stderr, "the first proxy carried %zu requests and the second %zu, expected one each\n%s\n---\n%s\n",
                requests_for_target(first_log), requests_for_target(second_log), first_log, second_log);
        check_failures++;
    }
    CHECK(occurrences(server_log, "GET /greeting ") == 2);
    spisor_memory_release(first_log);
    spisor_memory_release(second_log);
    spisor_memory_release(server_log);
}

/** (5) Without proxy-pool the provider makes the same calls unaware: its request goes directly, and limited answers NONE. */
static void without_the_pool_a_request_goes_directly_and_limited_answers_none(void) {
    http_fixture *server = start_greeting_server();
    char url[160];
    char api[160];
    snprintf(url, sizeof url, "http://127.0.0.1:%u/greeting", (unsigned)http_fixture_port(server));
    snprintf(api, sizeof api, "http://127.0.0.1:%u", (unsigned)http_fixture_port(server));
    host_world world;
    install_world(&world, "direct", "[\"" PROVIDER "\"]", NULL, api, url);
    expect_action(&world, "fetch-limited", "limited: NONE", "the request with no pool installed");
    finish_world(&world);
    char *server_log = http_fixture_stop(server);
    CHECK(occurrences(server_log, "GET /greeting ") == 1);
    spisor_memory_release(server_log);
}

int main(void) {
    user_path_guard guard;
    guard_user_path(&guard);
    requests_leave_through_the_pools_proxies_and_a_limit_moves_the_next();
    without_the_pool_a_request_goes_directly_and_limited_answers_none();
    expect_user_path_unchanged(&guard);
    return check_summary("proxy_pool_proof_test");
}
