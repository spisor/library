#include "c_plugin_fixture.h"

#include "http_fixture.h"
#include "runtime/http.h"

/**
 * @file
 * What the real host answers a plugin whose contracts it cannot keep: one built for a later revision of a service, and one
 * needing, beside what its action uses, a service the runtime keeps for its host, so its action would run if it got that.
 * Neither is activated, each is told by name, and a plugin beside them runs.
 */

#define KEPT "kept-plugin"
#define LATER "later-plugin"
#define INSIDER "insider-plugin"
#define HOST_ONLY_SERVICE "install"
#define NEEDED(id) "[{\"id\": \"" id "\", \"optional\": false}]"
#define NEEDED_BESIDE_HTTP(id)                                                                                         \
    "[{\"id\": \"" RUNTIME_HTTP_SERVICE "\", \"optional\": false}, {\"id\": \"" id "\", \"optional\": false}]"

static const http_route GREETING_ROUTE = {"/greeting", 200, NULL, "hello", 5, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};

static void fetch_members(char *members, size_t capacity, const char *id, const char *contracts, unsigned short port) {
    snprintf(members, capacity,
             ", %s\"config\": {\"name\": \"%s\", \"defaults\": {\"api\": \"http://127.0.0.1:%u\"}}, "
             "\"settings\": {\"api\": {\"type\": \"text\"}}, "
             "\"access\": [{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"setting:api\"}], "
             "\"actions\": {\"fetch\": {\"call\": {\"service\": \"%s:fetcher\", \"method\": \"fetch\", "
             "\"argument\": {\"url\": \"http://127.0.0.1:%u/greeting\"}}}}",
             contracts, id, (unsigned)port, id, (unsigned)port);
}

static void list_fetcher(host_world *world, const char *id, const char *consumes, const char *contracts,
                         const http_fixture *server) {
    char members[2048];
    fetch_members(members, sizeof members, id, contracts, http_fixture_port(server));
    list_c_plugin(world, id, "c", "fetcher", consumes, members);
}

static void install_refusal_world(host_world *world, const http_fixture *server) {
    start_world_at(world, "contract-refusal", "world");
    install_fake_application(world);
    install_base *base = &world->base;
    list_native_spisor_host(base, "1.0.0");
    char *runtime_folder = runtime_joined(PLAIN_HTTP_BUNDLES_PATH, "runtime");
    list_runtime_staged_in(base, runtime_folder);
    spisor_memory_release(runtime_folder);
    cJSON *application = application_json(APPLICATION_ID, APPLICATION_ID, "{\"fake\": \"fixture-pkg\"}");
    list_loader_requiring(base, LOADER_ID, "1.0.0", application, "[]", 0, "[]",
                          "[\"" LATER "\", \"" INSIDER "\", \"" KEPT "\"]");
    list_fetcher(world, KEPT, NEEDED(RUNTIME_HTTP_SERVICE), "", server);
    list_fetcher(world, LATER, NEEDED(RUNTIME_HTTP_SERVICE), "\"contracts\": {\"" RUNTIME_HTTP_SERVICE "\": 2}, ", server);
    list_fetcher(world, INSIDER, NEEDED_BESIDE_HTTP(HOST_ONLY_SERVICE), "", server);
    list_file(base, catalog_item(base, "forebay-library", "library", NULL, "0.1.2"), "forebay-library", "0.1.2",
              "package.json", "{\"version\": \"0.1.2\"}", 1);
    list_staged_c_host(base);
    write_catalog(base);
    CHECK(world_install(world, NULL, world->bin) == 0);
}

static void expect_refused(host_world *world, const char *plugin, const char *missing) {
    program run;
    int code = run_action(world, &run, plugin, "fetch");
    if (code == 0) {
        fprintf(stderr, "%s ran without %s: %s\n", plugin, missing, run.out);
        check_failures++;
    }
    expect_contains(run.err, missing, plugin);
    program_free(&run);
}

static void expect_runs(host_world *world, const char *plugin) {
    program run;
    int code = run_action(world, &run, plugin, "fetch");
    if (code != 0) {
        fprintf(stderr, "%s answered %d: %s\n%s\n", plugin, code, run.out, run.err);
        check_failures++;
    }
    program_free(&run);
}

int main(void) {
    user_path_guard guard;
    guard_user_path(&guard);
    http_fixture *server = http_fixture_start(&GREETING_ROUTE, 1);
    host_world world;
    install_refusal_world(&world, server);
    expect_refused(&world, LATER, "needs revision 2 of \"" RUNTIME_HTTP_SERVICE "\", and revision 1 is offered");
    expect_refused(&world, INSIDER, "needs \"" HOST_ONLY_SERVICE "\", which is not offered");
    expect_runs(&world, KEPT);
    spisor_memory_release(http_fixture_stop(server));
    finish_world(&world);
    expect_user_path_unchanged(&guard);
    return check_summary("contract_refusal_test");
}
