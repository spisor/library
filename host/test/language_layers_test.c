#include "c_plugin_fixture.h"
#include "directory_listing.h"
#include "native_host_fixture.h"
#include "old_starter.h"
#include "runtime/hosts.h"
#include "runtime/processes.h"

#if defined(_WIN32)
#include <process.h>
#define current_process_id() _getpid()
#else
#include <unistd.h>
#define current_process_id() getpid()
#endif

#define FRONT_DOOR_PLUGIN "compiled-one"
#define SERVING_PLUGIN "serving-one"
#define SECOND_PLUGIN "compiled-two"
#define LATE_PLUGIN "compiled-late"
#define FRONT_DOOR_LANGUAGE "c"
#define SECOND_LANGUAGE "fixture-two"
#define TYPESCRIPT_IDENTITY LOADER_ID ".typescript"
#define SECOND_IDENTITY LOADER_ID "." SECOND_LANGUAGE
/** runtime's own interval between a run's prunes, after which a C layer that lost its holders ends. */
#define RUNTIME_PRUNE_MILLISECONDS 5000
#define GREET_ACTION ", \"actions\": {\"greet\": {\"call\": {\"service\": \"%s:greeter\", \"method\": \"greet\", " \
                     "\"argument\": {\"name\": \"world\"}}}, " \
                     "\"greet-secretly\": {\"call\": {\"service\": \"%s:greeter\", \"method\": \"greet\"}, " \
                     "\"inputs\": {\"name\": {\"type\": \"secret\"}, \"loud\": {\"type\": \"text\"}}}}"
#define SECRET "sk-not-a-real-key-0123456789"

/** The C fixture plugin as id in language providing `<id>:greeter`, and the action greet calling it when it greets. */
static void list_greeting_plugin(host_world *world, const char *id, const char *language, int greets) {
    char actions[512] = "";
    if (greets) {
        snprintf(actions, sizeof actions, GREET_ACTION, id, id);
    }
    list_c_plugin(world, id, language, "greeter", "[]", actions);
}

/**
 * A loader requiring FRONT_DOOR_PLUGIN, so the c layer holds the front door, with SERVING_PLUGIN beside it, which
 * declares no action, SECOND_PLUGIN in fixture-two and SESSION_PLUGIN in TypeScript: c's host the c-host bundle the
 * build staged, fixture-two's the same program staged again, each installed by install.
 */
static void install_language_world(host_world *world, const char *label) {
    start_world_at(world, "language-layers", label);
    install_fake_application(world);
    install_base *base = &world->base;
    list_native_spisor_host(base, "1.0.0");
    char *runtime_folder = runtime_joined(STAGED_BUNDLES_PATH, "runtime");
    list_runtime_staged_in(base, runtime_folder);
    spisor_memory_release(runtime_folder);
    list_loader_requiring(base, LOADER_ID, "1.0.0", application_json(APPLICATION_ID, APPLICATION_ID, "{\"fake\": \"fixture-pkg\"}"),
                          "[]", 0, "[]", "[\"" FRONT_DOOR_PLUGIN "\"]");
    list_greeting_plugin(world, FRONT_DOOR_PLUGIN, FRONT_DOOR_LANGUAGE, 1);
    list_greeting_plugin(world, SERVING_PLUGIN, FRONT_DOOR_LANGUAGE, 0);
    list_greeting_plugin(world, SECOND_PLUGIN, SECOND_LANGUAGE, 1);
    list_plugin(base, SESSION_PLUGIN, "1.0.0", "typescript");
    list_file(base, catalog_item(base, "forebay-library", "library", NULL, "0.1.2"), "forebay-library", "0.1.2",
              "package.json", "{\"version\": \"0.1.2\"}", 1);
    list_staged_c_host(base);
    list_c_host_program_as(world, SECOND_LANGUAGE);
    char *typescript_folder = runtime_joined(STAGED_LANGUAGE_HOSTS_PATH, "typescript-host");
    list_language_host_staged_in(base, "typescript", "javascript", typescript_folder);
    spisor_memory_release(typescript_folder);
    write_catalog(base);
    char *node = install_fake_node(world);
    char path[4096];
    snprintf(path, sizeof path, "%s" PATH_SEPARATOR "%s", world->bin, node);
    const char *plugins[] = {"--plugin", SERVING_PLUGIN, "--plugin", SECOND_PLUGIN, "--plugin", SESSION_PLUGIN, NULL};
    CHECK(world_install(world, plugins, path) == 0);
    spisor_memory_release(node);
    world->front_door_language = FRONT_DOOR_LANGUAGE;
    world->slow_plugin = FRONT_DOOR_PLUGIN;
}

/** Each native layer runs the program its own language's host item installed, never another language's. */
static void expect_each_layer_runs_its_own_item(const host_world *world, long front, long second) {
    char *c_host_folder = runtime_joined(STAGED_BUNDLES_PATH, "c-host");
    char *c_host_version = staged_version(c_host_folder);
    expect_runs_program_of(front, "c-host", c_host_version, "the front door's layer");
    char *second_folder = runtime_joined(world->base.root, "staged/" SECOND_LANGUAGE "-host");
    char *second_version = staged_version(second_folder);
    expect_runs_program_of(second, SECOND_LANGUAGE "-host", second_version, "the second language's layer");
    spisor_memory_release(second_version);
    spisor_memory_release(second_folder);
    spisor_memory_release(c_host_version);
    spisor_memory_release(c_host_folder);
}

/** Where part first stands in text, or -1 when it does not. */
static long place_in(const char *text, const char *part) {
    const char *found = text == NULL ? NULL : strstr(text, part);
    return found == NULL ? -1 : (long)(found - text);
}

/** How many lines of the activations file begin with "<plugin> ". */
static int activations_of(const host_world *world, const char *plugin) {
    char *text = text_in(world->activations, "");
    char start[128];
    snprintf(start, sizeof start, "%s ", plugin);
    int count = 0;
    for (const char *line = text; line != NULL && *line != 0;) {
        count += strncmp(line, start, strlen(start)) == 0;
        const char *end = strchr(line, '\n');
        line = end == NULL ? NULL : end + 1;
    }
    spisor_memory_release(text);
    return count;
}

static void expect_activated_in(const host_world *world, const char *plugin, long pid, const char *label) {
    char line[128];
    snprintf(line, sizeof line, "%s %ld\n", plugin, pid);
    char *text = await_activations_holding(world, line);
    expect_contains(text, line, label);
    spisor_memory_release(text);
}

/** Whether the loader's runs folder holds a run record written by pid, as `<pid>.<time>-<number>.json`. */
static int has_run_record_of(const host_world *world, long pid) {
    char *folder = runtime_joined(world->base.state, "bundles/runs/" LOADER_ID);
    char start[32];
    snprintf(start, sizeof start, "%ld.", pid);
    spisor_directory_listing listing;
    int found = 0;
    if (spisor_list_directory(folder, &listing) == SPISOR_OK) {
        for (size_t index = 0; index < listing.count; index++) {
            found |= strncmp(listing.entries[index].name, start, strlen(start)) == 0;
        }
        spisor_free_directory_listing(&listing);
    }
    spisor_memory_release(folder);
    return found;
}

/** Runs spisor-host action for the loader's plugin's greet with no input; the line it printed, freed. */
static char *greeted_by(host_world *world, const char *plugin) {
    program run;
    int code = run_action(world, &run, plugin, "greet");
    if (code != 0) {
        fprintf(stderr, "action %s answered %d: %s\n%s\n", plugin, code, run.out, run.err);
        check_failures++;
    }
    char *printed = copy_text(run.out == NULL ? "" : run.out);
    printed[strcspn(printed, "\r\n")] = 0;
    program_free(&run);
    return printed;
}

/**
 * The second language's plugin activates before the front door's slow one finished activating (the world's slow plugin
 * is held back two seconds): launch starts each later layer once the earlier one published that its run is planned,
 * not once it is ready, so a front door importing from a later layer can wait in its start for that layer to listen.
 */
static void expect_second_layer_started_once_the_front_door_was_planned(const host_world *world) {
    char *activations = await_activations_holding(world, FRONT_DOOR_PLUGIN " ");
    long front = place_in(activations, FRONT_DOOR_PLUGIN " ");
    long second = place_in(activations, SECOND_PLUGIN " ");
    if (front < 0 || second < 0 || second > front) {
        fprintf(stderr, "the second layer waited for the front door's to be ready:\n%s\n",
                activations == NULL ? "(none)" : activations);
        check_failures++;
    }
    spisor_memory_release(activations);
}

static void expect_no_secret(const char *text, const char *where) {
    if (text != NULL && strstr(text, SECRET) != NULL) {
        fprintf(stderr, "%s shows the secret: %s\n", where, text);
        check_failures++;
    }
}

static int file_holds(const char *path, const char *part) {
    size_t length = 0;
    size_t part_length = strlen(part);
    uint8_t *bytes = spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    int held = 0;
    for (size_t at = 0; bytes != NULL && !held && at + part_length <= length; at++) {
        held = memcmp(bytes + at, part, part_length) == 0;
    }
    spisor_memory_release(bytes);
    return held;
}

/** No file below folder, at any depth, holds the secret. */
static void expect_no_secret_below(const char *folder) {
    spisor_directory_listing listing;
    if (spisor_list_directory(folder, &listing) != SPISOR_OK) {
        return;
    }
    for (size_t index = 0; index < listing.count; index++) {
        char *path = runtime_joined(folder, listing.entries[index].name);
        if (listing.entries[index].is_directory) {
            expect_no_secret_below(path);
        } else if (file_holds(path, SECRET)) {
            fprintf(stderr, "%s holds the secret\n", path);
            check_failures++;
        }
        spisor_memory_release(path);
    }
    spisor_free_directory_listing(&listing);
}

/** The secret reaches the plugin the real C host runs, and no command line, refusal or stream but the action's own answer. */
static void hands_a_secret_to_the_plugin_from_standard_input_and_refuses_it_as_name_equals_value(host_world *world) {
    const char *arguments[] = {"action", LOADER_ID, SECOND_PLUGIN, "greet-secretly", "--input", "loud=no", NULL};
    write_in(world->base.root, "secret.txt", SECRET "\r\n");
    char *input = runtime_joined(world->base.root, "secret.txt");
    program run;
    CHECK(world_run_reading(world, &run, arguments, input) == 0);
    expect_contains(run.out, "\"hello, " SECRET ", from " SECOND_PLUGIN "\"", "the plugin was handed the secret");
    expect_no_secret(run.err, "standard error");
    program_free(&run);
    expect_no_secret_below(world->base.state);
    expect_no_secret_below(world->base.portable);
    expect_no_secret_below(world->base.cache);
    expect_no_secret_below(world->base.user);
    const char *typed[] = {"action", LOADER_ID, SECOND_PLUGIN, "greet-secretly", "--input", "name=" SECRET, NULL};
    CHECK(world_run_reading(world, &run, typed, input) == 1);
    expect_contains(run.err, "the input name of " SECOND_PLUGIN "'s greet-secretly is a secret", "refused on the command line");
    expect_contains(run.err, "standard input", "with the way that works");
    expect_no_secret(run.err, "the refusal");
    check_text(run.out, "", "nothing ran");
    program_free(&run);
    const char *incomplete[] = {"action", LOADER_ID, SECOND_PLUGIN, "greet-secretly", NULL};
    CHECK(world_run_reading(world, &run, incomplete, input) == 1);
    expect_contains(run.err, SECOND_PLUGIN "'s greet-secretly needs the input loud", "the missing text input named");
    expect_contains(run.err, "--input loud=", "with how to give it");
    CHECK(run.err != NULL && strstr(run.err, "reading the secret") == NULL);
    program_free(&run);
    const char *unanswered[] = {"action", LOADER_ID, SECOND_PLUGIN, "greet-secretly", "--input", "loud=no", NULL};
    CHECK(world_run(world, &run, unanswered, NULL) == 1);
    expect_contains(run.err, "standard input gave nothing for the secret name", "no secret given");
    program_free(&run);
    spisor_memory_release(input);
}

/** Greets with one input that greet, which declares none, is given by name; whether stderr warns of it. */
static int is_warned_of(host_world *world, const char *pair) {
    const char *arguments[] = {"action", LOADER_ID, SECOND_PLUGIN, "greet", "--input", pair, NULL};
    program run;
    CHECK(world_run(world, &run, arguments, NULL) == 0);
    expect_no_secret(run.err, "the warning");
    int warned = run.err != NULL && strstr(run.err, "stood on the command line") != NULL;
    program_free(&run);
    return warned;
}

static void warns_of_a_value_that_looks_like_a_secret_where_none_is_declared(host_world *world) {
    CHECK(is_warned_of(world, "key=" SECRET));
    CHECK(is_warned_of(world, "accessToken=" SECRET));
    CHECK(is_warned_of(world, "PASSWORD=" SECRET));
    CHECK(!is_warned_of(world, "name=you"));
    CHECK(!is_warned_of(world, "keyboard=german"));
}

#if defined(_WIN32)
/** Nothing but the open session's own processes runs until the starter is there again. */
static void a_running_layer_puts_the_starter_back(host_world *world) {
    leave_no_starter(world);
    char *starter = starter_path_of(world);
    double since = runtime_now_milliseconds();
    while (spisor_probe_file(starter) != SPISOR_FILE_PRESENT &&
           runtime_now_milliseconds() - since < 2 * RUNTIME_PRUNE_MILLISECONDS + STOP_ALLOWANCE) {
        runtime_pause_milliseconds(50);
    }
    CHECK(is_starter(world, SPISOR_BOOT_PATH));
    program run;
    const char *arguments[] = {"spisor-host", "status", NULL};
    CHECK(run_starter(world, &run, arguments) == 0);
    program_free(&run);
    spisor_memory_release(starter);
}
#endif

static void starts_a_layer_per_language_once_the_one_before_is_planned_and_runs_actions_beside_the_live_session(void) {
    host_world world;
    install_language_world(&world, "three-layers");
    program launcher;
    const char *passed[] = {"layers", "0", NULL};
    launch(&world, &launcher, passed, NULL);
    cJSON *started = await_application(&world, "layers");
    long front = await_holders(&world, LOADER_ID, 2);
    long second = await_holders(&world, SECOND_IDENTITY, 2);
    long typescript = await_holders(&world, TYPESCRIPT_IDENTITY, 2);
    CHECK(front != second && front != typescript && second != typescript);
    expect_each_layer_runs_its_own_item(&world, front, second);
    char *starts = await_starts_holding(&world, " typescript " LOADER_ID);
    expect_contains(starts, "typescript-host", "the TypeScript layer from its own item");
    expect_second_layer_started_once_the_front_door_was_planned(&world);
    CHECK(has_run_record_of(&world, front));
    CHECK(has_run_record_of(&world, second));
    expect_activated_in(&world, FRONT_DOOR_PLUGIN, front, "the front door's plugin in its layer");
    expect_activated_in(&world, SERVING_PLUGIN, front, "the serving plugin beside it");
    expect_activated_in(&world, SECOND_PLUGIN, second, "the second language's plugin in its own layer");

    char *greeted = greeted_by(&world, FRONT_DOOR_PLUGIN);
    check_text(greeted, "\"hello, world, from " FRONT_DOOR_PLUGIN "\"", "the front door's action result");
    CHECK(activations_of(&world, FRONT_DOOR_PLUGIN) == 2);
    CHECK(activations_of(&world, SERVING_PLUGIN) == 1);
    CHECK(runtime_process_is_alive((double)front));
    expect_holders(&world, LOADER_ID, launcher.child.pid, started_pid(started), "the live session still held");
    spisor_memory_release(greeted);
    greeted = greeted_by(&world, SECOND_PLUGIN);
    check_text(greeted, "\"hello, world, from " SECOND_PLUGIN "\"", "the second language's action result");
    CHECK(activations_of(&world, SECOND_PLUGIN) == 2);
    hands_a_secret_to_the_plugin_from_standard_input_and_refuses_it_as_name_equals_value(&world);
    warns_of_a_value_that_looks_like_a_secret_where_none_is_declared(&world);

#if defined(_WIN32)
    a_running_layer_puts_the_starter_back(&world);
#endif
    release_application(&world, "layers");
    CHECK(program_finish(&launcher, 30000) == 0);
    CHECK(gone_within(front, RUNTIME_PRUNE_MILLISECONDS * 2 + STOP_ALLOWANCE));
    CHECK(gone_within(second, RUNTIME_PRUNE_MILLISECONDS * 2 + STOP_ALLOWANCE));
    CHECK(gone_within(typescript, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(front);
    stop_if_alive(second);
    stop_if_alive(typescript);
    spisor_memory_release(greeted);
    spisor_memory_release(starts);
    cJSON_Delete(started);
    program_free(&launcher);
    finish_world(&world);
}

/** Runs spisor-host action for LATE_PLUGIN's greet with an input, as a login or a key is given. */
static void expect_late_plugin_greets(host_world *world, const char *name) {
    char input[64];
    char expected[128];
    program run;
    snprintf(input, sizeof input, "name=%s", name);
    snprintf(expected, sizeof expected, "hello, %s, from " LATE_PLUGIN, name);
    const char *command[] = {"action", LOADER_ID, LATE_PLUGIN, "greet", "--input", input, NULL};
    CHECK(world_run(world, &run, command, NULL) == 0);
    expect_contains(run.out, expected, "the action of a plugin installed since");
    program_free(&run);
}

static void expect_late_plugin_refused(host_world *world, const char *label) {
    program run;
    CHECK(run_action(world, &run, LATE_PLUGIN, "greet") == 1);
    expect_contains(run.err, LATE_PLUGIN " is not among the plugins", label);
    program_free(&run);
}

/** Its action runs beside the open window, whose layers go on without it until the next one opens. */
static void a_plugin_installed_beside_an_open_window_runs_its_actions_at_once(void) {
    host_world world;
    install_language_world(&world, "installed-since");
    world.slow_plugin = NULL;
    program launcher;
    program next;
    const char *passed[] = {"open", "0", NULL};
    const char *passed_next[] = {"next", "0", NULL};
    const char *late[] = {"--plugin", LATE_PLUGIN, NULL};
    launch(&world, &launcher, passed, NULL);
    cJSON *started = await_application(&world, "open");
    long front = await_holders(&world, LOADER_ID, 2);
    long second = await_holders(&world, SECOND_IDENTITY, 2);
    long typescript = await_holders(&world, TYPESCRIPT_IDENTITY, 2);
    list_greeting_plugin(&world, LATE_PLUGIN, FRONT_DOOR_LANGUAGE, 1);
    write_catalog(&world.base);
    expect_late_plugin_refused(&world, "before it is installed");
    char *node = install_fake_node(&world);
    char path[4096];
    snprintf(path, sizeof path, "%s" PATH_SEPARATOR "%s", world.bin, node);
    CHECK(world_install(&world, late, path) == 0);
    spisor_memory_release(node);
    char *references = text_in(world.base.state, "bundles/" LOADER_ID ".json");
    expect_late_plugin_greets(&world, "key-one");
    CHECK(activations_of(&world, LATE_PLUGIN) == 1);
    char *kept = text_in(world.base.state, "bundles/" LOADER_ID ".json");
    check_text(kept, references, "the action records nothing for the session");
    CHECK(runtime_process_is_alive((double)front) && runtime_process_is_alive((double)second));
    release_application(&world, "open");
    CHECK(program_finish(&launcher, 30000) == 0);
    CHECK(gone_within(front, RUNTIME_PRUNE_MILLISECONDS * 2 + STOP_ALLOWANCE));
    CHECK(gone_within(second, RUNTIME_PRUNE_MILLISECONDS * 2 + STOP_ALLOWANCE));
    CHECK(gone_within(typescript, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    launch(&world, &next, passed_next, NULL);
    cJSON *started_next = await_application(&world, "next");
    front = await_holders(&world, LOADER_ID, 2);
    second = await_holders(&world, SECOND_IDENTITY, 2);
    typescript = await_holders(&world, TYPESCRIPT_IDENTITY, 2);
    expect_activated_in(&world, LATE_PLUGIN, front, "the next window serves it");
    release_application(&world, "next");
    CHECK(program_finish(&next, 30000) == 0);
    CHECK(gone_within(front, RUNTIME_PRUNE_MILLISECONDS * 2 + STOP_ALLOWANCE));
    CHECK(gone_within(second, RUNTIME_PRUNE_MILLISECONDS * 2 + STOP_ALLOWANCE));
    CHECK(gone_within(typescript, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(front);
    stop_if_alive(second);
    stop_if_alive(typescript);
    spisor_memory_release(kept);
    spisor_memory_release(references);
    cJSON_Delete(started_next);
    cJSON_Delete(started);
    program_free(&next);
    program_free(&launcher);
    finish_world(&world);
}

#define NATIVE_DOOR_PORT 43127
#define NATIVE_DOOR_ADDRESS "http://127.0.0.1:43127"
#define NATIVE_SECOND_IDENTITY QUILL_ID "." SECOND_LANGUAGE

/** The variables of environment, borrowed from it, their count at count; freed with spisor_memory_release. */
static runtime_variable *variables_of(const cJSON *environment, size_t *count) {
    runtime_variable *variables = spisor_memory_allocate_zeroed((size_t)cJSON_GetArraySize(environment) + 1,
                                                                sizeof *variables);
    const cJSON *variable;
    cJSON_ArrayForEach(variable, environment) {
        variables[*count].name = variable->string;
        variables[(*count)++].value = variable->valuestring;
    }
    return variables;
}

/** Registers the installed native host as its program does once it found its application, which the fake one never does. */
static void register_native_host(host_world *world) {
    const runtime_hosts_definition *hosts = runtime_hosts_definition_of();
    runtime_registry_provenance origin = SPISOR_INIT(runtime_registry_provenance);
    runtime_registration registration = SPISOR_INIT(runtime_registration);
    runtime_hosts_register_argument argument = SPISOR_INIT(runtime_hosts_register_argument);
    runtime_install_register_loader_answer answer = SPISOR_INIT(runtime_install_register_loader_answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    cJSON *environment = world_environment(world);
    runtime_variable *variables = variables_of(environment, &argument.environment_count);
    origin.method = origin.os = origin.architecture = "test";
    origin.version = registration.version = "1.0.0";
    origin.location = registration.home = world->base.root;
    origin.installed_at = "2026-11-02T10:00:00Z";
    registration.id = QUILL_ID;
    registration.provenance = &origin;
    argument.registration = &registration;
    argument.environment = variables;
    argument.portable = world->base.portable;
    argument.state = world->base.state;
    argument.cache = world->base.cache;
    if (hosts->register_host(hosts->context, &argument, &answer, &refusal) != SPISOR_OK) {
        fprintf(stderr, "%s: %s\n", QUILL_ID, refusal.detail == NULL ? "not registered" : refusal.detail);
        check_failures++;
    }
    hosts->release_register_answer(hosts->context, &answer);
    hosts->release_refusal(hosts->context, &refusal);
    spisor_memory_release(variables);
    cJSON_Delete(environment);
}

/**
 * A native host whose front door is FRONT_DOOR_PLUGIN in c and that says of itself nothing but `members` beside it,
 * installed with SECOND_PLUGIN in fixture-two enabled where it requires that, and no host.json with a standard anywhere.
 */
static void install_native_language_world(host_world *world, const char *label, const char *members) {
    char says[256];
    char listens[128];
    start_world_at(world, "language-layers", label);
    install_base *base = &world->base;
    list_native_spisor_host(base, "1.0.0");
    char *runtime_folder = runtime_joined(STAGED_BUNDLES_PATH, "runtime");
    list_runtime_staged_in(base, runtime_folder);
    spisor_memory_release(runtime_folder);
    snprintf(says, sizeof says, "\"frontDoor\": \"" FRONT_DOOR_PLUGIN "\"%s", members);
    list_native_host(base, QUILL_ID, "1.0.0", QUILL_LABEL, says);
    snprintf(listens, sizeof listens, ", \"access\": [{\"kind\": \"port\", \"target\": %d, \"mode\": \"listen\"}]",
             NATIVE_DOOR_PORT);
    list_c_plugin(world, FRONT_DOOR_PLUGIN, FRONT_DOOR_LANGUAGE, "greeter", "[]", listens);
    list_greeting_plugin(world, SECOND_PLUGIN, SECOND_LANGUAGE, 0);
    list_staged_c_host(base);
    list_c_host_program_as(world, SECOND_LANGUAGE);
    list_hinted_library(base);
    write_catalog(base);
    const char *chosen[] = {"--host", QUILL_ID, NULL};
    CHECK(world_install(world, chosen, NULL) == 0);
    register_native_host(world);
}

/** Starts layer held by this process, as a session starts each, and has it release the hold; what it published at. */
static char *address_once_ready(const host_world *world, const runtime_hosts_layer *layer) {
    const runtime_processes_definition *processes = runtime_processes_definition_of();
    runtime_processes_hold_argument hold = SPISOR_INIT(runtime_processes_hold_argument);
    runtime_processes_hold_answer held = SPISOR_INIT(runtime_processes_hold_answer);
    runtime_processes_await_argument await = SPISOR_INIT(runtime_processes_await_argument);
    runtime_processes_await_answer ready = SPISOR_INIT(runtime_processes_await_answer);
    runtime_processes_holder_argument release = SPISOR_INIT(runtime_processes_holder_argument);
    runtime_processes_release_answer released = SPISOR_INIT(runtime_processes_release_answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    hold.state = await.state = release.state = world->base.state;
    hold.host_id = await.host_id = release.host_id = layer->host_id;
    hold.holder = release.holder = (int64_t)current_process_id();
    hold.executable = layer->executable;
    hold.arguments = layer->arguments;
    hold.argument_count = layer->argument_count;
    hold.environment = layer->environment;
    hold.environment_count = layer->environment_count;
    CHECK(processes->hold(processes->context, &hold, &held, &refusal) == SPISOR_OK && held.started);
    await.pid = held.pid;
    await.timeout_milliseconds = START_TIMEOUT;
    if (processes->await_ready(processes->context, &await, &ready, &refusal) != SPISOR_OK) {
        fprintf(stderr, "%s: %s\n", layer->host_id, refusal.detail == NULL ? "not ready" : refusal.detail);
        check_failures++;
    }
    char *address = copy_text(ready.address == NULL ? "none" : ready.address);
    CHECK(processes->release(processes->context, &release, &released, &refusal) == SPISOR_OK);
    CHECK(gone_within((long)held.pid, RUNTIME_PRUNE_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive((long)held.pid);
    processes->release_release_answer(processes->context, &released);
    processes->release_await_answer(processes->context, &ready);
    processes->release_hold_answer(processes->context, &held);
    processes->release_refusal(processes->context, &refusal);
    return address;
}

/** The layers of the native host, in the order to start them, are those of `identities`, and the first holds the door. */
static void expect_native_layers(host_world *world, const char *const *identities, size_t count) {
    const runtime_hosts_definition *hosts = runtime_hosts_definition_of();
    runtime_hosts_layer_start_argument argument = SPISOR_INIT(runtime_hosts_layer_start_argument);
    runtime_hosts_layer_start_answer answer = SPISOR_INIT(runtime_hosts_layer_start_answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    cJSON *environment = world_environment(world);
    runtime_variable *variables = variables_of(environment, &argument.environment_count);
    argument.environment = variables;
    argument.loader_id = QUILL_ID;
    argument.mode = RUNTIME_HOSTS_LAYER_SERVE;
    if (hosts->layer_start(hosts->context, &argument, &answer, &refusal) != SPISOR_OK) {
        fprintf(stderr, "%s: %s\n", QUILL_ID, refusal.detail == NULL ? "no layers" : refusal.detail);
        check_failures++;
    }
    CHECK(answer.layer_count == count);
    for (size_t index = 0; index < answer.layer_count && index < count; index++) {
        check_text(answer.layers[index].host_id, identities[index], "the layer's identity");
        char *address = address_once_ready(world, &answer.layers[index]);
        check_text(address, index == 0 ? NATIVE_DOOR_ADDRESS : "none", identities[index]);
        spisor_memory_release(address);
    }
    hosts->release_layer_start_answer(hosts->context, &answer);
    hosts->release_refusal(hosts->context, &refusal);
    spisor_memory_release(variables);
    cJSON_Delete(environment);
}

/** Its registration says all its layers read, so a host that is a program of its own needs no standard to run them. */
static void a_native_host_without_a_standard_runs_its_plugins_with_the_front_door_it_names(void) {
    static const char *const ALONE[] = {QUILL_ID};
    static const char *const BESIDE[] = {QUILL_ID, NATIVE_SECOND_IDENTITY};
    host_world world;
    install_native_language_world(&world, "native-door", "");
    expect_native_layers(&world, ALONE, 1);
    finish_world(&world);
    install_native_language_world(&world, "native-door-beside", ", \"requires\": [\"" SECOND_PLUGIN "\"]");
    expect_native_layers(&world, BESIDE, 2);
    finish_world(&world);
}

int main(void) {
    user_path_guard guard;
    guard_user_path(&guard);
    a_native_host_without_a_standard_runs_its_plugins_with_the_front_door_it_names();
    starts_a_layer_per_language_once_the_one_before_is_planned_and_runs_actions_beside_the_live_session();
    a_plugin_installed_beside_an_open_window_runs_its_actions_at_once();
    expect_user_path_unchanged(&guard);
    return check_summary("language_layers_test");
}
