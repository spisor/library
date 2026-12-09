#include "c_plugin_fixture.h"

#include "http_fixture.h"
#include "runtime/http.h"

#define HTTP_PLUGIN "fetching-one"
#define GREETING "hello over http"
#define ACCESS_REFUSAL HTTP_PLUGIN " may not reach "
#define PLAIN_HTTP_VERSION_ENDING "-plain-http"

/** The loopback servers a world's plugin is pointed at: one its access declares, one it does not. */
typedef struct servers {
    http_fixture *declared;
    http_fixture *undeclared;
} servers;

static http_fixture *start_greeting_server(void) {
    static const http_route route = {"/greeting", 200, NULL, GREETING, sizeof GREETING - 1, HTTP_ROUTE_BODY_LENGTH,
                                     NULL, NULL, 0, 0};
    return http_fixture_start(&route, 1);
}

/** The plugin's action `name` calling its fetcher's `fetch` for the greeting of the server on port, as JSON members. */
static void fetch_action(char *text, size_t capacity, const char *name, unsigned short port) {
    snprintf(text, capacity,
             "\"%s\": {\"call\": {\"service\": \"" HTTP_PLUGIN ":fetcher\", \"method\": \"fetch\", "
             "\"argument\": {\"url\": \"http://127.0.0.1:%u/greeting\"}}}",
             name, (unsigned)port);
}

/**
 * The C fixture plugin as HTTP_PLUGIN in c, consuming its scope's http, its access one network connect target,
 * `setting:api`, the setting defaulting to the declared server's origin, and two actions: fetch-declared, reaching that
 * server, and fetch-undeclared, reaching the other.
 */
static void list_fetching_plugin(host_world *world, const servers *loopback) {
    unsigned short declared = http_fixture_port(loopback->declared);
    char reach_declared[512];
    char reach_undeclared[512];
    fetch_action(reach_declared, sizeof reach_declared, "fetch-declared", declared);
    unsigned short undeclared = http_fixture_port(loopback->undeclared);
    fetch_action(reach_undeclared, sizeof reach_undeclared, "fetch-undeclared", undeclared);
    char members[2048];
    snprintf(members, sizeof members,
             ", \"config\": {\"name\": \"" HTTP_PLUGIN "\", \"defaults\": {\"api\": \"http://127.0.0.1:%u\"}}, "
             "\"settings\": {\"api\": {\"type\": \"text\"}}, "
             "\"access\": [{\"kind\": \"network\", \"mode\": \"connect\", \"target\": \"setting:api\"}], "
             "\"actions\": {%s, %s}",
             (unsigned)declared, reach_declared, reach_undeclared);
    list_c_plugin(world, HTTP_PLUGIN, "c", "fetcher", "[\"" RUNTIME_HTTP_SERVICE "\"]", members);
}

/** The runtime staged in folder declares a version saying it lets download take plain http, so none mistakes it. */
static void expect_named_as_plain_http(const char *folder) {
    cJSON *declaration = json_in(folder, "library.json");
    const char *version = text_at(declaration, "version");
    size_t length = version == NULL ? 0 : strlen(version);
    size_t ending = strlen(PLAIN_HTTP_VERSION_ENDING);
    if (length <= ending || strcmp(version + length - ending, PLAIN_HTTP_VERSION_ENDING) != 0) {
        fprintf(stderr, "the plain-http runtime declares version %s\n", version == NULL ? "(none)" : version);
        check_failures++;
    }
    cJSON_Delete(declaration);
}

/**
 * A loader requiring HTTP_PLUGIN, run by the build's c-host bundle over the runtime that lets intisy/download take
 * plain http, which the loopback servers alone serve.
 */
static void install_http_world(host_world *world, const servers *loopback) {
    start_world_at(world, "c-plugin-http", "http");
    install_fake_application(world);
    install_base *base = &world->base;
    list_native_spisor_host(base, "1.0.0");
    char *runtime_folder = runtime_joined(PLAIN_HTTP_BUNDLES_PATH, "runtime");
    expect_named_as_plain_http(runtime_folder);
    list_runtime_staged_in(base, runtime_folder);
    spisor_memory_release(runtime_folder);
    cJSON *application = application_json(APPLICATION_ID, APPLICATION_ID, "{\"fake\": \"fixture-pkg\"}");
    list_loader_requiring(base, LOADER_ID, "1.0.0", application, "[]", 0, "[]", "[\"" HTTP_PLUGIN "\"]");
    list_fetching_plugin(world, loopback);
    list_file(base, catalog_item(base, "forebay-library", "library", NULL, "0.1.2"), "forebay-library", "0.1.2",
              "package.json", "{\"version\": \"0.1.2\"}", 1);
    list_staged_c_host(base);
    write_catalog(base);
    CHECK(world_install(world, NULL, world->bin) == 0);
}

static void a_c_plugin_reaches_its_declared_setting_target_through_its_scope_s_http(host_world *world,
                                                                                   servers *loopback) {
    program run;
    int code = run_action(world, &run, HTTP_PLUGIN, "fetch-declared");
    if (code != 0) {
        fprintf(stderr, "fetch-declared answered %d: %s\n%s\n", code, run.out, run.err);
        check_failures++;
    }
    expect_contains(run.out, "\"" GREETING "\"", "the body the declared server sent");
    char *heads = http_fixture_stop(loopback->declared);
    loopback->declared = NULL;
    expect_contains(heads, "GET /greeting", "the declared server was asked");
    spisor_memory_release(heads);
    program_free(&run);
}

static void a_c_plugin_is_refused_an_origin_its_access_does_not_name_before_anything_is_sent(host_world *world,
                                                                                            servers *loopback) {
    program run;
    int code = run_action(world, &run, HTTP_PLUGIN, "fetch-undeclared");
    char refusal[128];
    snprintf(refusal, sizeof refusal, "refused: " ACCESS_REFUSAL "http://127.0.0.1:%u",
             (unsigned)http_fixture_port(loopback->undeclared));
    if (code == 0) {
        fprintf(stderr, "fetch-undeclared answered 0: %s\n%s\n", run.out, run.err);
        check_failures++;
    }
    expect_contains(run.err, refusal, "the failed action's reason, the http's refusal, printed on standard error");
    if (run.out != NULL && strstr(run.out, "refused") != NULL) {
        fprintf(stderr, "the failure was printed as a result: %s\n", run.out);
        check_failures++;
    }
    char *heads = http_fixture_stop(loopback->undeclared);
    loopback->undeclared = NULL;
    check_text(heads, "", "nothing sent to the undeclared server");
    spisor_memory_release(heads);
    program_free(&run);
}

int main(void) {
    user_path_guard guard;
    guard_user_path(&guard);
    servers loopback = {start_greeting_server(), start_greeting_server()};
    host_world world;
    install_http_world(&world, &loopback);
    a_c_plugin_reaches_its_declared_setting_target_through_its_scope_s_http(&world, &loopback);
    a_c_plugin_is_refused_an_origin_its_access_does_not_name_before_anything_is_sent(&world, &loopback);
    finish_world(&world);
    expect_user_path_unchanged(&guard);
    return check_summary("c_plugin_http_test");
}
