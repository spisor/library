#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "host_fixture.h"

#include "catalog_hooks.h"
#include "file_times.h"
#include "http_fixture.h"
#include "spisor/json_allocation.h"
#include "hooks.h"

/**
 * @file
 * What goes on while an update check waits: the ticks of `weivel.host`, which begin it and say that the run lives, and a
 * plugin's `config.get` through its scope. The check asks an https catalog source the loopback fixture answers only
 * after STALL_MILLISECONDS, so it waits on I/O as a real one does, or fails, so that the check waits to ask again.
 */

#define STALL_MILLISECONDS 1500
/** Less than the first of the pauses before a source that failed is asked again. */
#define LEAVING_MILLISECONDS 800
#define NOW 1700000000000LL
#define TURN 5000LL
#define SOURCE "https://catalog.test"
#define VIEWER_MANIFEST                                                                                             \
    "{\"id\": \"a\", \"version\": \"1.0.0\", \"language\": \"typescript\", \"entry\": \"index.js\", "                                            \
    "\"config\": {\"name\": \"a\", \"defaults\": {\"theme\": \"dark\"}}}"

/** Ticks at now, which must be OK and over long before the source answers. */
static void ticks_at_once(int64_t now) {
    const weivel_standard_host *host = host_definition();
    weivel_standard_host_next next = WEIVEL_INIT(weivel_standard_host_next);
    double began = runtime_now_milliseconds();
    CHECK(host->tick(host->context, now, &next, NULL) == WEIVEL_STATUS_OK);
    CHECK(runtime_now_milliseconds() - began < STALL_MILLISECONDS / 4);
    host->release_next(host->context, &next);
}

static int reads_theme(const weivel_standard_config *config) {
    weivel_standard_setting_answer answer = WEIVEL_INIT(weivel_standard_setting_answer);
    int read = config->get(config->context, "theme", &answer, NULL) == WEIVEL_STATUS_OK &&
               answer.value.kind == WEIVEL_STANDARD_SETTING_TEXT && strcmp(answer.value.text, "dark") == 0;
    config->release_answer(config->context, &answer);
    return read;
}

/**
 * The loader's settings reading the local catalog, which lists `a`'s language as an install leaves it, then the https
 * source, which the fixture serves after its stall.
 */
static void read_the_stalled_source(void) {
    char *text;
    cJSON *settings = settings_with("{\"plugins\": {\"a\": {\"enabled\": true}}}");
    cJSON *source = cJSON_CreateObject();
    cJSON_AddStringToObject(source, "kind", "https");
    cJSON_AddStringToObject(source, "url", SOURCE "/index.json");
    cJSON_AddItemToArray(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(settings, "catalog"), "sources"), source);
    text = cJSON_PrintUnformatted(settings);
    write_in(application_home, "config/settings.json", text);
    cJSON_free(text);
    cJSON_Delete(settings);
}

static char *index_text(void) {
    char *path = index_path();
    size_t length = 0;
    char *text = (char *)spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    spisor_memory_release(path);
    return text;
}

static void started_with_its_plugin(const started_run *run) {
    const weivel_standard_host *host = host_definition();
    weivel_standard_host_outcome outcome = {run->plan.plugins[0].manifest, WEIVEL_STANDARD_HOST_ACTIVATED, NULL};
    CHECK(host->started(host->context, &outcome, 1, NULL) == WEIVEL_STATUS_OK);
}

/**
 * Ticks, which begins the check, and again a turn later, and reads the config until two thirds of the stall are over:
 * no tick and no read waits for the check, which waits all the while.
 */
static void ticks_and_reads_beside_the_check(const weivel_standard_config *config) {
    long reads = 0;
    long failed_reads = 0;
    double slowest = 0;
    double began = runtime_now_milliseconds();
    ticks_at_once(NOW);
    while (runtime_now_milliseconds() - began <= 2 * STALL_MILLISECONDS / 3) {
        double read_began = runtime_now_milliseconds();
        int read = reads_theme(config);
        double took = runtime_now_milliseconds() - read_began;
        slowest = took > slowest ? took : slowest;
        reads += read;
        failed_reads += !read;
    }
    ticks_at_once(NOW + TURN);
    printf("%ld reads of config.get beside a check, the slowest %.0f ms, %ld failed\n", reads, slowest, failed_reads);
    CHECK(reads > 0 && failed_reads == 0 && slowest < STALL_MILLISECONDS / 4);
}

/** A run whose check asks the source as answer answers it, but for its path and its body, and which then leaves. */
static void run_beside_a_check(const char *label, http_route route, int is_body_served) {
    const char *arguments[2] = {LAYER_LANGUAGE, LOADER};
    const weivel_standard_scopes *scopes = runtime_standard_scope_definition_of();
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    char target[64];
    char *body;
    char *seen;
    started_run run;
    http_fixture *fixture;
    start_held_host_world(label);
    install_plugin("a", VIEWER_MANIFEST);
    read_the_stalled_source();
    body = index_text();
    route.body = is_body_served ? body : "";
    route.body_length = strlen(route.body);
    fixture = http_fixture_start(&route, 1);
    snprintf(target, sizeof target, "http://127.0.0.1:%u", (unsigned)http_fixture_port(fixture));
    runtime_catalog_redirect_requests(SOURCE, target);
    download_allow_plain_http(1);
    run = start_with(arguments, 2);
    CHECK(run.status == WEIVEL_STATUS_OK && run.plan.plugin_count == 1);
    if (run.status == WEIVEL_STATUS_OK && run.plan.plugin_count == 1) {
        started_with_its_plugin(&run);
        CHECK(scopes->open(scopes->context, run.plan.plugins[0].manifest, &scope, NULL) == WEIVEL_STATUS_OK);
    }
    if (scope.config != NULL) {
        ticks_and_reads_beside_the_check(scope.config);
        scopes->release_scope(scopes->context, &scope);
    }
    release_run(&run);
    if (run.status == WEIVEL_STATUS_OK) {
        double leaving = runtime_now_milliseconds();
        stop_expecting(0, "a serve run whose check waited");
        CHECK(runtime_now_milliseconds() - leaving < LEAVING_MILLISECONDS);
    }
    seen = http_fixture_stop(fixture);
    CHECK(seen != NULL && strstr(seen, "GET /index.json") != NULL);
    spisor_memory_release(seen);
    runtime_catalog_redirect_requests(NULL, NULL);
    download_allow_plain_http(0);
    spisor_memory_release(body);
    finish_base();
}

static void a_check_that_waits_holds_nothing_up(void) {
    const http_route stalled = {"/index.json", 200, NULL, NULL, 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, STALL_MILLISECONDS, 0};
    run_beside_a_check("tick-threads", stalled, 1);
}

static void a_run_leaves_while_its_check_waits_to_ask_a_failing_server_again(void) {
    const http_route failing = {"/index.json", 503, NULL, NULL, 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    run_beside_a_check("tick-failing", failing, 0);
}

int main(void) {
    spisor_json_use_library_allocator();
    a_run_leaves_while_its_check_waits_to_ask_a_failing_server_again();
    a_check_that_waits_holds_nothing_up();
    return check_summary("host_tick_threads_test");
}
