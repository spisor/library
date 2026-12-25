/**
 * @file
 * A route through the real host: spisor-host runs an action of the C fixture plugin, a provider asking through its
 * scope's `http`, in the c-host layer beside the C route fixture, which reads its proxies through its scope's config,
 * registers through its scope's routes and answers the first proxy until it hears that proxy limited. The provider
 * reaches a name no resolver knows over plain http, so only a proxy can carry it there: each proxy is a loopback
 * fixture carrying every request to one loopback server, and its log shows which one carried a request. A world with
 * no route plugin shows the provider making the same calls unaware: its request goes directly and `limited` answers
 * NONE.
 */

#include "c_plugin_fixture.h"

#include "http_fixture.h"
#include "manifest_fixture.h"
#include "runtime/http.h"
#include "runtime/routes.h"

#define PROVIDER "fixture-provider"
#define ROUTER "route-fixture"
#define ROUTER_VERSION "1.0.0"
#define ROUTE_KEY "account-1"
#define TARGET_HOST "tunnel-target.invalid"
#define GREETING "hello through the route"
#define ACTION_BYTES 1024
#define MEMBER_BYTES 4096

/** The loopback server every request reaches, and the two proxies the route lists, in its order. */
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

/**
 * The C fixture plugin as PROVIDER: its access one network connect target, `setting:api`, the setting naming `api`,
 * and the action fetch-limited, which GETs url under the route key, reports the response limited, then GETs it again.
 */
static void list_provider(host_world *world, const char *api, const char *url) {
    char action[ACTION_BYTES];
    char members[MEMBER_BYTES];
    snprintf(action, sizeof action,
             "\"fetch-limited\": {\"call\": {\"service\": \"" PROVIDER ":fetcher\", \"method\": \"fetch-routed\", "
             "\"argument\": {\"url\": \"%s\", \"key\": \"" ROUTE_KEY "\", \"limited\": \"yes\", \"again\": \"yes\"}}}",
             url);
    snprintf(members, sizeof members,
             ", \"config\": {\"name\": \"" PROVIDER "\", \"defaults\": {\"api\": \"%s\"}}, "
             "\"settings\": {\"api\": {\"type\": \"text\"}}, "
             "\"access\": [{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"setting:api\"}], "
             "\"actions\": {%s}",
             api, action);
    list_c_plugin(world, PROVIDER, "c", "fetcher", "[\"" RUNTIME_HTTP_SERVICE "\"]", members);
}

/** The C route fixture as ROUTER in c: its `proxies` setting, the user's, holding the two proxies' origins. */
static void list_router(host_world *world, const loopback *proxies) {
    install_base *base = &world->base;
    char first[64];
    char second[64];
    char manifest[MEMBER_BYTES];
    const char *library = file_name_of(ROUTE_FIXTURE_PLUGIN_PATH);
    origin_of(proxies->first, first, sizeof first);
    origin_of(proxies->second, second, sizeof second);
    snprintf(manifest, sizeof manifest,
             "{\"id\": \"" ROUTER "\", \"importName\": \"" ROUTER "\", \"version\": \"" ROUTER_VERSION
             "\", \"language\": \"c\", \"entry\": \"%s\", "
             "\"services\": {\"consumes\": [\"" RUNTIME_ROUTES_SERVICE "\", \"weivel.config\"]}, "
             "\"config\": {\"name\": \"" ROUTER "\", \"defaults\": {\"proxies\": [\"%s\", \"%s\"]}}, "
             "\"settings\": {\"proxies\": {\"type\": \"list\"}}, "
             "\"access\": [{\"kind\": \"network\", \"mode\": \"route\", \"target\": \"any\"}, "
             "{\"kind\": \"network\", \"mode\": \"proxy\", \"target\": \"setting:proxies\"}]}",
             library, first, second);
    char *folder = runtime_joined(base->root, "inputs/" ROUTER);
    write_manifest_in(folder, manifest);
    char *manifest_path = runtime_joined(folder, "plugin.json");
    cJSON *item = catalog_item(base, ROUTER, "plugin", "c", ROUTER_VERSION);
    list_platform_copy(base, item, ROUTER, ROUTER_VERSION, "plugin.json", manifest_path);
    list_platform_copy(base, item, ROUTER, ROUTER_VERSION, library, ROUTE_FIXTURE_PLUGIN_PATH);
    spisor_memory_release(manifest_path);
    spisor_memory_release(folder);
}

/** A loader requiring the plugins `required` names, run by the build's c-host over the runtime that takes plain http. */
static void install_world(host_world *world, const char *label, const char *required, const loopback *proxies,
                          const char *api, const char *url) {
    start_world_at(world, "route-proof", label);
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
        list_router(world, proxies);
    }
    list_file(base, catalog_item(base, "forebay-library", "library", NULL, "0.1.2"), "forebay-library", "0.1.2",
              "package.json", "{\"version\": \"0.1.2\"}", 1);
    list_staged_c_host(base);
    write_catalog(base);
    CHECK(world_install(world, NULL, world->bin) == 0);
}

/** Runs the provider's fetch-limited, expecting `expected` in what it printed, its answer as JSON text. */
static void expect_action(host_world *world, const char *expected, const char *label) {
    program run;
    int code = run_action(world, &run, PROVIDER, "fetch-limited");
    if (code != 0) {
        fprintf(stderr, "%s: fetch-limited answered %d: %s\n%s\n", label, code, run.out, run.err);
        check_failures++;
    }
    expect_contains(run.out, expected, label);
    program_free(&run);
}

static size_t occurrences(const char *text, const char *needle) {
    size_t count = 0;
    for (const char *at = text == NULL ? NULL : strstr(text, needle); at != NULL; at = strstr(at + 1, needle)) {
        count++;
    }
    return count;
}

/** How many requests for the target a proxy's log holds, each a CONNECT or an absolute-form request. */
static size_t requests_for_target(const char *log) {
    return occurrences(log, "CONNECT " TARGET_HOST ":") + occurrences(log, " http://" TARGET_HOST ":");
}

/**
 * (1) The route plugin runs in the provider's action's layer, reads its proxies through the real config and registers
 * through the real routes; (2) the provider's request succeeds through the first proxy; (3) the provider reports that
 * response limited, and its next request goes through the second; (4) the route plugin's deactivation ends its route,
 * which the host answers OK. `label` names the world of plugins in the order `required` lists them: with the provider
 * first its scope is opened before the route registers, and its requests are routed all the same.
 */
static void a_providers_requests_leave_the_way_the_route_chooses_and_a_limit_moves_the_next(const char *label,
                                                                                           const char *required) {
    loopback proxies;
    proxies.server = start_greeting_server();
    proxies.first = http_fixture_start_carrying_proxy(http_fixture_port(proxies.server));
    proxies.second = http_fixture_start_carrying_proxy(http_fixture_port(proxies.server));
    char url[160];
    char api[160];
    snprintf(url, sizeof url, "http://" TARGET_HOST ":%u/greeting", (unsigned)http_fixture_port(proxies.server));
    snprintf(api, sizeof api, "http://" TARGET_HOST ":%u", (unsigned)http_fixture_port(proxies.server));
    host_world world;
    install_world(&world, label, required, &proxies, api, url);
    expect_action(&world, GREETING "\\nlimited: OK\\n" GREETING, "both requests, the first reported limited");
    char *steps = read_text_file(world.activations);
    expect_contains(steps, ROUTER " registered", "the route registered in the action's layer");
    expect_contains(steps, ROUTER " unregistered OK", "the route ended with the host's OK");
    if (strstr(steps, "unregister answered") != NULL) {
        fprintf(stderr, "the host did not answer OK to the route's end:\n%s\n", steps);
        check_failures++;
    }
    spisor_memory_release(steps);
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

/** (5) With no route plugin the provider makes the same calls unaware: its requests go directly, limited answers NONE. */
static void without_a_route_plugin_requests_go_directly_and_limited_answers_none(void) {
    http_fixture *server = start_greeting_server();
    char url[160];
    char api[160];
    snprintf(url, sizeof url, "http://127.0.0.1:%u/greeting", (unsigned)http_fixture_port(server));
    snprintf(api, sizeof api, "http://127.0.0.1:%u", (unsigned)http_fixture_port(server));
    host_world world;
    install_world(&world, "direct", "[\"" PROVIDER "\"]", NULL, api, url);
    expect_action(&world, GREETING "\\nlimited: NONE\\n" GREETING, "both requests with no route plugin");
    finish_world(&world);
    char *server_log = http_fixture_stop(server);
    CHECK(occurrences(server_log, "GET /greeting ") == 2);
    spisor_memory_release(server_log);
}

int main(void) {
    user_path_guard guard;
    guard_user_path(&guard);
    a_providers_requests_leave_the_way_the_route_chooses_and_a_limit_moves_the_next(
        "route-first", "[\"" ROUTER "\", \"" PROVIDER "\"]");
    a_providers_requests_leave_the_way_the_route_chooses_and_a_limit_moves_the_next(
        "route-last", "[\"" PROVIDER "\", \"" ROUTER "\"]");
    without_a_route_plugin_requests_go_directly_and_limited_answers_none();
    expect_user_path_unchanged(&guard);
    return check_summary("route_proof_test");
}
