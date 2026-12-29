#include "install_fixture.h"

#include "catalog_hooks.h"
#include "fetch_repeat.h"
#include "hooks.h"
#include "http_fixture.h"
#include "updates.h"

/**
 * @file
 * What one call costs while the server of its files is down: an https source is served by the loopback fixture, and the
 * two plugins it lists lie on a loopback port nobody listens on.
 */

#define SOURCE "https://catalog.test"
#define WAITS_FOR_ONE_FILE (RUNTIME_FETCH_MOST_REQUESTS - 1)
#define PLUGINS "[\"broken-1\", \"broken-2\"]"

static int waits;

static void count_wait(const char *detail, unsigned seconds) {
    (void)detail;
    (void)seconds;
    waits++;
}

static unsigned short closed_port(void) {
    http_fixture *fixture = http_fixture_start(NULL, 0);
    unsigned short port = http_fixture_port(fixture);
    spisor_memory_release(http_fixture_stop(fixture));
    return port;
}

static void add_broken_plugin(cJSON *items, const char *id, unsigned short port) {
    char text[1024];
    snprintf(text, sizeof text,
             "{\"kind\": \"plugin\", \"language\": \"fixture-one\", \"latest\": \"1.0.0\", \"versions\": {\"1.0.0\": "
             "{\"files\": {\"plugin.json\": {\"url\": \"https://127.0.0.1:%u/%s\", \"size\": 2, \"sha256\": "
             "\"0000000000000000000000000000000000000000000000000000000000000000\"}}}}}",
             (unsigned)port, id);
    cJSON_AddItemToObject(items, id, parsed(text));
}

/** An index of two plugins no server gives the files of, freed with cJSON_free. */
static char *broken_index(void) {
    unsigned short port = closed_port();
    cJSON *index = cJSON_CreateObject();
    cJSON_AddNumberToObject(index, "format", RUNTIME_CATALOG_FORMAT);
    cJSON *items = cJSON_AddObjectToObject(index, "items");
    add_broken_plugin(items, "broken-1", port);
    add_broken_plugin(items, "broken-2", port);
    char *text = cJSON_PrintUnformatted(index);
    cJSON_Delete(index);
    return text;
}

static cJSON *both_sources(const install_base *base) {
    cJSON *sources = local_sources(base);
    cJSON_AddItemToArray(sources, parsed("{\"kind\": \"https\", \"url\": \"" SOURCE "/index.json\"}"));
    return sources;
}

static void expect_one_file_waited_for(const cJSON *refused, const char *label) {
    check_text(text_at(cJSON_GetArrayItem(refused, 0), "id"), label, "the first refused");
    CHECK(cJSON_GetArraySize(refused) == 2);
    if (waits != WAITS_FOR_ONE_FILE) {
        fprintf(stderr, "%s: waited %d times\n", label, waits);
        check_failures++;
    }
    waits = 0;
}

static void an_install_tries_a_server_that_is_down_with_one_file_only(const install_base *base) {
    cJSON *argument = parsed("{\"requested\": " PLUGINS "}");
    cJSON_AddItemToObject(argument, "sources", both_sources(base));
    char *extra = cJSON_PrintUnformatted(argument);
    cJSON *report = expect_report(install_with(base, extra, NULL), "install");
    expect_one_file_waited_for(cJSON_GetObjectItemCaseSensitive(report, "unavailable"), "broken-1");
    cJSON_Delete(report);
    cJSON_free(extra);
    cJSON_Delete(argument);
}

static void a_check_tries_a_server_that_is_down_with_one_file_only(const install_base *base) {
    cJSON *settings = cJSON_CreateObject();
    cJSON_AddItemToObject(cJSON_AddObjectToObject(settings, "catalog"), "sources", both_sources(base));
    cJSON *problems = parsed("[{\"id\": \"broken-1\", \"version\": \"1.0.0\"}, {\"id\": \"broken-2\", \"version\": \"1.0.0\"}]");
    runtime_failing_servers servers = {0};
    runtime_updates_check_request request;
    memset(&request, 0, sizeof request);
    request.target.state = base->state;
    request.target.cache = base->cache;
    request.target.host_id = "spisor-host";
    request.target.platform = runtime_platform_key();
    request.now = "2030-01-01T00:00:00.000Z";
    request.settings = settings;
    request.problems = problems;
    request.servers = &servers;
    cJSON *refusal = NULL;
    cJSON *answer = runtime_updates_check(&request, &refusal);
    CHECK(answer != NULL && refusal == NULL);
    expect_one_file_waited_for(cJSON_GetObjectItemCaseSensitive(answer, "refused"), "broken-1@1.0.0");
    cJSON_Delete(answer);
    cJSON_Delete(refusal);
    cJSON_Delete(problems);
    cJSON_Delete(settings);
}

int main(void) {
    install_base base;
    char target[64];
    char *index = broken_index();
    const http_route route = {"/index.json", 200, NULL, index, strlen(index), HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    http_fixture *fixture = http_fixture_start(&route, 1);
    snprintf(target, sizeof target, "http://127.0.0.1:%u", (unsigned)http_fixture_port(fixture));
    runtime_catalog_redirect_requests(SOURCE, target);
    download_allow_plain_http(1);
    runtime_fetch_use_first_pause(10);
    runtime_fetch_tell_waits(count_wait);
    start_install_base(&base, "failing-server", "down");
    list_foundation(&base);
    write_catalog(&base);
    an_install_tries_a_server_that_is_down_with_one_file_only(&base);
    a_check_tries_a_server_that_is_down_with_one_file_only(&base);
    finish_install_base(&base);
    spisor_memory_release(http_fixture_stop(fixture));
    cJSON_free(index);
    return check_summary("failing_server_test");
}
