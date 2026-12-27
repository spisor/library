#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#include <signal.h>
#endif

#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <math.h>

#include "directory_listing.h"
#include "held_port.h"

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif

#include "atomic.h"
#include "json_of.h"
#include "host_fixture.h"
#include "standard_input.h"
#include "stop_signals.h"
#include "config.h"
#include "front_door_models.h"
#include "host_run_hooks.h"
#include "loopback_port.h"
#include "scope_host.h"
#include "session_entry.h"
#include "session_list.h"
#include "session_windows.h"
#include "session_teller.h"
#include "thread.h"

#include "child_process.h"
#include "links.h"
#include "thread.h"

#include "spisor/json_allocation.h"

/**
 * @file
 * Calls `weivel.host`'s started, tick, finished and stop as the host program does, after a start over a registered
 * loader, and requires the ready record a SERVE run publishes, the timers a tick acts on, the run its holders end, the
 * exit code each way a run ends answers, and the refusal of every call out of its order.
 */

#define NOW 1700000000000LL
#define TURN 5000LL
#define CHECK_INTERVAL 3600000LL
#define FAILURES_BEFORE_EXIT 6
/** What a run that ends is given to leave where a test waits for it. */
#define LEAVING 1000.0
#define ENDED_ALLOWANCE 10000

static const char *const serve_arguments[2] = {LAYER_LANGUAGE, LOADER};
static const char *const in_process_arguments[3] = {LAYER_LANGUAGE, LOADER, "in-process"};
static const char *const action_arguments[6] = {LAYER_LANGUAGE, LOADER, "action", "a", "greet", "{}"};

typedef struct tick_answer {
    weivel_status status;
    weivel_standard_host_next next;
    weivel_standard_service_refusal refusal;
} tick_answer;

/** Starts the run the arguments name, requiring an OK start with one plugin. */
static started_run start_one(const char *const *arguments, size_t count) {
    started_run run = start_with(arguments, count);
    CHECK(run.status == WEIVEL_STATUS_OK && run.plan.plugin_count == 1);
    return run;
}

static weivel_standard_host_outcome outcome_of(const started_run *run, uint32_t plugin_state, const char *detail) {
    const char *manifest = run->plan.plugin_count == 1 ? run->plan.plugins[0].manifest : "";
    weivel_standard_host_outcome outcome = {manifest, plugin_state, detail};
    return outcome;
}

static weivel_status tell_started(const weivel_standard_host_outcome *outcomes, size_t count,
                                  weivel_standard_service_refusal *refusal) {
    const weivel_standard_host *host = host_definition();
    if (refusal != NULL) {
        memset(refusal, 0, sizeof *refusal);
        refusal->size = sizeof *refusal;
    }
    return host->started(host->context, outcomes, count, refusal);
}

static void release_refusal(weivel_standard_service_refusal *refusal) {
    const weivel_standard_host *host = host_definition();
    host->release_refusal(host->context, refusal);
}

static tick_answer tick_at(int64_t now) {
    const weivel_standard_host *host = host_definition();
    tick_answer answer;
    memset(&answer, 0, sizeof answer);
    answer.next.size = sizeof answer.next;
    answer.refusal.size = sizeof answer.refusal;
    answer.status = host->tick(host->context, now, &answer.next, &answer.refusal);
    return answer;
}

static void release_tick(tick_answer *answer) {
    const weivel_standard_host *host = host_definition();
    host->release_next(host->context, &answer->next);
    host->release_refusal(host->context, &answer->refusal);
}

static void expect_detail(const weivel_standard_service_refusal *refusal, const char *part, const char *label) {
    if (refusal->detail == NULL || strstr(refusal->detail, part) == NULL) {
        fprintf(stderr, "%s: expected a refusal naming \"%s\", got \"%s\"\n", label, part,
                refusal->detail == NULL ? "(none)" : refusal->detail);
        check_failures++;
    }
}

/** Ticks at `now`, requiring OK with the next tick at `next`. */
static void expect_tick(int64_t now, int64_t next, const char *label) {
    tick_answer answer = tick_at(now);
    if (answer.status != WEIVEL_STATUS_OK || answer.next.has_next != 1 || answer.next.next != next) {
        fprintf(stderr, "%s: expected OK with the next tick at %lld, got %d with %u at %lld (%s)\n", label,
                (long long)next, (int)answer.status, (unsigned)answer.next.has_next, (long long)answer.next.next,
                answer.refusal.detail == NULL ? "no refusal" : answer.refusal.detail);
        check_failures++;
    }
    release_tick(&answer);
}

static void expect_tick_refused(int64_t now, const char *part, const char *label) {
    tick_answer answer = tick_at(now);
    if (answer.status != WEIVEL_STATUS_REFUSED || answer.next.has_next != 0) {
        fprintf(stderr, "%s: expected a refused tick, got %d\n", label, (int)answer.status);
        check_failures++;
    }
    expect_detail(&answer.refusal, part, label);
    release_tick(&answer);
}

/** The ready record the last run of identity published, parsed, or NULL when there is none. */
static cJSON *ready_record_of(const char *identity) {
    char *problem = NULL;
    char *path = runtime_holders_path(state, identity, ".ready.json", &problem);
    size_t length = 0;
    char *text = (char *)spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    cJSON *record = text == NULL ? NULL : json_of((const uint8_t *)text, length);
    spisor_memory_release(text);
    spisor_memory_release(path);
    spisor_memory_release(problem);
    return record;
}

/** The ready record the loader's last run published, parsed, or NULL when there is none. */
static cJSON *ready_record(void) {
    return ready_record_of(LOADER);
}

/** When the loader's holders record says its host was last alive, which a prune stamps with the tick's now. */
static double holders_alive_at(void) {
    char *path = processes_file(".json");
    runtime_holders_record record = runtime_no_holders();
    double alive_at;
    CHECK(runtime_read_holders(path, &record) == 1);
    alive_at = record.alive_at;
    runtime_free_holders(&record);
    spisor_memory_release(path);
    return alive_at;
}

/** When the loader's one run record says its run was last alive, which a tick's turn stamps with its now. */
static double run_record_alive_at(void) {
    spisor_directory_listing listing = {NULL, 0};
    char *directory = runtime_joined(state, "bundles/runs/" LOADER);
    char *path = NULL;
    char *text = NULL;
    cJSON *record = NULL;
    double alive_at = -1;
    size_t length = 0;
    CHECK(spisor_list_directory(directory, &listing) == SPISOR_OK && listing.count == 1);
    path = listing.count == 1 ? runtime_joined(directory, listing.entries[0].name) : NULL;
    text = path == NULL ? NULL
                        : (char *)spisor_read_file_reporting(path, &length,
                                                             &(spisor_read_outcome){SPISOR_READ_FAILED});
    record = text == NULL ? NULL : json_of((const uint8_t *)text, length);
    if (cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(record, "aliveAt"))) {
        alive_at = cJSON_GetObjectItemCaseSensitive(record, "aliveAt")->valuedouble;
    }
    cJSON_Delete(record);
    spisor_memory_release(text);
    spisor_memory_release(path);
    spisor_memory_release(directory);
    spisor_free_directory_listing(&listing);
    return alive_at;
}

/** A SERVE run told its one plugin was activated, with this process holding the loader. */
static started_run serving(const char *label) {
    weivel_standard_host_outcome outcome;
    started_run run;
    start_held_host_world(label);
    run = start_one(serve_arguments, 2);
    outcome = outcome_of(&run, WEIVEL_STANDARD_HOST_ACTIVATED, NULL);
    CHECK(tell_started(&outcome, 1, NULL) == WEIVEL_STATUS_OK);
    return run;
}

static void a_serve_run_started_publishes_that_it_is_ready(void) {
    started_run run = serving("ready");
    cJSON *record = ready_record();
    expect_json(cJSON_GetObjectItemCaseSensitive(record, "environment"), "{}", "the ready record's environment");
    CHECK(cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(record, "pid")) == (double)current_process_id());
    CHECK(cJSON_GetObjectItemCaseSensitive(record, "refused") == NULL);
    cJSON_Delete(record);
    release_run(&run);
    stop_expecting(0, "a ready serve run");
    finish_base();
}

#define PROXY_STANDARD                                                                                           \
    "{\"plugins\": [\"a\"], \"application\": {\"proxy\": {\"baseUrlVariable\": \"ANTHROPIC_BASE_URL\", "        \
    "\"placeholder\": {\"variable\": \"ANTHROPIC_AUTH_TOKEN\", \"authorizationPrefix\": \"Bearer \"}}}}"
#define LISTENING_MANIFEST                                                                                        \
    "{\"id\": \"a\", \"version\": \"1.0.0\", \"language\": \"typescript\", \"entry\": \"index.js\", "                                         \
    "\"config\": {\"name\": \"a\", \"defaults\": {\"proxy\": {\"port\": 34567, "                                     \
    "\"placeholderAuthorization\": \"Bearer sk-ant-loader-proxy\"}}}, "                                       \
    "\"frontDoor\": {\"placeholderAuthorization\": \"setting:proxy.placeholderAuthorization\"}, "             \
    "\"access\": [{\"kind\": \"network\", \"target\": \"example.com\", \"mode\": \"connect\"}, "                \
    "{\"kind\": \"port\", \"target\": \"setting:proxy.port\", \"mode\": \"listen\"}]}"

/** The loader's standard at the version its registration names, as install leaves it in the cache. */
static void write_loader_standard(const char *standard) {
    write_in(cache, "bundles/" LOADER "/1.0.0/host.json", standard);
}

#define NAMED_PORT "43123"

/**
 * text with a port free on this machine in the place of NAMED_PORT, the same in every call and as long, in one of two
 * buffers in turn.
 */
static const char *ported(const char *text) {
    static char buffers[2][4096];
    static char port[8];
    static size_t turn;
    char *buffer = buffers[turn++ % 2];
    if (port[0] == 0) {
        snprintf(port, sizeof port, "%d", runtime_free_port_after(20000 + (int)current_process_id() % 20000));
    }
    CHECK(strlen(port) == strlen(NAMED_PORT));
    snprintf(buffer, sizeof buffers[0], "%s", text);
    for (char *at = strstr(buffer, NAMED_PORT); at != NULL; at = strstr(at, NAMED_PORT)) {
        memcpy(at, port, strlen(port));
        at += strlen(port);
    }
    return buffer;
}

/**
 * Writes the user's settings of `a` as its host keeps them: the access settings in its portable access store, the rest
 * in its portable settings file. Each file reads only its own part, so both take the whole text.
 */
static void write_user_settings(const char *settings) {
    write_in(portable, "plugins/a/config.json", ported(settings));
    write_in(portable, "access/a.json", ported(settings));
}

/**
 * A SERVE run of a loader with `standard`, `a` installed with `manifest` and its portable settings `settings`, told
 * `a` activated.
 */
static started_run serving_with_standard(const char *label, const char *manifest, const char *settings,
                                         const char *standard) {
    weivel_standard_host_outcome outcome;
    started_run run;
    start_held_host_world(label);
    install_plugin("a", ported(manifest));
    write_loader_standard(standard);
    write_user_settings(settings);
    run = start_one(serve_arguments, 2);
    outcome = outcome_of(&run, WEIVEL_STANDARD_HOST_ACTIVATED, NULL);
    CHECK(tell_started(&outcome, 1, NULL) == WEIVEL_STATUS_OK);
    return run;
}

/** A SERVE run of a loader whose standard requires `a` as its front door, as serving_with_standard runs it. */
static started_run serving_front_door_set(const char *label, const char *manifest, const char *settings) {
    return serving_with_standard(label, manifest, settings, PROXY_STANDARD);
}

/** serving_front_door_set with the user's port 43123 over the manifest's default. */
static started_run serving_front_door(const char *label, const char *manifest) {
    return serving_front_door_set(label, manifest, "{\"proxy\": {\"port\": 43123}}");
}

static void expect_front_door_environment(const char *manifest, const char *label) {
    started_run run = serving_front_door(label, manifest);
    cJSON *record = ready_record();
    expect_json(cJSON_GetObjectItemCaseSensitive(record, "environment"),
                ported("{\"ANTHROPIC_BASE_URL\": \"http://127.0.0.1:43123\", "
                       "\"ANTHROPIC_AUTH_TOKEN\": \"sk-ant-loader-proxy\"}"),
                label);
    CHECK(cJSON_GetObjectItemCaseSensitive(record, "refused") == NULL);
    cJSON_Delete(record);
    release_run(&run);
    stop_expecting(0, label);
    finish_base();
}

/**
 * The front door listens on the port its manifest declares by the setting `proxy.port`, which the user set to 43123
 * over its default, so the application is handed that address and the token its placeholder setting holds after the
 * standard's prefix; a port declared as a number is handed as it stands.
 */
static void a_front_door_serve_run_publishes_its_applications_variables(void) {
    expect_front_door_environment(LISTENING_MANIFEST, "a front door listening on its setting");
    expect_front_door_environment(
        "{\"id\": \"a\", \"version\": \"1.0.0\", \"language\": \"typescript\", \"entry\": \"index.js\", "
        "\"config\": {\"name\": \"a\", \"defaults\": {\"token\": \"Bearer sk-ant-loader-proxy\"}}, "
        "\"frontDoor\": {\"placeholderAuthorization\": \"setting:token\"}, "
        "\"access\": [{\"kind\": \"port\", \"target\": 43123, \"mode\": \"listen\"}]}",
        "a front door listening on a declared number");
}

static void expect_front_door_refused(started_run run, const char *refused_part, const char *fix, const char *label) {
    cJSON *record = ready_record();
    const char *refused = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(record, "refused"));
    CHECK(cJSON_GetObjectItemCaseSensitive(record, "environment") == NULL);
    if (refused == NULL || strstr(refused, refused_part) == NULL) {
        fprintf(stderr, "%s: expected a refusal holding \"%s\", got \"%s\"\n", label, refused_part,
                refused == NULL ? "(null)" : refused);
        check_failures++;
    }
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(record, "fix")), fix, label);
    cJSON_Delete(record);
    release_run(&run);
    stop_expecting(0, label);
    finish_base();
}

/** A listener of the test's own on a port the system picks, as the program of another user of the port has one. */
static int taken_port(held_port *listener) {
    int port = runtime_free_port_after(20000);
    CHECK(port > 20000 && runtime_is_port_free(port));
    *listener = hold_port(port);
    CHECK(!runtime_is_port_free(port));
    return port;
}

/**
 * A port another program holds is no reason not to start: the front door gets the next free one, written where the
 * application's own settings are, its application is handed that address, and the user is told once.
 */
static void a_front_door_whose_port_is_taken_gets_a_free_one(void) {
    char settings[64];
    char address[64];
    held_port listener;
    int port = taken_port(&listener);
    snprintf(settings, sizeof settings, "{\"proxy\": {\"port\": %d}}", port);
    started_run run = serving_front_door_set("front-door-port-taken", LISTENING_MANIFEST, settings);
    cJSON *record = ready_record();
    const char *base_url = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(
        cJSON_GetObjectItemCaseSensitive(record, "environment"), "ANTHROPIC_BASE_URL"));
    const char *told = cJSON_GetStringValue(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(record, "warnings"), 0));
    snprintf(address, sizeof address, "http://127.0.0.1:%d", port);
    CHECK(base_url != NULL && strcmp(base_url, address) != 0);
    CHECK(base_url != NULL && atoi(base_url + strlen("http://127.0.0.1:")) > port);
    CHECK(told != NULL && strstr(told, "another program uses port ") != NULL);
    cJSON_Delete(record);
    release_run(&run);
    stop_expecting(0, "a front door whose port is taken");
    finish_base();
    release_port(listener);
}

static void let_the_port_go_soon(void *listener) {
    runtime_pause_milliseconds(500);
    release_port(*(held_port *)listener);
}

/** A front door before it that was ended lets its port go only once its process is gone. */
static void a_front_door_waits_for_a_port_that_is_being_let_go(void) {
    char settings[64];
    char address[64];
    held_port listener;
    runtime_thread letting_go;
    int port = taken_port(&listener);
    snprintf(settings, sizeof settings, "{\"proxy\": {\"port\": %d}}", port);
    CHECK(runtime_thread_start(&letting_go, let_the_port_go_soon, &listener));
    started_run run = serving_front_door_set("front-door-port-let-go", LISTENING_MANIFEST, settings);
    runtime_thread_join(&letting_go);
    cJSON *record = ready_record();
    const char *base_url = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(
        cJSON_GetObjectItemCaseSensitive(record, "environment"), "ANTHROPIC_BASE_URL"));
    snprintf(address, sizeof address, "http://127.0.0.1:%d", port);
    check_text(base_url, address, "the address of a front door whose port was being let go");
    CHECK(cJSON_GetObjectItemCaseSensitive(record, "warnings") == NULL);
    cJSON_Delete(record);
    release_run(&run);
    stop_expecting(0, "a front door whose port was being let go");
    finish_base();
}

/**
 * A front door that declares no fixed port it listens on, or whose setting holds no port, cannot be handed to the
 * application, so the launch is refused rather than told an empty environment.
 */
static void a_front_door_with_no_port_to_hand_publishes_a_refusal(void) {
    expect_front_door_refused(serving_front_door("front-door-without-port", PLUGIN_MANIFEST),
                              "a, the front door of " LOADER ", declares no fixed port it listens on",
                              "install a version of a that declares the port it listens on as port access with "
                              "mode listen",
                              "a front door declaring no port");
    expect_front_door_refused(
        serving_front_door("front-door-on-any-port",
                           "{\"id\": \"a\", \"version\": \"1.0.0\", \"language\": \"typescript\", \"entry\": \"index.js\", "
                           "\"access\": [{\"kind\": \"port\", \"target\": \"any\", \"mode\": \"listen\"}]}"),
        "a, the front door of " LOADER ", declares no fixed port it listens on",
        "install a version of a that declares the port it listens on as port access with mode listen",
        "a front door listening on a port the system picks");
    expect_front_door_refused(serving_front_door_set("front-door-port-setting-no-port", LISTENING_MANIFEST,
                                                     "{\"proxy\": {\"port\": \"high\"}}"),
                              "a, the front door of " LOADER ", listens on the port its setting proxy.port holds, "
                              "which is no port from 1 to 65535",
                              "set proxy.port of a to a port from 1 to 65535",
                              "a front door whose setting holds no port");
}

#define PORT_SETTING "{\"proxy\": {\"port\": 43123}}"
#define TOKEN_FIX_END ", with no space at either end and no control character"

/** A standard whose proxy lacks a member the environment needs names it, rather than answering out of memory. */
static void a_proxy_the_standard_cannot_describe_publishes_a_refusal_naming_the_member(void) {
    const char *standards[3] = {
        "{\"plugins\": [\"a\"], \"application\": {\"proxy\": {\"placeholder\": {\"variable\": \"TOKEN\", "
        "\"authorizationPrefix\": \"Bearer \"}}}}",
        "{\"plugins\": [\"a\"], \"application\": {\"proxy\": {\"baseUrlVariable\": \"WHERE\", "
        "\"placeholder\": {\"authorizationPrefix\": \"Bearer \"}}}}",
        "{\"plugins\": [\"a\"], \"application\": {\"proxy\": {\"baseUrlVariable\": \"WHERE\", "
        "\"placeholder\": {\"variable\": \"TOKEN\", \"authorizationPrefix\": 7}}}}"};
    const char *members[3] = {"application.proxy.baseUrlVariable", "application.proxy.placeholder.variable",
                              "application.proxy.placeholder.authorizationPrefix"};
    for (size_t index = 0; index < 3; index++) {
        char expected[256];
        snprintf(expected, sizeof expected, "the standard of " LOADER " declares a proxy whose %s is not text",
                 members[index]);
        expect_front_door_refused(serving_with_standard(members[index], LISTENING_MANIFEST, PORT_SETTING,
                                                        standards[index]),
                                  expected, "run spisor-host update", members[index]);
    }
}

/** A SERVE start of a loader whose required front door is listed but not installed is refused by the start itself. */
static void a_serve_start_whose_required_front_door_is_not_installed_is_refused(void) {
    started_run run;
    start_held_host_world("front-door-not-installed");
    install_plugin("a", LISTENING_MANIFEST);
    list_plugin_in("z", LAYER_LANGUAGE);
    write_loader_standard("{\"plugins\": [\"z\"], \"application\": {\"proxy\": {\"baseUrlVariable\": \"WHERE\", "
                          "\"placeholder\": {\"variable\": \"TOKEN\", \"authorizationPrefix\": \"Bearer \"}}}}");
    write_in(portable, "access/a.json", ported(PORT_SETTING));
    run = start_with(serve_arguments, 2);
    CHECK(run.status == WEIVEL_STATUS_REFUSED);
    expect_detail(&run.refusal, "the plugin z that " LOADER " requires is not installed",
                  "a front door that is not installed");
    cJSON *record = ready_record();
    const char *refused = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(record, "refused"));
    CHECK(refused != NULL && strstr(refused, "the plugin z that " LOADER " requires is not installed") != NULL);
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(record, "fix")),
               "run spisor-host update", "the published fix");
    CHECK(cJSON_GetObjectItemCaseSensitive(record, "environment") == NULL);
    cJSON_Delete(record);
    release_run(&run);
    finish_base();
}

/** A standard requiring no plugin leaves no address to hand. */
static void a_proxy_with_no_front_door_to_read_publishes_a_refusal(void) {
    expect_front_door_refused(
        serving_with_standard("standard-requiring-no-plugin", LISTENING_MANIFEST, PORT_SETTING,
                              "{\"application\": {\"proxy\": {\"baseUrlVariable\": \"WHERE\", "
                              "\"placeholder\": {\"variable\": \"TOKEN\", \"authorizationPrefix\": \"Bearer \"}}}}"),
        LOADER "'s standard declares a proxy but requires no plugin to serve it",
        "run spisor-host update", "a standard requiring no plugin");
}

/** A setting the front door declares but neither its defaults nor any layer set is named as not set. */
static void a_front_door_port_setting_that_is_not_set_publishes_a_refusal(void) {
    expect_front_door_refused(
        serving_front_door_set("front-door-port-not-set",
                               "{\"id\": \"a\", \"version\": \"1.0.0\", \"language\": \"typescript\", \"entry\": \"index.js\", "
                               "\"access\": [{\"kind\": \"port\", \"target\": \"setting:proxy.port\", "
                               "\"mode\": \"listen\"}]}",
                               "{}"),
        "a, the front door of " LOADER ", listens on the port its setting proxy.port, which is not set",
        "set proxy.port of a to a port from 1 to 65535", "a front door whose setting is not set");
}

/** A manifest that turned unreadable after the plugin activated is named as unreadable, not as declaring no port. */
static void a_front_door_whose_manifest_cannot_be_read_publishes_a_refusal(void) {
    weivel_standard_host_outcome outcome;
    started_run run;
    start_held_host_world("front-door-unreadable-manifest");
    install_plugin("a", LISTENING_MANIFEST);
    write_loader_standard(PROXY_STANDARD);
    run = start_one(serve_arguments, 2);
    outcome = outcome_of(&run, WEIVEL_STANDARD_HOST_ACTIVATED, NULL);
    write_file(outcome.manifest, "{");
    CHECK(tell_started(&outcome, 1, NULL) == WEIVEL_STATUS_OK);
    expect_front_door_refused(run, "a, the front door of " LOADER ", has a manifest at ",
                              "run spisor-host update",
                              "a front door whose manifest cannot be read");
}

/** The front door hands the standard its start read, so a standard rewritten while its plugins activate changes nothing. */
static void a_front_door_hands_the_standard_its_start_read(void) {
    weivel_standard_host_outcome outcome;
    started_run run;
    cJSON *record;
    start_held_host_world("front-door-standard-read-once");
    install_plugin("a", LISTENING_MANIFEST);
    write_loader_standard(PROXY_STANDARD);
    write_in(portable, "access/a.json", ported(PORT_SETTING));
    run = start_one(serve_arguments, 2);
    write_loader_standard("{");
    outcome = outcome_of(&run, WEIVEL_STANDARD_HOST_ACTIVATED, NULL);
    CHECK(tell_started(&outcome, 1, NULL) == WEIVEL_STATUS_OK);
    record = ready_record();
    expect_json(cJSON_GetObjectItemCaseSensitive(record, "environment"),
                ported("{\"ANTHROPIC_BASE_URL\": \"http://127.0.0.1:43123\", "
                       "\"ANTHROPIC_AUTH_TOKEN\": \"sk-ant-loader-proxy\"}"),
                "the standard the start read");
    cJSON_Delete(record);
    release_run(&run);
    stop_expecting(0, "a standard rewritten after the start");
    finish_base();
}

/** The version in use is the only one a start runs, so a damaged one is refused before anything starts. */
static void a_front_door_whose_version_in_use_is_damaged_refuses_the_start(void) {
    started_run run;
    start_held_host_world("front-door-version-damaged");
    install_plugin("a", LISTENING_MANIFEST);
    write_in(cache, "bundles/a/1.0.0/index.js", "damaged beyond its recorded size");
    write_loader_standard(PROXY_STANDARD);
    write_in(portable, "access/a.json", ported(PORT_SETTING));
    run = start_with(serve_arguments, 2);
    CHECK(run.status == WEIVEL_STATUS_REFUSED);
    expect_detail(&run.refusal, "the plugin a that " LOADER " requires is not installed",
                  "a front door whose version in use is damaged");
    release_run(&run);
    finish_base();
}

/**
 * The port is the one the user set in the portable access store; the 34000 the plugin wrote into its own settings file
 * in the home, which would win were it read, is not.
 */
static void a_front_door_port_is_never_one_its_plugin_wrote(void) {
    weivel_standard_host_outcome outcome;
    started_run run;
    cJSON *record;
    start_held_host_world("front-door-home-port");
    install_plugin("a", LISTENING_MANIFEST);
    write_loader_standard(PROXY_STANDARD);
    write_in(portable, "access/a.json", ported(PORT_SETTING));
    write_in(application_home, "config/a.json", "{\"proxy\": {\"port\": 34000}}");
    run = start_one(serve_arguments, 2);
    outcome = outcome_of(&run, WEIVEL_STANDARD_HOST_ACTIVATED, NULL);
    CHECK(tell_started(&outcome, 1, NULL) == WEIVEL_STATUS_OK);
    record = ready_record();
    expect_json(cJSON_GetObjectItemCaseSensitive(record, "environment"),
                ported("{\"ANTHROPIC_BASE_URL\": \"http://127.0.0.1:43123\", "
                       "\"ANTHROPIC_AUTH_TOKEN\": \"sk-ant-loader-proxy\"}"),
                "a port the home sets over the portable one");
    cJSON_Delete(record);
    release_run(&run);
    stop_expecting(0, "a port the home sets");
    finish_base();
}

/** The ready record's environment of a front door run whose settings and standard are as given. */
static void expect_placeholder_handed(const char *settings, const char *standard, const char *expected,
                                      const char *label) {
    started_run run = serving_with_standard(label, LISTENING_MANIFEST, settings, standard);
    cJSON *record = ready_record();
    expect_json(cJSON_GetObjectItemCaseSensitive(record, "environment"), ported(expected), label);
    cJSON_Delete(record);
    release_run(&run);
    stop_expecting(0, label);
    finish_base();
}

/**
 * The placeholder has one owner, the front door's own setting: a user who changes what the front door accepts changes
 * what its application is handed, and the standard only says what the application writes before the token (S-126).
 */
static void a_front_door_placeholder_the_user_changes_is_the_one_its_application_is_handed(void) {
    expect_placeholder_handed("{\"proxy\": {\"port\": 43123, \"placeholderAuthorization\": \"Bearer sk-ant-changed\"}}",
                              PROXY_STANDARD,
                              "{\"ANTHROPIC_BASE_URL\": \"http://127.0.0.1:43123\", "
                              "\"ANTHROPIC_AUTH_TOKEN\": \"sk-ant-changed\"}",
                              "a placeholder the user changed");
    expect_placeholder_handed(PORT_SETTING,
                              "{\"plugins\": [\"a\"], \"application\": {\"proxy\": {\"baseUrlVariable\": \"WHERE\", "
                              "\"placeholder\": {\"variable\": \"TOKEN\", \"authorizationPrefix\": \"\"}}}}",
                              "{\"WHERE\": \"http://127.0.0.1:43123\", \"TOKEN\": \"Bearer sk-ant-loader-proxy\"}",
                              "an application that writes the token as the whole authorization");
}

/** A front door naming no placeholder setting, or one holding no token after the prefix, is refused, never handed. */
static void a_front_door_with_no_placeholder_to_hand_publishes_a_refusal(void) {
    expect_front_door_refused(
        serving_front_door("front-door-without-placeholder",
                           "{\"id\": \"a\", \"version\": \"1.0.0\", \"language\": \"typescript\", \"entry\": \"index.js\", "
                           "\"access\": [{\"kind\": \"port\", \"target\": 43123, \"mode\": \"listen\"}]}"),
        "a, the front door of " LOADER ", declares no setting holding its placeholder authorization",
        "install a version of a that declares the setting holding its placeholder authorization as "
        "frontDoor.placeholderAuthorization, setting:<key>",
        "a front door declaring no placeholder");
    expect_front_door_refused(
        serving_front_door_set("front-door-placeholder-without-prefix", LISTENING_MANIFEST,
                               "{\"proxy\": {\"port\": 43123, \"placeholderAuthorization\": \"sk-ant-bare\"}}"),
        "a, the front door of " LOADER ", takes its placeholder authorization from its setting "
        "proxy.placeholderAuthorization, which holds no token after the prefix its application writes, \"Bearer \"",
        "set proxy.placeholderAuthorization of a to \"Bearer \" followed by the placeholder token" TOKEN_FIX_END,
        "a placeholder without the application's prefix");
    expect_front_door_refused(
        serving_front_door_set("front-door-placeholder-only-prefix", LISTENING_MANIFEST,
                               "{\"proxy\": {\"port\": 43123, \"placeholderAuthorization\": \"Bearer \"}}"),
        "which holds no token after the prefix its application writes",
        "set proxy.placeholderAuthorization of a to \"Bearer \" followed by the placeholder token" TOKEN_FIX_END,
        "a placeholder holding the prefix alone");
    expect_front_door_refused(
        serving_front_door_set("front-door-placeholder-not-set",
                               "{\"id\": \"a\", \"version\": \"1.0.0\", \"language\": \"typescript\", \"entry\": \"index.js\", "
                               "\"frontDoor\": {\"placeholderAuthorization\": \"setting:token\"}, "
                               "\"access\": [{\"kind\": \"port\", \"target\": 43123, \"mode\": \"listen\"}]}",
                               "{}"),
        "a, the front door of " LOADER ", takes its placeholder authorization from its setting token, which is not set",
        "set token of a to \"Bearer \" followed by the placeholder token" TOKEN_FIX_END,
        "a placeholder setting that is not set");
}

/**
 * A token the proxy could not match exactly, one a header would trim or one whose line break would start a header of
 * its own, is refused like a missing token rather than handed to the application.
 */
static void a_front_door_placeholder_no_header_can_carry_whole_publishes_a_refusal(void) {
    const char *settings[4] = {
        "{\"proxy\": {\"port\": 43123, \"placeholderAuthorization\": \"Bearer tok \\r\\nX-Injected: 1\"}}",
        "{\"proxy\": {\"port\": 43123, \"placeholderAuthorization\": \"Bearer tok \"}}",
        "{\"proxy\": {\"port\": 43123, \"placeholderAuthorization\": \"Bearer \\ttok\"}}",
        "{\"proxy\": {\"port\": 43123, \"placeholderAuthorization\": \"Bearer to\\u0001k\"}}"};
    const char *labels[4] = {"placeholder-carrying-a-header", "placeholder-with-a-trailing-space",
                             "placeholder-with-a-leading-tab", "placeholder-with-a-control-character"};
    for (size_t index = 0; index < 4; index++) {
        expect_front_door_refused(
            serving_front_door_set(labels[index], LISTENING_MANIFEST, settings[index]),
            "which holds no token after the prefix its application writes, \"Bearer \", or one with a space at either "
            "end or a control character",
            "set proxy.placeholderAuthorization of a to \"Bearer \" followed by the placeholder token" TOKEN_FIX_END,
            labels[index]);
    }
}

#define GUARDED_MANIFEST                                                                                          \
    "{\"id\": \"a\", \"version\": \"1.0.0\", \"language\": \"typescript\", \"entry\": \"index.js\", "                       \
    "\"config\": {\"name\": \"a\", \"defaults\": {\"token\": \"Bearer sk-ant-loader-proxy\"}}, "                          \
    "\"frontDoor\": {\"placeholderAuthorization\": \"setting:token\", \"entry\": \"path\"}, "                          \
    "\"access\": [{\"kind\": \"port\", \"target\": 43123, \"mode\": \"listen\"}]}"

/** The secret the front door a is told, freed with runtime_free_entry; NULL when it is refused. */
static char *told_entry(const char *plugin) {
    cJSON *refusal = NULL;
    cJSON *told = runtime_session_ask_entry(plugin, &refusal);
    char *secret = told == NULL ? NULL : spisor_memory_duplicate_text(cJSON_GetObjectItemCaseSensitive(told, "secret")->valuestring);
    CHECK((told == NULL) == (refusal != NULL));
    cJSON_Delete(refusal);
    cJSON_Delete(told);
    return secret;
}

static void expect_told(const char *expected, const char *label) {
    char *told = told_entry("a");
    check_text(told == NULL ? "refused" : told, expected, label);
    runtime_free_entry(told);
}

/**
 * A front door that asks for the session's secret is told it and nobody else is, the record a launch reads says that it
 * asks and not what the secret is, and one that is gone is not drawn anew under windows that have it.
 */
static void a_front_door_that_asks_for_the_sessions_secret_alone_is_told_it(void) {
    started_run run = serving_with_standard("front-door-entry", GUARDED_MANIFEST, "{}", PROXY_STANDARD);
    int out_of_memory = 0;
    cJSON *refusal = NULL;
    char *entry_file = runtime_joined(state, "wire/" LOADER ".entry");
    char *first = told_entry("a");
    cJSON *record = ready_record();
    char *printed = cJSON_PrintUnformatted(record);
    CHECK(first != NULL && told_entry("b") == NULL);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "asksEntry")));
    CHECK(first == NULL || strstr(printed, first) == NULL);
    char *kept = runtime_read_entry(state, LOADER, &out_of_memory);
    check_text(kept == NULL ? "none" : kept, first == NULL ? "" : first, "what a launch reads");
    CHECK(remove(entry_file) == 0);
    expect_told(first == NULL ? "" : first, "a secret whose file went");
    CHECK(runtime_make_entry(state, LOADER, &refusal) && runtime_renew_entry(state, LOADER, &refusal));
    runtime_free_entry(kept);
    kept = runtime_read_entry(state, LOADER, &out_of_memory);
    expect_told(kept == NULL ? "" : kept, "the next session's");
    cJSON *told = runtime_session_ask_entry("a", &refusal);
    const cJSON *earlier = cJSON_GetObjectItemCaseSensitive(told, "earlier");
    CHECK(cJSON_GetArraySize(earlier) == 1 && earlier->child->valuestring != NULL && strlen(earlier->child->valuestring) == RUNTIME_ENTRY_DIGITS);
    cJSON_Delete(told);
    CHECK(first == NULL || kept == NULL || strcmp(first, kept) != 0);
    runtime_free_entry(kept);
    runtime_free_entry(first);
    cJSON_free(printed);
    cJSON_Delete(record);
    spisor_memory_release(entry_file);
    release_run(&run);
    stop_expecting(0, "a front door that asks for the secret");
    CHECK(told_entry("a") == NULL);
    finish_base();
}

/** One that does not ask for it gets none, so nothing hands its application an address it does not know. */
static void a_front_door_that_asks_for_no_secret_is_told_none(void) {
    started_run run = serving_with_standard("front-door-open", LISTENING_MANIFEST, PORT_SETTING, PROXY_STANDARD);
    cJSON *record = ready_record();
    CHECK(told_entry("a") == NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(record, "asksEntry") == NULL);
    cJSON_Delete(record);
    release_run(&run);
    stop_expecting(0, "a front door that asks for no secret");
    finish_base();
}

#define MODELS_STANDARD                                                                                          \
    "{\"plugins\": [\"a\"], \"application\": {\"proxy\": {\"baseUrlVariable\": \"WHERE\", "                      \
    "\"placeholder\": {\"variable\": \"TOKEN\", \"authorizationPrefix\": \"Bearer \"}, "                         \
    "\"modelVariables\": {\"tierModel\": \"ACME_DEFAULT_{{TIER}}_MODEL\", "                                    \
    "\"tierModelName\": \"ACME_DEFAULT_{{TIER}}_MODEL_NAME\", \"model\": \"ACME_MODEL\"}}}}"
#define MODEL_MAP_MANIFEST                                                                                        \
    "{\"id\": \"a\", \"version\": \"1.0.0\", \"language\": \"typescript\", \"entry\": \"index.js\", "              \
    "\"config\": {\"name\": \"a\", \"defaults\": {\"token\": \"Bearer sk-ant-loader-proxy\"}}, "                 \
    "\"settings\": {\"routing.modelMap\": {\"type\": \"structured\", \"layer\": \"portable\", \"remembered\": true}}, " \
    "\"frontDoor\": {\"placeholderAuthorization\": \"setting:token\", \"modelMap\": \"setting:routing.modelMap\"}, " \
    "\"access\": [{\"kind\": \"port\", \"target\": 43123, \"mode\": \"listen\"}]}"
#define MAP_SETTING(map) "{\"routing\": {\"modelMap\": " map "}}"
#define OPUS_ENTRY "[{\"provider\": \"p\", \"model\": \"m-opus\", \"name\": \"M Opus\"}]"

/** What a launch read of the front door's map: whether it answered, the models, every mapped id, the warnings and the refusal. */
typedef struct handed_models {
    int handed;
    cJSON *models;
    runtime_mapped_models mapped;
    cJSON *warnings;
    cJSON *refusal;
} handed_models;

static handed_models read_models(const char *standard_json) {
    runtime_front_door_places places = {cache, state, portable, application_home};
    cJSON *standard = parsed(standard_json);
    handed_models read = {0, cJSON_CreateObject(), {NULL, NULL, NULL, NULL}, cJSON_CreateArray(), NULL};
    CHECK(runtime_mapped_models_init(&read.mapped));
    read.handed = runtime_front_door_models(&places, LOADER, standard, read.models, &read.mapped, read.warnings, &read.refusal);
    cJSON_Delete(standard);
    return read;
}

static void release_models(handed_models *read) {
    cJSON_Delete(read->models);
    runtime_mapped_models_end(&read->mapped);
    cJSON_Delete(read->warnings);
    cJSON_Delete(read->refusal);
}

/** The models a launch of a loader whose front door serves with `manifest`, `settings` and `standard` is handed. */
static handed_models models_at_launch(const char *label, const char *manifest, const char *settings,
                                      const char *standard) {
    started_run run = serving_with_standard(label, manifest, settings, standard);
    handed_models read = read_models(standard);
    release_run(&run);
    stop_expecting(0, label);
    finish_base();
    return read;
}

static void expect_warnings(const cJSON *warnings, const char *const *parts, size_t count, const char *label) {
    if (cJSON_GetArraySize(warnings) != (int)count) {
        char *printed = cJSON_PrintUnformatted(warnings);
        fprintf(stderr, "%s: expected %u warnings, got %s\n", label, (unsigned)count, printed);
        cJSON_free(printed);
        check_failures++;
        return;
    }
    for (size_t index = 0; index < count; index++) {
        const char *warning = cJSON_GetStringValue(cJSON_GetArrayItem(warnings, (int)index));
        if (warning == NULL || strstr(warning, parts[index]) == NULL) {
            fprintf(stderr, "%s: expected a warning holding \"%s\", got \"%s\"\n", label, parts[index],
                    warning == NULL ? "(null)" : warning);
            check_failures++;
        }
    }
}

static void expect_models(const char *label, const char *settings, const char *standard, const char *expected,
                          const char *const *warnings, size_t warning_count) {
    handed_models read = models_at_launch(label, MODEL_MAP_MANIFEST, settings, standard);
    CHECK(read.handed == 1 && read.refusal == NULL);
    expect_json(read.models, expected, label);
    expect_warnings(read.warnings, warnings, warning_count, label);
    release_models(&read);
}

/**
 * The model variables are the standard's data and their values the front door's stored map, read at launch: each
 * tier with an entry is handed its own name, which the front door answers with whatever the map holds by then, and to
 * show the first entry's stored name, else its model id; the default slot `default` under the standard's `model` variable. An empty chain names no model, and every {{TIER}} in a name stands for
 * the tier in upper case.
 */
static void a_launch_hands_the_models_the_stored_map_assigns_under_the_names_its_standard_declares(void) {
    expect_models("models-under-the-standard-names",
                  MAP_SETTING("{\"opus\": " OPUS_ENTRY ", \"sonnet\": [], "
                              "\"haiku\": [{\"provider\": \"p\", \"model\": \"m-haiku\"}, {\"provider\": \"q\", "
                              "\"model\": \"m-later\"}], \"default\": " OPUS_ENTRY "}"),
                  MODELS_STANDARD,
                  "{\"ACME_DEFAULT_OPUS_MODEL\": \"opus\", \"ACME_DEFAULT_OPUS_MODEL_NAME\": \"M Opus\", "
                  "\"ACME_DEFAULT_HAIKU_MODEL\": \"haiku\", \"ACME_DEFAULT_HAIKU_MODEL_NAME\": \"m-haiku\", "
                  "\"ACME_MODEL\": \"default\"}",
                  NULL, 0);
    expect_models("every-tier-placeholder-replaced", MAP_SETTING("{\"opus\": " OPUS_ENTRY "}"),
                  "{\"plugins\": [\"a\"], \"application\": {\"proxy\": {\"baseUrlVariable\": \"WHERE\", "
                  "\"placeholder\": {\"variable\": \"TOKEN\", \"authorizationPrefix\": \"Bearer \"}, "
                  "\"modelVariables\": {\"tierModel\": \"ZED_{{TIER}}_OR_{{TIER}}\"}}}}",
                  "{\"ZED_OPUS_OR_OPUS\": \"opus\"}", NULL, 0);
}

/** A request can reach any entry of a chain, so a fallback's model counts as mapped like the first one's. */
static void a_launch_answers_every_model_of_the_stored_map_once(void) {
    handed_models read = models_at_launch(
        "every-mapped-model", MODEL_MAP_MANIFEST,
        MAP_SETTING("{\"opus\": " OPUS_ENTRY ", \"sonnet\": [], \"haiku\": [{\"provider\": \"p\", \"model\": \"m-haiku\"}, "
                    "{\"provider\": \"q\", \"model\": \"m-later\"}], \"fable\": [{\"provider\": \"p\", \"model\": \"m \"}], "
                    "\"default\": " OPUS_ENTRY "}"),
        MODELS_STANDARD);
    expect_json(read.mapped.ids, "[\"m-opus\", \"m-haiku\", \"m-later\"]", "every mapped model");
    check_text(read.mapped.setting, "the setting routing.modelMap of a", "where the map is");
    release_models(&read);
}

/**
 * A slot that holds the application's own login anywhere hands no model, since the application must then ask for its own;
 * the models of the providers in it count as mapped, since a request can still reach them.
 */
static void a_slot_holding_the_own_login_hands_no_model(void) {
    handed_models read = models_at_launch(
        "own-login", MODEL_MAP_MANIFEST,
        MAP_SETTING("{\"opus\": [{\"ownLogin\": true}, {\"provider\": \"p\", \"model\": \"m-opus\"}], "
                    "\"sonnet\": [{\"provider\": \"q\", \"model\": \"m-sonnet\"}, {\"ownLogin\": true}], "
                    "\"haiku\": [{\"provider\": \"p\", \"model\": \"m-haiku\"}], \"default\": [{\"ownLogin\": true}]}"),
        MODELS_STANDARD);
    expect_json(read.models, "{\"ACME_DEFAULT_HAIKU_MODEL\": \"haiku\", \"ACME_DEFAULT_HAIKU_MODEL_NAME\": \"m-haiku\"}",
                "only the slot without it hands a model");
    expect_json(read.mapped.ids, "[\"m-opus\", \"m-sonnet\", \"m-haiku\"]", "the models of providers");
    expect_json(read.mapped.own_login, "{\"opus\": [\"m-opus\"], \"sonnet\": [\"m-sonnet\"], \"default\": []}",
                "the slots holding it, with the models beside it");
    CHECK(cJSON_GetArraySize(read.warnings) == 0);
    release_models(&read);
}

static void expect_fallback(const char *map, const char *expected, const char *expected_slot) {
    char settings[512];
    snprintf(settings, sizeof settings, MAP_SETTING("%s"), map);
    handed_models read = models_at_launch("fallback", MODEL_MAP_MANIFEST, settings, MODELS_STANDARD);
    cJSON *tiers = parsed("[\"opus\", \"sonnet\", \"haiku\"]");
    const char *slot = runtime_fallback_slot(&read.mapped, tiers);
    check_text(runtime_fallback_model(&read.mapped, tiers), expected, map);
    check_text(slot == NULL ? "none" : slot, expected_slot, map);
    cJSON_Delete(tiers);
    release_models(&read);
}

/** What the user did not map is meant for the default, else for the first tier mapped, whatever order the map is in. */
static void the_model_for_what_nobody_mapped_is_the_defaults_else_the_first_mapped_tiers(void) {
    expect_fallback("{\"haiku\": [{\"provider\": \"p\", \"model\": \"h\"}], \"opus\": " OPUS_ENTRY
                    ", \"default\": [{\"provider\": \"p\", \"model\": \"d\"}, {\"provider\": \"q\", \"model\": \"e\"}]}", "d", "default");
    expect_fallback("{\"haiku\": [{\"provider\": \"p\", \"model\": \"h\"}], \"mythos\": " OPUS_ENTRY
                    ", \"opus\": [], \"sonnet\": [{\"provider\": \"p\", \"model\": \"s\"}]}", "s", "sonnet");
    expect_fallback("{\"mythos\": " OPUS_ENTRY "}", "m-opus", "mythos");
    expect_fallback("{\"opus\": [{\"ownLogin\": true}, {\"provider\": \"p\", \"model\": \"o\"}]}", "o", "none");
    handed_models read = models_at_launch("fallback", MODEL_MAP_MANIFEST, "{}", MODELS_STANDARD);
    CHECK(runtime_fallback_model(&read.mapped, NULL) == NULL);
    release_models(&read);
}

/** A remembered map is noted when a launch reads it, however it was stored, and its loss is said at the next one. */
static void a_launch_notes_that_models_were_chosen_and_says_when_they_are_gone(void) {
    static const char *const WARNED[1] = {"what you set as \"routing.modelMap\" is missing from your settings"};
    started_run run = serving_with_standard("chosen-noted", MODEL_MAP_MANIFEST, MAP_SETTING("{\"opus\": " OPUS_ENTRY "}"), MODELS_STANDARD);
    handed_models chosen = read_models(MODELS_STANDARD);
    cJSON *refusal = NULL;
    cJSON *settings = runtime_ecosystem_settings_values(application_home, portable, &refusal);
    const cJSON *plugin = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(settings, "remembered"), "a");
    CHECK(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(plugin, "routing"), "modelMap")));
    expect_warnings(chosen.warnings, NULL, 0, "a choice noted");
    cJSON_Delete(settings);
    cJSON_Delete(refusal);
    write_user_settings("{}");
    handed_models lost = read_models(MODELS_STANDARD);
    CHECK(lost.handed == 1 && lost.refusal == NULL);
    expect_json(lost.models, "{}", "nothing to hand");
    expect_warnings(lost.warnings, WARNED, 1, "a choice gone");
    release_models(&lost);
    release_models(&chosen);
    release_run(&run);
    stop_expecting(0, "a choice gone");
    finish_base();
}

/** The shared map is handed in place of the application's own one that is gone, and the launch says so. */
static void a_launch_says_that_a_shared_map_applies_in_place_of_a_lost_own_one(void) {
    static const char *const WARNED[1] = {"for this application alone is missing, so what you set for all of them applies"};
    static const char SHARED[] = MAP_SETTING("{\"deep\": [{\"provider\": \"p\", \"model\": \"m-large\"}]}");
    started_run run = serving_with_standard("chosen-replaced", MODEL_MAP_MANIFEST, SHARED, MODELS_STANDARD);
    cJSON *refusal = NULL;
    cJSON *stands = cJSON_CreateTrue();
    CHECK(runtime_set_ecosystem_setting(application_home, portable, "remembered.a.routing.modelMap", stands,
                                        RUNTIME_SETTINGS_LAYER_APPLICATION, &refusal) == 1);
    handed_models handed = read_models(MODELS_STANDARD);
    CHECK(handed.handed == 1 && handed.refusal == NULL && handed.models != NULL && cJSON_GetArraySize(handed.models) > 0);
    expect_warnings(handed.warnings, WARNED, 1, "an own choice gone");
    release_models(&handed);
    cJSON_Delete(stands);
    cJSON_Delete(refusal);
    release_run(&run);
    stop_expecting(0, "an own choice gone");
    finish_base();
}

/** A front door whose user stored no map hands no models, and a standard naming no model variables reads no map. */
static void a_launch_with_no_stored_map_or_no_model_variables_hands_no_models(void) {
    expect_models("no-stored-map", "{}", MODELS_STANDARD, "{}", NULL, 0);
    handed_models read = models_at_launch(
        "no-model-variables", LISTENING_MANIFEST, PORT_SETTING,
        "{\"plugins\": [\"a\"], \"application\": {\"proxy\": {\"baseUrlVariable\": \"WHERE\", "
        "\"placeholder\": {\"variable\": \"TOKEN\", \"authorizationPrefix\": \"Bearer \"}}}}");
    CHECK(read.handed == 1 && read.refusal == NULL);
    expect_json(read.models, "{}", "a standard naming no model variables");
    release_models(&read);
}

/**
 * A fault in the stored map never stops the application starting: a map that is no object, a tier that cannot stand
 * in a variable name, a chain of any other shape than spisor/model_map.h's, a value no variable can carry and a tier
 * whose variable an earlier one set are each skipped with a warning, and the rest of the map is handed.
 */
static void a_launch_skips_each_fault_of_the_stored_map_with_a_warning(void) {
    const char *no_object[1] = {"holds no object of tiers to lists of models"};
    const char *faults[5] = {"tier op=us is not letters, digits and _ alone", "tier sonnet holds no list",
                             "tier haiku holds no list", "tier fable holds no list",
                             "tier mythos holds a model or name with a control character"};
    const char *repeated[1] = {"tier OPUS names a variable an earlier tier already set"};
    const char *unsendable_name[1] = {"tier opus holds a model or name with a control character"};
    expect_models("map-no-object", MAP_SETTING("[\"m-opus\"]"), MODELS_STANDARD, "{}", no_object, 1);
    expect_models("map-faults",
                  MAP_SETTING("{\"opus\": " OPUS_ENTRY ", \"op=us\": " OPUS_ENTRY ", "
                              "\"sonnet\": {\"provider\": \"p\", \"model\": \"m-sonnet\"}, \"haiku\": null, "
                              "\"fable\": [{\"provider\": \"p\", \"model\": \"m-fable\"}, {\"provider\": \"p\"}], "
                              "\"mythos\": [{\"provider\": \"p\", \"model\": \"m\\r\\nX-Injected: 1\"}]}"),
                  MODELS_STANDARD,
                  "{\"ACME_DEFAULT_OPUS_MODEL\": \"opus\", \"ACME_DEFAULT_OPUS_MODEL_NAME\": \"M Opus\"}", faults, 5);
    expect_models("map-unseen-characters",
                  MAP_SETTING("{\"opus\": " OPUS_ENTRY ", \"mythos\": [{\"provider\": \"p\", \"model\": \"m\\u009b2J\"}]}"),
                  MODELS_STANDARD,
                  "{\"ACME_DEFAULT_OPUS_MODEL\": \"opus\", \"ACME_DEFAULT_OPUS_MODEL_NAME\": \"M Opus\"}", faults + 4, 1);
    expect_models("map-repeated-tier",
                  MAP_SETTING("{\"opus\": " OPUS_ENTRY ", \"OPUS\": [{\"provider\": \"q\", \"model\": \"other\"}]}"),
                  MODELS_STANDARD,
                  "{\"ACME_DEFAULT_OPUS_MODEL\": \"opus\", \"ACME_DEFAULT_OPUS_MODEL_NAME\": \"M Opus\"}", repeated,
                  1);
    expect_models("map-name-with-a-trailing-space",
                  MAP_SETTING("{\"opus\": [{\"provider\": \"p\", \"model\": \"m-opus\", \"name\": \"M Opus \"}]}"),
                  MODELS_STANDARD, "{}", unsendable_name, 1);
}

/** Only a front door that ships without declaring where its map is, a packaging error, refuses the launch. */
static void a_launch_whose_front_door_declares_no_model_map_is_refused(void) {
    handed_models read = models_at_launch("front-door-without-model-map", LISTENING_MANIFEST, PORT_SETTING,
                                          MODELS_STANDARD);
    const char *message = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(read.refusal, "message"));
    CHECK(read.handed == 0);
    CHECK(message != NULL && strstr(message, "a, the front door of " LOADER
                                             ", declares no setting holding its model map") != NULL);
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(read.refusal, "fix")),
               "install a version of a that declares the setting holding its model map as frontDoor.modelMap, "
               "setting:<key>",
               "a front door declaring no model map");
    release_models(&read);
}

/** The map is read at each launch, so one the user edits while the front door serves reaches the next launch. */
static void a_map_edited_while_the_front_door_serves_reaches_the_next_launch(void) {
    started_run run = serving_with_standard("map-edited-while-serving", MODEL_MAP_MANIFEST,
                                            MAP_SETTING("{\"opus\": " OPUS_ENTRY "}"), MODELS_STANDARD);
    handed_models first = read_models(MODELS_STANDARD);
    handed_models second;
    write_in(portable, "plugins/a/config.json", MAP_SETTING("{\"opus\": [{\"provider\": \"p\", \"model\": \"m-new\"}]}"));
    second = read_models(MODELS_STANDARD);
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(first.models, "ACME_DEFAULT_OPUS_MODEL_NAME")),
               "M Opus", "the map before the edit");
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(second.models, "ACME_DEFAULT_OPUS_MODEL_NAME")),
               "m-new", "the map after the edit");
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(second.models, "ACME_DEFAULT_OPUS_MODEL")),
               "opus", "the name the window asks by, before the edit and after it");
    release_models(&second);
    release_models(&first);
    release_run(&run);
    stop_expecting(0, "a map edited while serving");
    finish_base();
}

/** Writes `settings_json`, merged into the updates fixture's settings, as the loader's application settings. */
static void enable_plugins(const char *settings_json) {
    cJSON *settings = settings_with(settings_json);
    char *text = cJSON_PrintUnformatted(settings);
    write_in(application_home, "config/settings.json", text);
    cJSON_free(text);
    cJSON_Delete(settings);
}

/**
 * The typescript layer of a loader whose front door is a fixture plugin runs as `<loader>.typescript`, and hands the
 * application nothing: only the front door's layer publishes the proxy's variables.
 */
static void a_layer_not_holding_the_front_door_publishes_an_empty_environment(void) {
    weivel_standard_host_outcome outcome;
    started_run run;
    cJSON *record;
    start_held_host_world("other-layer-environment");
    install_plugin("a", LISTENING_MANIFEST);
    list_language_host_item("fixture-one", "native");
    install_plugin("n", "{\"id\": \"n\", \"version\": \"1.0.0\", \"language\": \"fixture-one\", "
                        "\"entry\": \"index.js\"}");
    enable_plugins("{\"plugins\": {\"a\": {\"enabled\": true}, \"n\": {\"enabled\": true}}}");
    write_loader_standard("{\"plugins\": [\"n\", \"a\"], \"application\": {\"proxy\": {\"baseUrlVariable\": \"WHERE\", "
                          "\"placeholder\": {\"variable\": \"TOKEN\", \"authorizationPrefix\": \"Bearer \"}}}}");
    run = start_one(serve_arguments, 2);
    outcome = outcome_of(&run, WEIVEL_STANDARD_HOST_ACTIVATED, NULL);
    CHECK(tell_started(&outcome, 1, NULL) == WEIVEL_STATUS_OK);
    record = ready_record_of(LOADER ".typescript");
    expect_json(cJSON_GetObjectItemCaseSensitive(record, "environment"), "{}", "the other layer's environment");
    cJSON_Delete(record);
    release_run(&run);
    stop_expecting(0, "a layer not holding the front door");
    finish_base();
}

#define SECOND_MANIFEST "{\"id\": \"b\", \"version\": \"1.0.0\", \"language\": \"typescript\", \"entry\": \"index.js\"}"
/** A loader whose settings enable plugins `a` and `b`, both installed. */
static void start_two_plugin_world(const char *label) {
    cJSON *settings;
    char *text;
    start_host_world(label);
    install_plugin("a", PLUGIN_MANIFEST);
    install_plugin("b", SECOND_MANIFEST);
    settings = settings_with("{\"plugins\": {\"a\": {\"enabled\": true}, \"b\": {\"enabled\": true}}}");
    text = cJSON_PrintUnformatted(settings);
    write_in(application_home, "config/settings.json", text);
    cJSON_free(text);
    cJSON_Delete(settings);
}

#define CONSUMING_MANIFEST                                                                                       \
    "{\"id\": \"a\", \"version\": \"1.0.0\", \"language\": \"typescript\", \"entry\": \"index.js\", "                                          \
    "\"capabilities\": {\"provides\": [], \"consumes\": [\"greeting\"]}, "                                      \
    "\"actions\": {\"greet\": {\"call\": {\"service\": \"a.greeter\", \"method\": \"greet\"}}}}"
#define PROVIDING_MANIFEST(id)                                                                                   \
    "{\"id\": \"" id "\", \"version\": \"1.0.0\", \"language\": \"typescript\", \"entry\": \"index.js\", "                                    \
    "\"capabilities\": {\"provides\": [\"greeting\"], \"consumes\": []}}"

/**
 * A loader whose settings enable `a`, whose action consumes `greeting`, and `b` and `c`, each providing it, so an
 * action of `a` plans all three.
 */
static void start_two_provider_world(const char *label) {
    cJSON *settings;
    char *text;
    start_host_world(label);
    install_plugin("a", CONSUMING_MANIFEST);
    install_plugin("b", PROVIDING_MANIFEST("b"));
    install_plugin("c", PROVIDING_MANIFEST("c"));
    settings = settings_with(
        "{\"plugins\": {\"a\": {\"enabled\": true}, \"b\": {\"enabled\": true}, \"c\": {\"enabled\": true}}}");
    text = cJSON_PrintUnformatted(settings);
    write_in(application_home, "config/settings.json", text);
    cJSON_free(text);
    cJSON_Delete(settings);
}

/** Starts the two-plugin run the arguments name and tells it `a` and `b` ended as `a_state` and `b_state`. */
static started_run started_with_states(const char *const *arguments, size_t count, uint32_t a_state,
                                       uint32_t b_state, const char *detail) {
    weivel_standard_host_outcome outcomes[2];
    started_run run = start_with(arguments, count);
    CHECK(run.status == WEIVEL_STATUS_OK && run.plan.plugin_count == 2);
    if (run.plan.plugin_count == 2) {
        weivel_standard_host_outcome a = {run.plan.plugins[0].manifest, a_state, detail};
        weivel_standard_host_outcome b = {run.plan.plugins[1].manifest, b_state, detail};
        outcomes[0] = a;
        outcomes[1] = b;
        CHECK(tell_started(outcomes, 2, NULL) == WEIVEL_STATUS_OK);
    }
    return run;
}

/** The two-plugin run told `a` and `b` ended as `a_state` and `b_state`, publishing the refusal `expected`. */
static void a_plugin_not_activated_publishes_a_refusal_naming_it(uint32_t a_state, uint32_t b_state,
                                                                 const char *detail, const char *expected,
                                                                 const char *fix, const char *label) {
    started_run run;
    cJSON *record;
    start_two_plugin_world(label);
    hold_the_loader();
    run = started_with_states(serve_arguments, 2, a_state, b_state, detail);
    record = ready_record();
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(record, "refused")), expected, label);
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(record, "fix")), fix, label);
    CHECK(cJSON_GetObjectItemCaseSensitive(record, "environment") == NULL);
    cJSON_Delete(record);
    expect_tick(NOW, NOW + TURN, label);
    release_run(&run);
    stop_expecting(0, label);
    finish_base();
}

static void outcomes_that_are_not_the_plans_are_malformed(void) {
    weivel_standard_host_outcome outcomes[2];
    started_run run;
    const char *labels[5] = {"no outcome", "two outcomes", "another manifest", "no state", "an unknown state"};
    for (size_t index = 0; index < 5; index++) {
        start_host_world("malformed-outcomes");
        run = start_one(serve_arguments, 2);
        outcomes[0] = outcome_of(&run, WEIVEL_STANDARD_HOST_ACTIVATED, NULL);
        outcomes[1] = outcomes[0];
        if (index == 2) {
            outcomes[0].manifest = "elsewhere/plugin.json";
        }
        outcomes[0].state = index == 3 ? 0u : index == 4 ? 4u : outcomes[0].state;
        if (tell_started(outcomes, index == 0 ? 0 : index == 1 ? 2 : 1, NULL) != WEIVEL_STATUS_MALFORMED) {
            fprintf(stderr, "%s: expected MALFORMED\n", labels[index]);
            check_failures++;
        }
        release_run(&run);
        stop_expecting(RUNTIME_HOST_EXIT_FAILED, labels[index]);
        finish_base();
    }
}

static void a_second_started_is_refused_and_fails_the_run(void) {
    weivel_standard_service_refusal refusal;
    weivel_standard_host_outcome outcome;
    started_run run = serving("second-started");
    outcome = outcome_of(&run, WEIVEL_STANDARD_HOST_ACTIVATED, NULL);
    CHECK(tell_started(&outcome, 1, &refusal) == WEIVEL_STATUS_REFUSED);
    expect_detail(&refusal, "a second time", "a second started");
    release_refusal(&refusal);
    release_run(&run);
    stop_expecting(RUNTIME_HOST_EXIT_FAILED, "a run told started twice");
    finish_base();
}

static weivel_status tell_finished(const weivel_standard_value *result, const char *failure,
                                   weivel_standard_service_refusal *refusal) {
    const weivel_standard_host *host = host_definition();
    if (refusal != NULL) {
        memset(refusal, 0, sizeof *refusal);
        refusal->size = sizeof *refusal;
    }
    return host->finished(host->context, result, failure, refusal);
}

/** An ACTION run told its one plugin was activated, which publishes no ready record. */
static started_run acting(const char *label) {
    weivel_standard_host_outcome outcome;
    started_run run;
    cJSON *record;
    start_host_world(label);
    run = start_one(action_arguments, 6);
    outcome = outcome_of(&run, WEIVEL_STANDARD_HOST_ACTIVATED, NULL);
    CHECK(tell_started(&outcome, 1, NULL) == WEIVEL_STATUS_OK);
    record = ready_record();
    CHECK(record == NULL);
    cJSON_Delete(record);
    return run;
}

static void an_action_answers_its_exit_code_as_it_ended(void) {
    weivel_standard_value answered = {WEIVEL_STANDARD_VALUE_NONE, 0, 0.0, NULL, 0, NULL, NULL, 0};
    weivel_standard_service_refusal refusal;
    started_run run = acting("action-answered");
    expect_tick_refused(NOW, "an ACTION run, which never ticks", "a tick in an action run");
    release_run(&run);
    stop_expecting(RUNTIME_HOST_EXIT_FAILED, "an action run that ticked");
    finish_base();

    run = acting("action-result");
    CHECK(tell_finished(&answered, NULL, NULL) == WEIVEL_STATUS_OK);
    release_run(&run);
    stop_expecting(0, "an action that answered");
    finish_base();

    run = acting("action-threw");
    CHECK(tell_finished(NULL, "it threw", NULL) == WEIVEL_STATUS_OK);
    release_run(&run);
    stop_expecting(RUNTIME_HOST_EXIT_FAILED, "an action that threw");
    finish_base();

    run = acting("action-twice");
    CHECK(tell_finished(&answered, NULL, NULL) == WEIVEL_STATUS_OK);
    CHECK(tell_finished(&answered, NULL, &refusal) == WEIVEL_STATUS_REFUSED);
    expect_detail(&refusal, "or a second time", "a second finished");
    release_refusal(&refusal);
    release_run(&run);
    stop_expecting(0, "an action that answered, told finished twice");
    finish_base();
}

#define RESULT_REST "results/7-1.json"

/** An ACTION run of `a`'s greet given `<state>/results/7-1.json` for its result, told its one plugin activated. */
static started_run acting_with_result(const char *label) {
    const char *arguments[7] = {LAYER_LANGUAGE, LOADER, "action", "a", "greet", "{}", NULL};
    weivel_standard_host_outcome outcome;
    char *path;
    started_run run;
    start_host_world(label);
    path = runtime_joined(state, RESULT_REST);
    arguments[6] = path;
    run = start_one(arguments, 7);
    spisor_memory_release(path);
    outcome = outcome_of(&run, WEIVEL_STANDARD_HOST_ACTIVATED, NULL);
    CHECK(tell_started(&outcome, 1, NULL) == WEIVEL_STATUS_OK);
    return run;
}

static void an_action_writes_its_result_or_why_it_failed_as_json_to_the_path_it_was_given(void) {
    weivel_standard_value hello = {WEIVEL_STANDARD_VALUE_TEXT, 0, 0.0, "hello", 5, NULL, NULL, 0};
    weivel_standard_value nothing = {WEIVEL_STANDARD_VALUE_NONE, 0, 0.0, NULL, 0, NULL, NULL, 0};
    started_run run = acting_with_result("action-result-written");
    CHECK(tell_finished(&hello, NULL, NULL) == WEIVEL_STATUS_OK);
    release_run(&run);
    stop_expecting(0, "an action whose result was written");
    expect_text_in(state, RESULT_REST, "\"hello\"", "the action's result");
    finish_base();

    run = acting_with_result("action-result-none");
    CHECK(tell_finished(&nothing, NULL, NULL) == WEIVEL_STATUS_OK);
    release_run(&run);
    stop_expecting(0, "an action that answered nothing");
    expect_text_in(state, RESULT_REST, "null", "an action's result of none");
    finish_base();

    run = acting_with_result("action-result-threw");
    CHECK(tell_finished(NULL, "it threw", NULL) == WEIVEL_STATUS_OK);
    release_run(&run);
    stop_expecting(RUNTIME_HOST_EXIT_FAILED, "an action with a result path that threw");
    expect_text_in(state, RESULT_REST, "\"it threw\"", "why the action failed, written so the user is told");
    finish_base();
}

#define SECRET "sk-not-a-real-key-0123456789"

/** An ACTION run of `a`'s unlock with input, its result at RESULT_REST. */
static started_run unlocking(const char *input) {
    const char *arguments[7] = {LAYER_LANGUAGE, LOADER, "action", "a", "unlock", input, NULL};
    char *path = runtime_joined(state, RESULT_REST);
    arguments[6] = path;
    started_run run = start_with(arguments, 7);
    spisor_memory_release(path);
    return run;
}

static void an_action_takes_its_secret_from_standard_input_and_tells_its_name_alone(void) {
    weivel_standard_host_outcome outcome;
    start_host_world("action-secret");
    hand_over("{\"key\":\"" SECRET "\"}");
    started_run run = unlocking("{\"at\":\"home\"}");
    CHECK(run.status == WEIVEL_STATUS_OK && run.plan.action_arguments.count == 2);
    if (run.status == WEIVEL_STATUS_OK && run.plan.action_arguments.count == 2) {
        check_text(run.plan.action_arguments.entries[0].value.text, "home", "the text input");
        check_text(run.plan.action_arguments.entries[1].value.text, SECRET, "the secret input");
        outcome = outcome_of(&run, WEIVEL_STANDARD_HOST_ACTIVATED, NULL);
        CHECK(tell_started(&outcome, 1, NULL) == WEIVEL_STATUS_OK);
        CHECK(tell_finished(NULL, "401 for " SECRET, NULL) == WEIVEL_STATUS_OK);
    }
    release_run(&run);
    stop_expecting(RUNTIME_HOST_EXIT_FAILED, "an action that failed over its secret");
    expect_text_in(state, RESULT_REST, "\"401 for <key>\"", "why it failed");
    hand_over_nothing();
    finish_base();
}

static void expect_unlock_refused(const char *input, const char *part, const char *label) {
    started_run run = unlocking(input);
    CHECK(run.status == WEIVEL_STATUS_REFUSED);
    expect_detail(&run.refusal, part, label);
    CHECK(run.refusal.detail == NULL || strstr(run.refusal.detail, SECRET) == NULL);
    release_run(&run);
}

static void an_action_starts_with_no_secret_from_its_command_line_or_from_nowhere(void) {
    start_host_world("action-secret-refused");
    hand_over_nothing();
    expect_unlock_refused("{}", "none was handed to it", "a run started with no secret");
    hand_over("{\"key\":\"" SECRET "\"}");
    expect_unlock_refused("{\"key\":\"" SECRET "\"}", "the input key of a's unlock is a secret", "a secret on the command line");
    hand_over_nothing();
    finish_base();
}

static void expect_result_refused(started_run *run, const char *part, const char *label) {
    weivel_standard_value hello = {WEIVEL_STANDARD_VALUE_TEXT, 0, 0.0, "hello", 5, NULL, NULL, 0};
    weivel_standard_service_refusal refusal;
    CHECK(tell_finished(&hello, NULL, &refusal) == WEIVEL_STATUS_REFUSED);
    expect_detail(&refusal, part, label);
    release_refusal(&refusal);
    release_run(run);
    stop_expecting(RUNTIME_HOST_EXIT_FAILED, label);
}

static void an_action_writes_no_result_over_anything_already_at_its_path(void) {
    started_run run = acting_with_result("action-result-taken");
    write_in(state, RESULT_REST, "\"older\"");
    expect_result_refused(&run, "already stands", "a result path something already stands at");
    expect_text_in(state, RESULT_REST, "\"older\"", "what stood at the result path");
    finish_base();
}

static void an_action_writes_no_result_through_a_results_folder_that_is_a_link(void) {
    started_run run = acting_with_result("action-result-link");
    char *elsewhere = runtime_joined(state, "elsewhere");
    char *results = runtime_joined(state, "results");
    CHECK(spisor_make_directories(elsewhere) == SPISOR_OK);
    if (create_folder_link_or_skip(results, elsewhere)) {
        expect_result_refused(&run, "is not a folder of its own", "a results folder that is a link");
        CHECK(!exists_in(elsewhere, "7-1.json"));
    } else {
        release_run(&run);
        stop_expecting(RUNTIME_HOST_EXIT_FAILED, "an action run whose link was refused");
    }
    spisor_memory_release(results);
    spisor_memory_release(elsewhere);
    finish_base();
}

static void an_action_writes_no_result_through_a_dangling_link_at_its_path(void) {
    started_run run = acting_with_result("action-result-dangling");
    char *results = runtime_joined(state, "results");
    char *path = runtime_joined(state, RESULT_REST);
    char *target = runtime_joined(state, "nowhere.json");
    CHECK(spisor_make_directories(results) == SPISOR_OK);
    if (create_link_or_skip(path, target)) {
        expect_result_refused(&run, "already stands", "a dangling link at the result path");
        CHECK(spisor_probe_file(target) == SPISOR_FILE_MISSING);
        CHECK(is_link(path));
    } else {
        release_run(&run);
        stop_expecting(RUNTIME_HOST_EXIT_FAILED, "an action run whose link was refused");
    }
    spisor_memory_release(target);
    spisor_memory_release(path);
    spisor_memory_release(results);
    finish_base();
}

static void finished_is_refused_in_a_serve_run_and_before_started(void) {
    weivel_standard_value answered = {WEIVEL_STANDARD_VALUE_NONE, 0, 0.0, NULL, 0, NULL, NULL, 0};
    weivel_standard_service_refusal refusal;
    started_run run = serving("finished-serve");
    CHECK(tell_finished(&answered, NULL, &refusal) == WEIVEL_STATUS_REFUSED);
    expect_detail(&refusal, "in a SERVE run", "finished in a serve run");
    release_refusal(&refusal);
    release_run(&run);
    stop_expecting(RUNTIME_HOST_EXIT_FAILED, "a serve run told finished");
    finish_base();

    start_host_world("finished-early");
    run = start_one(action_arguments, 6);
    CHECK(tell_finished(&answered, NULL, &refusal) == WEIVEL_STATUS_REFUSED);
    expect_detail(&refusal, "before started answered OK", "finished before started");
    release_refusal(&refusal);
    release_run(&run);
    stop_expecting(RUNTIME_HOST_EXIT_FAILED, "an action told finished before started");
    finish_base();
}

static int is_installed(const char *version) {
    char rest[128];
    snprintf(rest, sizeof rest, "bundles/a/%s/.stored.json", version);
    return exists_in(cache, rest);
}

/** Lists `version` of plugin `a` as the catalog's latest, which only an update check installs. */
static void publish_plugin(const char *version) {
    list_plugin("a", version, version);
    write_catalog();
}

/** An action of `a` beside `b`, which provides what it consumes and activated, and `c`, which also does and failed. */
static void an_action_runs_on_when_another_plugin_was_not_activated(void) {
    weivel_standard_value answered = {WEIVEL_STANDARD_VALUE_NONE, 0, 0.0, NULL, 0, NULL, NULL, 0};
    weivel_standard_host_outcome outcomes[3];
    started_run run;
    start_two_provider_world("action-beside-a-failed-plugin");
    run = start_with(action_arguments, 6);
    CHECK(run.status == WEIVEL_STATUS_OK && run.plan.plugin_count == 3);
    if (run.plan.plugin_count == 3) {
        weivel_standard_host_outcome a = {run.plan.plugins[0].manifest, WEIVEL_STANDARD_HOST_ACTIVATED, NULL};
        weivel_standard_host_outcome b = {run.plan.plugins[1].manifest, WEIVEL_STANDARD_HOST_ACTIVATED, NULL};
        weivel_standard_host_outcome c = {run.plan.plugins[2].manifest, WEIVEL_STANDARD_HOST_FAILED, "it threw"};
        outcomes[0] = a;
        outcomes[1] = b;
        outcomes[2] = c;
        CHECK(tell_started(outcomes, 3, NULL) == WEIVEL_STATUS_OK);
    }
    CHECK(tell_finished(&answered, NULL, NULL) == WEIVEL_STATUS_OK);
    release_run(&run);
    stop_expecting(0, "an action whose plugin activated beside one that failed");
    finish_base();
}

/** The loader's one log file of day, or NULL when there is none. */
static char *loader_log_of(const char *day) {
    char name[64];
    snprintf(name, sizeof name, "logs/%s", day);
    spisor_directory_listing listing = {NULL, 0};
    char *directory = runtime_joined(application_home, name);
    char *path = NULL;
    char *text = NULL;
    size_t length = 0;
    CHECK(spisor_list_directory(directory, &listing) == SPISOR_OK && listing.count == 1);
    path = listing.count == 1 ? runtime_joined(directory, listing.entries[0].name) : NULL;
    if (path != NULL) {
        text = (char *)spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    }
    spisor_memory_release(path);
    spisor_memory_release(directory);
    spisor_free_directory_listing(&listing);
    return text;
}

/** loader_log_of the day NOW falls on. */
static char *loader_log_of_now(void) {
    return loader_log_of("2023-11-14");
}

static void a_tick_acts_on_each_timer_when_it_is_due(void) {
    started_run run = serving("timers");
    runtime_host_run_await_checks(1);
    publish_plugin("1.1.0");
    expect_tick(NOW, NOW + TURN, "the first tick");
    CHECK(holders_alive_at() == (double)NOW);
    CHECK(is_installed("1.1.0"));
    publish_plugin("1.2.0");
    expect_tick(NOW + 1000, NOW + TURN, "a tick before anything is due");
    CHECK(holders_alive_at() == (double)NOW);
    expect_tick(NOW + TURN, NOW + 2 * TURN, "the second turn");
    CHECK(holders_alive_at() == (double)(NOW + TURN));
    CHECK(run_record_alive_at() == (double)(NOW + TURN));
    CHECK(!is_installed("1.2.0"));
    expect_tick(NOW + CHECK_INTERVAL, NOW + CHECK_INTERVAL + TURN, "the second check");
    CHECK(holders_alive_at() == (double)(NOW + CHECK_INTERVAL));
    CHECK(is_installed("1.2.0"));
    release_run(&run);
    stop_expecting(0, "a serve run that ticked");
    runtime_host_run_await_checks(0);
    finish_base();
}

static void a_check_no_thread_starts_for_is_left_to_the_next(void) {
    started_run run = serving("no-thread");
    runtime_host_run_await_checks(1);
    runtime_host_run_refuse_check_threads(1);
    publish_plugin("1.1.0");
    expect_tick(NOW, NOW + TURN, "a tick whose check has no thread");
    CHECK(holders_alive_at() == (double)NOW);
    CHECK(!is_installed("1.1.0"));
    char *log = loader_log_of_now();
    CHECK(log != NULL && strstr(log, "[WARN] spisor could not check for updates of " LOADER ": no thread") != NULL);
    spisor_memory_release(log);
    runtime_host_run_refuse_check_threads(0);
    expect_tick(NOW + CHECK_INTERVAL, NOW + CHECK_INTERVAL + TURN, "the next check");
    CHECK(is_installed("1.1.0"));
    release_run(&run);
    stop_expecting(0, "a serve run whose first check had no thread");
    runtime_host_run_await_checks(0);
    finish_base();
}

static void a_late_tick_runs_each_timer_once(void) {
    started_run run = serving("late");
    expect_tick(NOW, NOW + TURN, "the first tick");
    expect_tick(NOW + 7 * TURN + 1, NOW + 8 * TURN + 1, "a tick seven turns late");
    CHECK(run_record_alive_at() == (double)(NOW + 7 * TURN + 1));
    release_run(&run);
    stop_expecting(0, "a serve run ticked late");
    finish_base();
}

/** A tick years behind the clock, as NOW is, keeps its own run record through its update check's cache sweep. */
static void a_tick_far_behind_the_clock_keeps_its_run_alive_through_its_check(void) {
    started_run run = serving("behind");
    expect_tick(NOW, NOW + TURN, "a tick that turns and checks years behind the clock");
    CHECK(run_record_alive_at() == (double)NOW);
    CHECK(holders_alive_at() == (double)NOW);
    release_run(&run);
    stop_expecting(0, "a serve run ticked behind the clock");
    finish_base();
}

static void a_tick_at_the_epoch_reads_no_clock(void) {
    started_run run = serving("epoch");
    expect_tick(-TURN, 0, "a tick before the epoch");
    CHECK(holders_alive_at() == (double)-TURN);
    expect_tick(0, TURN, "a tick at the epoch");
    CHECK(holders_alive_at() == 0);
    CHECK(run_record_alive_at() == 0);
    release_run(&run);
    stop_expecting(0, "a serve run ticked at the epoch");
    finish_base();
}

static void a_serve_run_no_holder_keeps_ends_with_exit_code_zero(void) {
    weivel_standard_host_outcome outcome;
    started_run run;
    start_host_world("unheld");
    run = start_one(serve_arguments, 2);
    outcome = outcome_of(&run, WEIVEL_STANDARD_HOST_ACTIVATED, NULL);
    CHECK(tell_started(&outcome, 1, NULL) == WEIVEL_STATUS_OK);
    expect_tick_refused(NOW, "no holder of " LOADER " is alive", "a tick no holder keeps");
    expect_tick_refused(NOW + TURN, "after the run ended", "a tick after the run ended");
    CHECK(tell_started(&outcome, 1, NULL) == WEIVEL_STATUS_REFUSED);
    release_run(&run);
    stop_expecting(0, "a serve run its holders left");
    finish_base();
}

/** Puts a file where the processes folder is, so every prune is refused, or puts the folder and the holder back. */
static void break_the_prune(int broken) {
    char *folder = runtime_joined(state, "processes");
    CHECK(runtime_remove_tree(folder) == SPISOR_OK);
    if (broken) {
        write_file(folder, "not a folder");
    } else {
        hold_the_loader();
    }
    spisor_memory_release(folder);
}

static void failed_prunes_end_the_run_only_once_enough_fail_in_a_row(void) {
    started_run run = serving("prune-failures");
    int64_t now = NOW;
    char *log;
    break_the_prune(1);
    for (int turn = 1; turn < FAILURES_BEFORE_EXIT; turn++, now += TURN) {
        expect_tick(now, now + TURN, "a failed turn");
    }
    log = loader_log_of_now();
    CHECK(log != NULL && strstr(log, "[2023-11-14T22:13:20.000Z] [WARN] spisor could not check the holders of " LOADER
                                     ": the processes folder") != NULL);
    spisor_memory_release(log);
    break_the_prune(0);
    expect_tick(now, now + TURN, "a turn that succeeds again");
    now += TURN;
    break_the_prune(1);
    for (int turn = 1; turn < FAILURES_BEFORE_EXIT; turn++, now += TURN) {
        expect_tick(now, now + TURN, "a failed turn after a success");
    }
    expect_tick_refused(now, "could not be checked, so its run ends", "the last failed turn");
    release_run(&run);
    stop_expecting(0, "a serve run whose holders could not be checked");
    finish_base();
}

static void a_now_no_check_can_carry_fails_the_run(void) {
    started_run run = serving("far-now");
    expect_tick_refused(253402300800000LL, "outside the years 0 to 9999", "a now in the year 10000");
    release_run(&run);
    stop_expecting(RUNTIME_HOST_EXIT_FAILED, "a serve run given a now no check carries");
    finish_base();
}

static child_process start_sleeper(void) {
    const char *arguments[1] = {"sleep"};
    return start_child(RUNTIME_BACKGROUND_FIXTURE_PATH, arguments, 1, 0, NULL);
}

/** Records `pid` as the loader's host, stamped alive at `alive_at`, held by `holders`, a JSON array of one at most. */
static void record_the_host(long pid, int64_t alive_at, const char *holders) {
    char record[256];
    char *path = processes_file(".json");
    double awake = floor(runtime_clock_milliseconds()) - (double)(NOW - alive_at);
    snprintf(record, sizeof record,
             "{\"pid\":%ld,\"aliveAt\":%lld,\"aliveAwake\":%.0f,\"checkMilliseconds\":%lld,\"holders\":%s,\"holderStarts\":%s}\n", pid,
             (long long)alive_at, awake, (long long)TURN, holders, strcmp(holders, "[]") == 0 ? "[]" : "[0]");
    write_file(path, record);
    spisor_memory_release(path);
}

static char *read_processes_record(void) {
    char *path = processes_file(".json");
    size_t length = 0;
    char *text = (char *)spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    spisor_memory_release(path);
    return text;
}

/**
 * Another live process recorded as the loader's host with no holder, as a second in-process host in another
 * application's process would be recorded if in-process runs claimed the record, ends no in-process run: it
 * publishes no ready record, keeps ticking, and leaves the record as it found it.
 */
static void in_process_runs_serve_beside_another_host_and_leave_the_loaders_records_alone(void) {
    child_process other = start_sleeper();
    weivel_standard_host_outcome outcome;
    started_run run;
    char *before;
    char *after;
    cJSON *ready;
    CHECK(runtime_process_is_alive((double)other.pid));
    start_host_world("in-process");
    record_the_host(other.pid, NOW, "[]");
    before = read_processes_record();
    run = start_one(in_process_arguments, 3);
    outcome = outcome_of(&run, WEIVEL_STANDARD_HOST_ACTIVATED, NULL);
    CHECK(tell_started(&outcome, 1, NULL) == WEIVEL_STATUS_OK);
    ready = ready_record();
    CHECK(ready == NULL);
    cJSON_Delete(ready);
    expect_tick(NOW, NOW + TURN, "an in-process run's first tick");
    expect_tick(NOW + TURN, NOW + 2 * TURN, "an in-process run's second turn");
    expect_tick(NOW + 2 * TURN, NOW + 3 * TURN, "an in-process run's third turn");
    CHECK(run_record_alive_at() == (double)(NOW + 2 * TURN));
    after = read_processes_record();
    check_text(after, before, "the loader's holders record an in-process run leaves");
    spisor_memory_release(before);
    spisor_memory_release(after);
    release_run(&run);
    stop_expecting(0, "an in-process run");
    finish_base();
    kill_child(&other);
    release_child(&other);
}

/** Updates are the anchor's, so an application that stops the host inside it waits for no catalog. */
static void an_in_process_run_checks_for_no_update(void) {
    weivel_standard_host_outcome outcome;
    started_run run;
    start_host_world("in-process-update");
    run = start_one(in_process_arguments, 3);
    outcome = outcome_of(&run, WEIVEL_STANDARD_HOST_ACTIVATED, NULL);
    CHECK(tell_started(&outcome, 1, NULL) == WEIVEL_STATUS_OK);
    publish_plugin("1.1.0");
    expect_tick(NOW, NOW + TURN, "an in-process run's first tick beside an update");
    expect_tick(NOW + CHECK_INTERVAL, NOW + CHECK_INTERVAL + TURN, "an in-process run's tick a check later");
    CHECK(!is_installed("1.1.0"));
    release_run(&run);
    stop_expecting(0, "an in-process run beside an update");
    finish_base();
}

/**
 * An in-process start hosts.start refuses, here for a loader registered at no version, leaves the loader's ready
 * record as it was, since a launch reading it waits on another process.
 */
static void a_refused_in_process_start_leaves_the_ready_record_alone(void) {
    char *path;
    char *before;
    char *after;
    size_t length = 0;
    started_run run;
    start_host_world("in-process-refused");
    path = processes_file(".ready.json");
    write_file(path, "{\"pid\":1,\"environment\":{}}\n");
    before = (char *)spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    write_in(state, "hosts/" LOADER ".json", "{\"id\": \"" LOADER "\", \"kind\": \"host\"}");
    run = start_with(in_process_arguments, 3);
    CHECK(run.status == WEIVEL_STATUS_REFUSED);
    after = (char *)spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    check_text(after, before, "the ready record a refused in-process start leaves");
    spisor_memory_release(before);
    spisor_memory_release(after);
    spisor_memory_release(path);
    release_run(&run);
    finish_base();
}

#define TOLD_SERVICE "acme.told"

/** Requires that the run tells of the plugins providing TOLD_SERVICE as `<id> <state>`, or refuses naming `refused`. */
static void expect_session(const char *expected, const char *refused, const char *label) {
    cJSON *refusal = NULL;
    cJSON *told = runtime_session_ask(TOLD_SERVICE, &refusal);
    const cJSON *first = cJSON_GetArrayItem(told, 0);
    const char *message = text_at(refusal, "message");
    char text[128] = "";
    if (first != NULL) {
        snprintf(text, sizeof text, "%s %d", text_at(first, "id"),
                 (int)cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(first, "state")));
    }
    check_text(told == NULL ? "refused" : text, refused != NULL ? "refused" : expected, label);
    CHECK(refused == NULL || (message != NULL && strstr(message, refused) != NULL));
    cJSON_Delete(told);
    cJSON_Delete(refusal);
}

/** Serves plugin `a`, whose activation ends in plugin_state, inside its application, and asks before and after it did. */
static void a_run_tells_of_its_plugin(uint32_t plugin_state, const char *detail, const char *expected, const char *label) {
    start_host_world(label);
    install_plugin("a", "{\"id\": \"a\", \"version\": \"1.0.0\", \"language\": \"typescript\", \"entry\": \"index.js\", "
                        "\"services\": {\"provides\": [\"" TOLD_SERVICE "\"]}}");
    expect_session(NULL, "serves no session", "before any run");
    started_run run = start_one(in_process_arguments, 3);
    expect_session("a 2", NULL, "before its plugins are activated");
    weivel_standard_host_outcome outcome = outcome_of(&run, plugin_state, detail);
    CHECK(tell_started(&outcome, 1, NULL) == WEIVEL_STATUS_OK);
    expect_session(expected, NULL, label);
    char *bundle = runtime_joined(cache, "bundles/a");
    CHECK(runtime_remove_tree(bundle) == SPISOR_OK);
    expect_session(expected, NULL, "once it is uninstalled beside the run");
    spisor_memory_release(bundle);
    release_run(&run);
    stop_expecting(0, label);
    expect_session(NULL, "serves no session", "after the run");
    finish_base();
}

#define TELLING_MANIFEST(id)                                                                                        \
    "{\"id\": \"" id "\", \"version\": \"1.0.0\", \"language\": \"typescript\", \"entry\": \"index.js\", "           \
    "\"services\": {\"provides\": [\"" TOLD_SERVICE "\"]}}"
#define ONLY_A "{\"plugins\": {\"a\": {\"enabled\": true}}}"
#define BOTH_ENABLED "{\"plugins\": {\"a\": {\"enabled\": true}, \"n\": {\"enabled\": true}}}"

/** Runs the loader once with arguments, all it runs activated, and requires what it tells. */
static void expect_run_telling(const char *const *arguments, size_t count, const char *expected, const char *refused,
                               const char *label) {
    weivel_standard_host_outcome outcomes[2];
    started_run run = start_with(arguments, count);
    CHECK(run.status == WEIVEL_STATUS_OK && run.plan.plugin_count <= 2);
    for (size_t index = 0; index < run.plan.plugin_count && index < 2; index++) {
        outcomes[index] = (weivel_standard_host_outcome){run.plan.plugins[index].manifest, WEIVEL_STANDARD_HOST_ACTIVATED, NULL};
    }
    CHECK(tell_started(outcomes, run.plan.plugin_count, NULL) == WEIVEL_STATUS_OK);
    expect_session(expected, refused, label);
    release_run(&run);
    stop_expecting(0, label);
}

static void begin_a_session(void) {
    int is_other = 0;
    cJSON *refusal = NULL;
    cJSON *places = cJSON_CreateObject();
    cJSON_AddStringToObject(places, "state", state);
    cJSON_AddStringToObject(places, "cache", cache);
    cJSON_AddStringToObject(places, "portable", portable);
    CHECK(runtime_begin_session_list(places, LOADER, &is_other, &refusal));
    cJSON_Delete(places);
}

/** A front door that is replaced reads settings that may have changed, and the session is what it was all the same. */
static void a_session_keeps_a_plugin_that_is_disabled_until_its_last_window(void) {
    start_held_host_world("session-kept");
    list_plugin_in("n", LAYER_LANGUAGE);
    install_plugin("n", TELLING_MANIFEST("n"));
    enable_plugins(BOTH_ENABLED);
    begin_a_session();
    expect_run_telling(serve_arguments, 2, "n 1", NULL, "the session's first front door");
    enable_plugins(ONLY_A);
    expect_run_telling(serve_arguments, 2, "n 8", NULL, "the next one, once it is disabled");
    enable_plugins(BOTH_ENABLED);
    expect_run_telling(serve_arguments, 2, "n 1", NULL, "the next one, once it is enabled again");
    enable_plugins(ONLY_A);
    begin_a_session();
    expect_run_telling(serve_arguments, 2, "", NULL, "the next session");
    finish_base();
}

/** Requires that these plugins, `a, b`, are told as switched off, and whether the settings were read. */
static void expect_switched_off(const char *expected, int is_read, const char *label) {
    cJSON *refusal = NULL;
    cJSON *told = runtime_session_ask_switched_off(&refusal);
    char text[128] = "";
    const cJSON *id;
    cJSON_ArrayForEach(id, cJSON_GetObjectItemCaseSensitive(told, "ids")) {
        size_t used = strlen(text);
        snprintf(text + used, sizeof text - used, "%s%s", used == 0 ? "" : ", ", id->valuestring);
    }
    CHECK(told != NULL && refusal == NULL);
    check_text(text, expected, label);
    CHECK((text_at(told, "unread") == NULL) == is_read);
    cJSON_Delete(told);
    cJSON_Delete(refusal);
}

/** What the user switches is told to the run that goes on, and settings nobody can read switch nothing. */
static void a_run_tells_what_is_switched_off_while_it_serves(void) {
    start_host_world("switched-off");
    install_plugin("a", TELLING_MANIFEST("a"));
    started_run run = start_one(in_process_arguments, 3);
    weivel_standard_host_outcome outcome = outcome_of(&run, WEIVEL_STANDARD_HOST_ACTIVATED, NULL);
    CHECK(tell_started(&outcome, 1, NULL) == WEIVEL_STATUS_OK);
    expect_switched_off("", 1, "as it began");
    enable_plugins("{\"plugins\": {\"a\": {\"enabled\": false}, \"other\": {\"enabled\": false}}}");
    expect_switched_off("a, other", 1, "switched off");
    expect_session("a 10", NULL, "how it stands");
    write_in(application_home, "config/settings.json", "{\"plugins\": {\"a\": {\"ena");
    expect_switched_off("a, other", 0, "settings cut short after it was switched off");
    expect_session("a 10", NULL, "how it stands with them cut short");
    enable_plugins(ONLY_A);
    expect_switched_off("", 1, "switched on again");
    expect_session("a 1", NULL, "how it stands again");
    write_in(application_home, "config/settings.json", "");
    expect_switched_off("", 0, "settings cut short while it was on");
    expect_session("a 1", NULL, "how it stands meanwhile");
    write_in(portable, "settings.json", "{}");
    enable_plugins("{\"plugins\": {}}");
    expect_switched_off("", 0, "settings that lost every plugin");
    enable_plugins("{\"plugins\": {\"other\": {\"enabled\": true}}}");
    expect_switched_off("a", 1, "named by the settings no more");
    release_run(&run);
    stop_expecting(0, "switched-off");
    finish_base();
}

/**
 * A front door whose launch is killed as it starts is held by nobody, while a window whose launcher gave up, or one that
 * holds another layer, is still open: it serves that session, and what it serves is not what the settings say now.
 */
static void a_front_door_nobody_holds_serves_the_session_of_an_open_window(void) {
    double own = (double)current_process_id();
    runtime_session_place place = {NULL, LOADER, LAYER_LANGUAGE, NULL};
    char holders[96];
    snprintf(holders, sizeof holders, "{\"holders\": [%.0f], \"holderStarts\": [0]}", own);
    start_host_world("session-let-go");
    place.state = state;
    list_plugin_in("n", LAYER_LANGUAGE);
    install_plugin("n", TELLING_MANIFEST("n"));
    enable_plugins(BOTH_ENABLED);
    begin_a_session();
    enable_plugins(ONLY_A);
    CHECK(runtime_note_open_window(&place, own));
    expect_run_telling(serve_arguments, 2, "n 8", NULL, "beside a window noted as open");
    runtime_forget_open_window(&place, own);
    write_in(state, "processes/" LOADER ".far.json", holders);
    expect_run_telling(serve_arguments, 2, "n 8", NULL, "beside a window that holds another layer");
    write_in(state, "processes/" LOADER ".far.json", "{\"holders\": [], \"holderStarts\": []}");
    char *notes = runtime_joined(state, "wire/" LOADER ".windows");
    CHECK(runtime_remove_tree(notes) == SPISOR_OK);
    write_in(state, "wire/" LOADER ".windows", "no folder");
    expect_run_telling(serve_arguments, 2, "n 8", NULL, "while nobody can tell which windows are open");
    CHECK(remove(notes) == 0);
    spisor_memory_release(notes);
    expect_run_telling(serve_arguments, 2, "", NULL, "once none is open");
    finish_base();
}

static void a_session_keeps_a_plugin_one_of_its_front_doors_ran(void) {
    start_held_host_world("session-longer");
    enable_plugins(ONLY_A);
    begin_a_session();
    list_plugin_in("n", LAYER_LANGUAGE);
    install_plugin("n", TELLING_MANIFEST("n"));
    enable_plugins(BOTH_ENABLED);
    expect_run_telling(serve_arguments, 2, "n 1", NULL, "a front door started since runs it");
    enable_plugins(ONLY_A);
    expect_run_telling(serve_arguments, 2, "n 8", NULL, "the next one, once it is disabled again");
    finish_base();
}

static void a_session_whose_list_is_gone_or_broken_tells_nothing(void) {
    start_held_host_world("session-unread");
    enable_plugins(ONLY_A);
    write_in(state, "wire/" LOADER ".plugins", "{\"planned\": {");
    expect_run_telling(serve_arguments, 2, NULL, "gone or cannot be read", "a list cut in half");
    write_in(state, "wire/" LOADER ".plugins", "{}");
    expect_run_telling(serve_arguments, 2, NULL, "gone or cannot be read", "a list without its members");
    char *folder = runtime_joined(state, "wire");
    CHECK(runtime_remove_tree(folder) == SPISOR_OK);
    spisor_memory_release(folder);
    expect_run_telling(serve_arguments, 2, NULL, "gone or cannot be read", "no list");
    finish_base();
}

/** Inside an application its process is the window, which nobody holds. */
static void a_session_inside_its_application_keeps_a_plugin_too(void) {
    start_host_world("session-inside");
    list_plugin_in("n", LAYER_LANGUAGE);
    install_plugin("n", TELLING_MANIFEST("n"));
    enable_plugins(BOTH_ENABLED);
    expect_run_telling(in_process_arguments, 3, "n 1", NULL, "the first host in the process");
    enable_plugins(ONLY_A);
    expect_run_telling(in_process_arguments, 3, "n 8", NULL, "the next one in the process");
    finish_base();
}

/** What a plugin that is not installed provides is unknown, until it is installed or was never part of the session. */
static void a_run_refuses_while_an_enabled_plugin_is_not_installed(void) {
    const char *label = "session-missing";
    start_held_host_world(label);
    list_plugin_in("n", LAYER_LANGUAGE);
    enable_plugins(BOTH_ENABLED);
    begin_a_session();
    expect_run_telling(serve_arguments, 2, NULL, "n is enabled and not installed", label);
    enable_plugins(ONLY_A);
    expect_run_telling(serve_arguments, 2, "", NULL, "one that is disabled and was never installed");
    enable_plugins(BOTH_ENABLED);
    install_plugin("n", TELLING_MANIFEST("n"));
    enable_plugins(ONLY_A);
    expect_run_telling(serve_arguments, 2, "n 8", NULL, "one that is disabled and was installed since");
    finish_base();
}

/** A recorded host whose process died, as a crashed or ended one leaves behind, never ends the next SERVE run. */
static void a_record_naming_a_dead_host_lets_a_serve_run_start_and_keep_ticking(void) {
    child_process dead = start_sleeper();
    weivel_standard_host_outcome outcome;
    started_run run;
    char holders[32];
    kill_child(&dead);
    CHECK(!runtime_process_is_alive((double)dead.pid));
    start_host_world("dead-host");
    snprintf(holders, sizeof holders, "[%d]", (int)current_process_id());
    record_the_host(dead.pid, NOW, holders);
    run = start_one(serve_arguments, 2);
    outcome = outcome_of(&run, WEIVEL_STANDARD_HOST_ACTIVATED, NULL);
    CHECK(tell_started(&outcome, 1, NULL) == WEIVEL_STATUS_OK);
    expect_tick(NOW, NOW + TURN, "a serve run beside a dead host's record");
    expect_tick(NOW + TURN, NOW + 2 * TURN, "its second turn");
    CHECK(holders_alive_at() == (double)(NOW + TURN));
    release_run(&run);
    stop_expecting(0, "a serve run that replaced a dead host");
    finish_base();
    release_child(&dead);
}

/**
 * A recorded host whose stamp is older than three of its checks never ends the next SERVE run, even while a live
 * process holds its pid, as an unrelated process given a dead host's pid would.
 */
static void a_record_naming_a_live_pid_with_a_stale_stamp_lets_a_serve_run_keep_ticking(void) {
    child_process unrelated = start_sleeper();
    weivel_standard_host_outcome outcome;
    started_run run;
    char holders[32];
    CHECK(runtime_process_is_alive((double)unrelated.pid));
    start_host_world("stale-host");
    snprintf(holders, sizeof holders, "[%d]", (int)current_process_id());
    record_the_host(unrelated.pid, NOW - 4 * TURN, holders);
    run = start_one(serve_arguments, 2);
    outcome = outcome_of(&run, WEIVEL_STANDARD_HOST_ACTIVATED, NULL);
    CHECK(tell_started(&outcome, 1, NULL) == WEIVEL_STATUS_OK);
    expect_tick(NOW, NOW + TURN, "a serve run beside a stale host's record");
    expect_tick(NOW + TURN, NOW + 2 * TURN, "its second turn");
    CHECK(holders_alive_at() == (double)(NOW + TURN));
    release_run(&run);
    stop_expecting(0, "a serve run that replaced a stale host");
    finish_base();
    kill_child(&unrelated);
    release_child(&unrelated);
}

static volatile long ended_runs;

static void note_ended_run(void) {
    runtime_atomic_increment(&ended_runs);
}

/** A SERVE run told its plugin was activated, one that ends given LEAVING milliseconds to leave. */
static started_run serving_briefly(const char *label) {
    ended_runs = 0;
    runtime_host_run_leaves_within(LEAVING, note_ended_run);
    return serving(label);
}

static int is_ended_within(double milliseconds) {
    double since = runtime_now_milliseconds();
    while (ended_runs == 0 && runtime_now_milliseconds() - since < milliseconds) {
        runtime_pause_milliseconds(5);
    }
    return ended_runs == 1;
}

/** The loader's one log file of today, or NULL when there is none. */
static char *loader_log_of_today(void) {
    char today[RUNTIME_CATALOG_TIME_SIZE];
    CHECK(runtime_catalog_format_time(runtime_now_milliseconds(), today));
    today[strlen("2023-11-14")] = 0;
    return loader_log_of(today);
}

static void a_run_that_does_not_get_done_leaving_is_ended_without_a_trace(void) {
    const weivel_standard_scopes *scopes = runtime_standard_scope_definition_of();
    weivel_standard_scope scope = WEIVEL_INIT(weivel_standard_scope);
    started_run run = serving_briefly("hangs-leaving");
    cJSON *ready = ready_record();
    CHECK(ready != NULL && run_record_count() == 1);
    cJSON_Delete(ready);
    CHECK(scopes->open(scopes->context, run.plan.plugins[0].manifest, &scope, NULL) == WEIVEL_STATUS_OK);
    record_the_host(current_process_id(), NOW, "[]");
    expect_tick_refused(NOW, "no holder of " LOADER " is alive", "a tick no holder keeps");
    CHECK(is_ended_within(ENDED_ALLOWANCE));
    ready = ready_record();
    CHECK(ready == NULL && run_record_count() == 0);
    cJSON_Delete(ready);
    char *log = loader_log_of_today();
    CHECK(log != NULL && strstr(log, "[WARN] " LOADER " did not end within 10 seconds, so its process is ended: "
                                    "a has not left") != NULL);
    spisor_memory_release(log);
    scopes->release_scope(scopes->context, &scope);
    release_run(&run);
    stop_expecting(0, "a serve run whose plugin hung as it left");
    finish_base();
}

static volatile long is_log_held;

static void hold_the_log(void) {
    while (is_log_held) {
        runtime_pause_milliseconds(5);
    }
}

static void a_log_that_blocks_keeps_no_run_that_does_not_get_done_leaving(void) {
    started_run run = serving_briefly("hangs-leaving-unlogged");
    is_log_held = 1;
    runtime_host_run_holds_last_line(hold_the_log);
    record_the_host(current_process_id(), NOW, "[]");
    expect_tick_refused(NOW, "no holder of " LOADER " is alive", "a tick no holder keeps");
    CHECK(is_ended_within(ENDED_ALLOWANCE));
    is_log_held = 0;
    release_run(&run);
    stop_expecting(0, "a serve run whose log blocked");
    runtime_host_run_holds_last_line(NULL);
    finish_base();
}

/** As its stop hangs after the scopes ended, which is where the log's session is told. */
static void a_run_that_hangs_once_its_scopes_ended_is_logged_too(void) {
    started_run run = serving_briefly("hangs-stopping");
    record_the_host(current_process_id(), NOW, "[]");
    expect_tick_refused(NOW, "no holder of " LOADER " is alive", "a tick no holder keeps");
    runtime_scopes_end();
    CHECK(is_ended_within(ENDED_ALLOWANCE));
    char *log = loader_log_of_today();
    CHECK(log != NULL && strstr(log, "so its process is ended: its plugins left, but it did not") != NULL);
    spisor_memory_release(log);
    release_run(&run);
    stop_expecting(0, "a serve run that hung as it stopped");
    finish_base();
}

static void a_run_that_left_in_time_is_not_ended(void) {
    started_run run = serving_briefly("leaves-in-time");
    record_the_host(current_process_id(), NOW, "[]");
    expect_tick_refused(NOW, "no holder of " LOADER " is alive", "a tick no holder keeps");
    release_run(&run);
    stop_expecting(0, "a serve run that left in time");
    CHECK(!is_ended_within(2 * LEAVING));
    finish_base();
}

/** Its last holder let go and another joined before the run looked, so it never began to leave. */
static void a_run_a_new_holder_takes_back_goes_on(void) {
    started_run run = serving_briefly("taken-back");
    expect_tick(NOW, NOW + TURN, "a held turn");
    record_the_host(current_process_id(), NOW, "[]");
    hold_the_loader();
    expect_tick(NOW + TURN, NOW + 2 * TURN, "a turn after another holder joined");
    CHECK(!is_ended_within(2 * LEAVING));
    expect_tick(NOW + 2 * TURN, NOW + 3 * TURN, "the turn after that");
    release_run(&run);
    stop_expecting(0, "a serve run taken back");
    finish_base();
}

#if defined(_WIN32)
/** @implNote A control event would reach every program on the console, so the test counts one itself. */
static void ask_the_program_to_stop(void) {
    runtime_host_run_hears_stop();
}
#else
static void hear_nothing(int number) {
    (void)number;
}

static void ask_the_program_to_stop(void) {
    CHECK(raise(SIGTERM) == 0);
}
#endif

/** The program hears the terminate signals, as each does before it starts a run. */
static started_run serving_a_program_that_can_be_asked(const char *label) {
#if !defined(_WIN32)
    CHECK(signal(SIGTERM, hear_nothing) != SIG_ERR);
#endif
    return serving_briefly(label);
}

/** The run is told of the request only by its stop, which a plugin that hangs keeps away. */
static void a_run_asked_to_stop_that_does_not_get_done_leaving_is_ended_without_a_trace(void) {
    started_run run = serving_a_program_that_can_be_asked("hangs-asked");
    ask_the_program_to_stop();
    CHECK(is_ended_within(ENDED_ALLOWANCE));
    cJSON *ready = ready_record();
    CHECK(ready == NULL && run_record_count() == 0);
    cJSON_Delete(ready);
    char *log = loader_log_of_today();
    CHECK(log != NULL && strstr(log, "[WARN] " LOADER " did not end within 10 seconds, so its process is ended: ") != NULL);
    spisor_memory_release(log);
    release_run(&run);
    stop_expecting(0, "a serve run asked to stop whose plugin hung");
    finish_base();
}

/** The request comes before there is a run, whose plugin then hangs. */
static void a_run_asked_to_stop_while_it_starts_is_ended_too(void) {
    runtime_host_run_starts_with(ask_the_program_to_stop);
    started_run run = serving_a_program_that_can_be_asked("asked-starting");
    runtime_host_run_starts_with(NULL);
    CHECK(is_ended_within(ENDED_ALLOWANCE));
    char *log = loader_log_of_today();
    CHECK(log != NULL && strstr(log, " did not end within 10 seconds, so its process is ended: ") != NULL);
    spisor_memory_release(log);
    release_run(&run);
    stop_expecting(0, "a serve run asked to stop while it started");
    finish_base();
}

static void a_run_asked_to_stop_that_left_in_time_is_not_ended(void) {
    started_run run = serving_a_program_that_can_be_asked("asked-in-time");
    ask_the_program_to_stop();
    release_run(&run);
    stop_expecting(0, "a serve run asked to stop that left in time");
    CHECK(!is_ended_within(2 * LEAVING));
    finish_base();
}

#if !defined(_WIN32)
static int hears(void (*handler)(int number)) {
    struct sigaction now;
    return sigaction(SIGTERM, NULL, &now) == 0 && now.sa_handler == handler;
}

static volatile long woken;

static void await_one(void *unused) {
    (void)unused;
    runtime_await_stop_signal();
    runtime_atomic_increment(&woken);
}

/** As a program does that closes every file it did not open itself, but for its three streams. */
static void close_every_pipe(int closes_what_writes) {
    struct stat found;
    for (int file = 3; file < 256; file++) {
        int is_pipe = fstat(file, &found) == 0 && S_ISFIFO(found.st_mode);
        if (is_pipe && (closes_what_writes || (fcntl(file, F_GETFL) & O_ACCMODE) == O_RDONLY)) {
            close(file);
        }
    }
}

/** A write to a pipe nobody reads would end this process. */
static void a_signal_that_finds_half_a_pipe_ends_no_program(void) {
    CHECK(signal(SIGTERM, hear_nothing) != SIG_ERR);
    CHECK(runtime_hear_stop_signals());
    close_every_pipe(0);
    CHECK(raise(SIGTERM) == 0);
    runtime_await_stop_signal();
    CHECK(runtime_stop_signals() == 1);
    runtime_forget_stop_signals();
}

/** The end of the only pipe there is that is opened for access. */
static int end_of_the_pipe(int access) {
    struct stat found;
    for (int file = 3; file < 256; file++) {
        if (fstat(file, &found) == 0 && S_ISFIFO(found.st_mode) && (fcntl(file, F_GETFL) & O_ACCMODE) == access) {
            return file;
        }
    }
    return -1;
}

/** The copies wake the wait for the old pipe once another one, which holds a byte, has its place. */
static void a_wait_reads_nothing_of_a_file_that_took_the_place_of_the_pipe(void) {
    runtime_thread waits;
    int other[2];
    char kept = 0;
    close_every_pipe(1);
    CHECK(signal(SIGTERM, hear_nothing) != SIG_ERR);
    CHECK(runtime_hear_stop_signals());
    int place = end_of_the_pipe(O_RDONLY);
    int wakes = end_of_the_pipe(O_WRONLY);
    int reads = dup(place);
    CHECK(place >= 0 && wakes >= 0 && reads >= 0);
    CHECK(pipe(other) == 0 && write(other[1], "k", 1) == 1);
    CHECK(runtime_thread_start(&waits, await_one, NULL));
    runtime_pause_milliseconds(200);
    CHECK(dup2(other[0], place) == place && write(wakes, "", 1) == 1);
    runtime_thread_join(&waits);
    CHECK(fcntl(other[0], F_SETFL, O_NONBLOCK) == 0 && read(other[0], &kept, 1) == 1 && kept == 'k');
    runtime_forget_stop_signals();
    close_every_pipe(1);
}

static void hear_and_stay(int number) {
    CHECK(signal(number, hear_and_stay) != SIG_ERR);
}

/** Whether the program sets it again before the next run or it sets itself again. */
static void a_handler_for_one_signal_is_heard_in_the_next_run_too(void (*handler)(int number)) {
    struct sigaction once;
    memset(&once, 0, sizeof once);
    once.sa_handler = handler;
    once.sa_flags = (int)SA_RESETHAND;
    for (int run = 0; run < 2; run++) {
        CHECK(sigaction(SIGTERM, &once, NULL) == 0);
        CHECK(runtime_hear_stop_signals());
        CHECK(raise(SIGTERM) == 0);
        CHECK(runtime_stop_signals() == 1);
        runtime_forget_stop_signals();
    }
}

/** The child holds the pipe's ends on, so closing them here ends no wait for it. */
static void a_wait_ends_though_a_child_keeps_the_pipe(void) {
    runtime_thread waits;
    int status = 0;
    CHECK(signal(SIGTERM, hear_nothing) != SIG_ERR);
    CHECK(runtime_hear_stop_signals());
    runtime_end_stop_signal_wait();
    runtime_await_stop_signal();
    woken = 0;
    pid_t child = fork();
    if (child == 0) {
        alarm(60);
        for (;;) {
            pause();
        }
    }
    CHECK(child > 0 && runtime_thread_start(&waits, await_one, NULL));
    runtime_pause_milliseconds(100);
    close_every_pipe(1);
    for (int waited = 0; woken == 0 && waited < ENDED_ALLOWANCE; waited += 10) {
        runtime_pause_milliseconds(10);
    }
    CHECK(woken == 1);
    CHECK(kill(child, SIGKILL) == 0 && waitpid(child, &status, 0) == child);
    runtime_thread_join(&waits);
    runtime_forget_stop_signals();
}

/** Its numbers then name other files, to which no signal is written. */
static void a_run_whose_program_closes_its_files_hears_the_request_all_the_same(void) {
    enum { FILES = 4 };
    int files[FILES];
    struct stat written;
    started_run run = serving_a_program_that_can_be_asked("closes-files");
    char path[sizeof portable + sizeof "/reused.txt"];
    snprintf(path, sizeof path, "%s/reused.txt", portable);
    close_every_pipe(1);
    for (int index = 0; index < FILES; index++) {
        files[index] = open(path, O_RDWR | O_CREAT | O_APPEND, 0600);
        CHECK(files[index] >= 0);
    }
    clock_t used = clock();
    runtime_pause_milliseconds(LEAVING);
    CHECK((double)(clock() - used) * 1000.0 / CLOCKS_PER_SEC < LEAVING / 2);
    ask_the_program_to_stop();
    CHECK(is_ended_within(ENDED_ALLOWANCE));
    CHECK(fstat(files[0], &written) == 0 && written.st_size == 0);
    for (int index = 0; index < FILES; index++) {
        close(files[index]);
    }
    release_run(&run);
    stop_expecting(0, "a serve run whose program closed its files");
    finish_base();
}

/** The child runs on without exec, so it has what the parent waits with. A wait nothing ends lasts a second. */
static void a_child_that_hears_for_itself_wakes_no_one_else(void) {
    int status = 0;
    CHECK(signal(SIGTERM, hear_nothing) != SIG_ERR);
    CHECK(runtime_hear_stop_signals());
    runtime_end_stop_signal_wait();
    runtime_await_stop_signal();
    pid_t child = fork();
    if (child == 0) {
        alarm(60);
        CHECK(signal(SIGTERM, hear_nothing) != SIG_ERR);
        int is_heard = runtime_hear_stop_signals() && raise(SIGTERM) == 0;
        runtime_await_stop_signal();
        runtime_end_stop_signal_wait();
        _exit(is_heard && runtime_stop_signals() == 1 ? 0 : 1);
    }
    CHECK(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    double since = runtime_clock_milliseconds();
    runtime_await_stop_signal();
    CHECK(runtime_clock_milliseconds() - since > 500.0);
    CHECK(runtime_stop_signals() == 0);
    runtime_forget_stop_signals();
}

static void a_start_that_is_refused_hands_the_signal_back(void) {
    CHECK(signal(SIGTERM, hear_nothing) != SIG_ERR);
    start_held_host_world("refused-hands-back");
    write_loader_standard("{\"plugins\": [\"z\"]}");
    started_run run = start_with(serve_arguments, 2);
    CHECK(run.status == WEIVEL_STATUS_REFUSED);
    CHECK(hears(hear_nothing));
    release_run(&run);
    finish_base();
}

/** @implNote The flag of the handler with three arguments may stand beside SIG_IGN, which is no address to call. */
static void a_signal_the_program_ignores_stays_ignored(void) {
    struct sigaction ignored;
    memset(&ignored, 0, sizeof ignored);
    ignored.sa_handler = SIG_IGN;
    ignored.sa_flags = SA_SIGINFO;
    CHECK(sigaction(SIGTERM, &ignored, NULL) == 0);
    started_run run = serving_briefly("ignores");
    CHECK(raise(SIGTERM) == 0);
    CHECK(!is_ended_within(2 * LEAVING));
    release_run(&run);
    stop_expecting(0, "a serve run whose program ignores the signal");
    CHECK(hears(SIG_IGN));
    finish_base();
}

static volatile sig_atomic_t taken_signals;

static void take_signal(int number) {
    (void)number;
    taken_signals++;
}

/** While the program's own thread holds a signal back it waits for that thread, as no thread of the run takes it. */
static void a_run_takes_no_signal_of_the_programs(void) {
    sigset_t held;
    sigset_t before;
    sigset_t waiting;
    taken_signals = 0;
    CHECK(signal(SIGUSR1, take_signal) != SIG_ERR);
    started_run run = serving_briefly("beside-signals");
    sigemptyset(&held);
    sigaddset(&held, SIGUSR1);
    CHECK(pthread_sigmask(SIG_BLOCK, &held, &before) == 0);
    CHECK(kill(getpid(), SIGUSR1) == 0);
    runtime_pause_milliseconds(200);
    CHECK(taken_signals == 0);
    CHECK(sigpending(&waiting) == 0 && sigismember(&waiting, SIGUSR1) == 1);
    CHECK(pthread_sigmask(SIG_SETMASK, &before, NULL) == 0);
    CHECK(taken_signals == 1);
    release_run(&run);
    stop_expecting(0, "a serve run beside a program that waits for signals");
    finish_base();
}

static void a_run_that_left_hands_the_signal_back(void) {
    started_run run = serving_a_program_that_can_be_asked("hands-back");
    release_run(&run);
    stop_expecting(0, "a serve run that left");
    CHECK(hears(hear_nothing));
    finish_base();
}
#endif

/** Its end would be the application's, whatever its plugins do. */
static void a_run_inside_an_application_never_ends_it(void) {
    ended_runs = 0;
    runtime_host_run_leaves_within(LEAVING, note_ended_run);
    start_host_world("inside-leaving");
    started_run run = start_one(in_process_arguments, 3);
    weivel_standard_host_outcome outcome = outcome_of(&run, WEIVEL_STANDARD_HOST_ACTIVATED, NULL);
    CHECK(tell_started(&outcome, 1, NULL) == WEIVEL_STATUS_OK);
    CHECK(tell_started(&outcome, 1, NULL) == WEIVEL_STATUS_REFUSED);
    CHECK(!is_ended_within(2 * LEAVING));
    release_run(&run);
    stop_expecting(1, "a failed in-process run");
    finish_base();
}

int main(void) {
    spisor_json_use_library_allocator();
    a_serve_run_started_publishes_that_it_is_ready();
    a_front_door_serve_run_publishes_its_applications_variables();
    a_front_door_whose_port_is_taken_gets_a_free_one();
    a_front_door_waits_for_a_port_that_is_being_let_go();
    a_front_door_with_no_port_to_hand_publishes_a_refusal();
    a_proxy_the_standard_cannot_describe_publishes_a_refusal_naming_the_member();
    a_serve_start_whose_required_front_door_is_not_installed_is_refused();
    a_proxy_with_no_front_door_to_read_publishes_a_refusal();
    a_front_door_port_setting_that_is_not_set_publishes_a_refusal();
    a_front_door_whose_manifest_cannot_be_read_publishes_a_refusal();
    a_front_door_hands_the_standard_its_start_read();
    a_front_door_whose_version_in_use_is_damaged_refuses_the_start();
    a_front_door_port_is_never_one_its_plugin_wrote();
    a_front_door_placeholder_the_user_changes_is_the_one_its_application_is_handed();
    a_front_door_with_no_placeholder_to_hand_publishes_a_refusal();
    a_front_door_placeholder_no_header_can_carry_whole_publishes_a_refusal();
    a_front_door_that_asks_for_the_sessions_secret_alone_is_told_it();
    a_front_door_that_asks_for_no_secret_is_told_none();
    a_launch_hands_the_models_the_stored_map_assigns_under_the_names_its_standard_declares();
    a_launch_answers_every_model_of_the_stored_map_once();
    a_slot_holding_the_own_login_hands_no_model();
    the_model_for_what_nobody_mapped_is_the_defaults_else_the_first_mapped_tiers();
    a_launch_with_no_stored_map_or_no_model_variables_hands_no_models();
    a_launch_notes_that_models_were_chosen_and_says_when_they_are_gone();
    a_launch_says_that_a_shared_map_applies_in_place_of_a_lost_own_one();
    a_launch_skips_each_fault_of_the_stored_map_with_a_warning();
    a_launch_whose_front_door_declares_no_model_map_is_refused();
    a_map_edited_while_the_front_door_serves_reaches_the_next_launch();
    a_layer_not_holding_the_front_door_publishes_an_empty_environment();
    in_process_runs_serve_beside_another_host_and_leave_the_loaders_records_alone();
    a_run_tells_of_its_plugin(WEIVEL_STANDARD_HOST_ACTIVATED, NULL, "a 1", "session-serves");
    a_run_tells_of_its_plugin(WEIVEL_STANDARD_HOST_FAILED, "no key", "a 7", "session-failed");
    a_front_door_nobody_holds_serves_the_session_of_an_open_window();
    a_session_keeps_a_plugin_that_is_disabled_until_its_last_window();
    a_run_tells_what_is_switched_off_while_it_serves();
    a_session_keeps_a_plugin_one_of_its_front_doors_ran();
    a_session_whose_list_is_gone_or_broken_tells_nothing();
    a_session_inside_its_application_keeps_a_plugin_too();
    a_run_refuses_while_an_enabled_plugin_is_not_installed();
    an_in_process_run_checks_for_no_update();
    a_record_naming_a_dead_host_lets_a_serve_run_start_and_keep_ticking();
    a_record_naming_a_live_pid_with_a_stale_stamp_lets_a_serve_run_keep_ticking();
    a_refused_in_process_start_leaves_the_ready_record_alone();
    a_plugin_not_activated_publishes_a_refusal_naming_it(
        WEIVEL_STANDARD_HOST_REFUSED, WEIVEL_STANDARD_HOST_ACTIVATED, "its scope was refused",
        "a is enabled but did not start: its scope was refused", "fix or disable a", "a refused plugin");
    a_plugin_not_activated_publishes_a_refusal_naming_it(
        WEIVEL_STANDARD_HOST_FAILED, WEIVEL_STANDARD_HOST_ACTIVATED, NULL,
        "a is enabled but did not start: it is not running", "fix or disable a", "a plugin that failed with no detail");
    a_plugin_not_activated_publishes_a_refusal_naming_it(
        WEIVEL_STANDARD_HOST_ACTIVATED, WEIVEL_STANDARD_HOST_FAILED, "it threw",
        "b is enabled but did not start: it threw", "fix or disable b", "a later plugin that failed");
    an_action_runs_on_when_another_plugin_was_not_activated();
    outcomes_that_are_not_the_plans_are_malformed();
    a_second_started_is_refused_and_fails_the_run();
    an_action_answers_its_exit_code_as_it_ended();
    an_action_writes_its_result_or_why_it_failed_as_json_to_the_path_it_was_given();
    an_action_takes_its_secret_from_standard_input_and_tells_its_name_alone();
    an_action_starts_with_no_secret_from_its_command_line_or_from_nowhere();
    an_action_writes_no_result_over_anything_already_at_its_path();
    an_action_writes_no_result_through_a_results_folder_that_is_a_link();
    an_action_writes_no_result_through_a_dangling_link_at_its_path();
    finished_is_refused_in_a_serve_run_and_before_started();
    a_tick_acts_on_each_timer_when_it_is_due();
    a_check_no_thread_starts_for_is_left_to_the_next();
    a_late_tick_runs_each_timer_once();
    a_tick_at_the_epoch_reads_no_clock();
    a_tick_far_behind_the_clock_keeps_its_run_alive_through_its_check();
    a_serve_run_no_holder_keeps_ends_with_exit_code_zero();
    failed_prunes_end_the_run_only_once_enough_fail_in_a_row();
    a_now_no_check_can_carry_fails_the_run();
    a_run_that_does_not_get_done_leaving_is_ended_without_a_trace();
    a_log_that_blocks_keeps_no_run_that_does_not_get_done_leaving();
    a_run_that_hangs_once_its_scopes_ended_is_logged_too();
    a_run_that_left_in_time_is_not_ended();
    a_run_asked_to_stop_that_does_not_get_done_leaving_is_ended_without_a_trace();
    a_run_asked_to_stop_while_it_starts_is_ended_too();
    a_run_asked_to_stop_that_left_in_time_is_not_ended();
#if !defined(_WIN32)
    a_run_that_left_hands_the_signal_back();
    a_wait_ends_though_a_child_keeps_the_pipe();
    a_wait_reads_nothing_of_a_file_that_took_the_place_of_the_pipe();
    a_run_whose_program_closes_its_files_hears_the_request_all_the_same();
    a_handler_for_one_signal_is_heard_in_the_next_run_too(hear_nothing);
    a_handler_for_one_signal_is_heard_in_the_next_run_too(hear_and_stay);
    a_child_that_hears_for_itself_wakes_no_one_else();
    a_run_takes_no_signal_of_the_programs();
    a_start_that_is_refused_hands_the_signal_back();
    a_signal_the_program_ignores_stays_ignored();
    a_signal_that_finds_half_a_pipe_ends_no_program();
#endif
    a_run_a_new_holder_takes_back_goes_on();
    a_run_inside_an_application_never_ends_it();
    return summary_with_links("host_progress_test");
}
