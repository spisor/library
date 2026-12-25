#include "host_fixture.h"
#include "spisor/allocation.h"

#include "cache_marker.h"
#include "http_fixture.h"
#include "pause.h"
#include "run_records.h"

static void runs_the_application_with_its_arguments_answers_its_exit_code_and_the_background_host_stops(void) {
    host_world world;
    install_launch_world(&world, "launch", "exit-code", 0);
    program launcher;
    const char *passed[] = {"only", "7", "--keep", NULL};
    launch(&world, &launcher, passed, NULL);
    cJSON *started = await_application(&world, "only");
    long background = await_holders(&world, BACKGROUND_ID, 2);
    expect_json(cJSON_GetObjectItemCaseSensitive(started, "argv"), "[\"only\",\"7\",\"--keep\"]", "arguments");
    expect_holders(&world, BACKGROUND_ID, launcher.child.pid, started_pid(started), "held by launcher and application");
    CHECK(runtime_process_is_alive((double)background));
    cJSON *references = references_of(&world, LOADER_ID);
    check_text(text_at(cJSON_GetObjectItemCaseSensitive(references, "run"), LOADER_ID), "1.0.0", "run recorded");
    cJSON *session = holders_of(&world, LOADER_ID);
    CHECK(session == NULL);
    release_application(&world, "only");
    CHECK(program_finish(&launcher, 30000) == 7);
    CHECK(gone_within(background, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    CHECK(!exists_in(world.base.state, "processes/" BACKGROUND_ID ".json"));
    stop_if_alive(background);
    stop_if_alive(started_pid(started));
    cJSON_Delete(session);
    cJSON_Delete(references);
    cJSON_Delete(started);
    program_free(&launcher);
    finish_world(&world);
}

static void hands_the_application_every_argument_after_the_loader_id_a_leading_dash_dash_included(void) {
    host_world world;
    install_launch_world(&world, "launch", "dash-dash", 0);
    program launcher;
    const char *passed[] = {"--", "0", "x", NULL};
    launch(&world, &launcher, passed, NULL);
    cJSON *started = await_application(&world, "--");
    expect_json(cJSON_GetObjectItemCaseSensitive(started, "argv"), "[\"--\",\"0\",\"x\"]", "dash dash");
    long background = await_holders(&world, BACKGROUND_ID, 2);
    release_application(&world, "--");
    CHECK(program_finish(&launcher, 30000) == 0);
    CHECK(gone_within(background, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(background);
    cJSON_Delete(started);
    program_free(&launcher);
    finish_world(&world);
}

static void shares_one_background_process_between_two_launchers(void) {
    host_world world;
    install_launch_world(&world, "launch", "shared", 0);
    program first;
    program second;
    const char *first_arguments[] = {"first", "0", NULL};
    const char *second_arguments[] = {"second", "0", NULL};
    launch(&world, &first, first_arguments, NULL);
    cJSON *first_started = await_application(&world, "first");
    long background = await_holders(&world, BACKGROUND_ID, 2);
    launch(&world, &second, second_arguments, NULL);
    cJSON *second_started = await_application(&world, "second");
    CHECK(await_holders(&world, BACKGROUND_ID, 4) == background);
    release_application(&world, "first");
    CHECK(program_finish(&first, 30000) == 0);
    runtime_pause_milliseconds(INTERVAL_MILLISECONDS * 3);
    CHECK(runtime_process_is_alive((double)background));
    expect_holders(&world, BACKGROUND_ID, second.child.pid, started_pid(second_started), "kept for the second");
    release_application(&world, "second");
    CHECK(program_finish(&second, 30000) == 0);
    CHECK(gone_within(background, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(background);
    cJSON_Delete(second_started);
    cJSON_Delete(first_started);
    program_free(&second);
    program_free(&first);
    finish_world(&world);
}

static void keeps_the_application_and_its_background_host_after_a_hard_killed_launcher(void) {
    host_world world;
    install_launch_world(&world, "launch", "hard-kill", 0);
    program launcher;
    const char *passed[] = {"orphaned", "0", NULL};
    launch(&world, &launcher, passed, NULL);
    cJSON *started = await_application(&world, "orphaned");
    long application = started_pid(started);
    long background = await_holders(&world, BACKGROUND_ID, 2);
    kill_child(&launcher.child);
    release_child(&launcher.child);
    runtime_pause_milliseconds(INTERVAL_MILLISECONDS * 3);
    CHECK(runtime_process_is_alive((double)application));
    CHECK(runtime_process_is_alive((double)background));
    expect_holders(&world, BACKGROUND_ID, application, 0, "held by the application alone");
    double released_at = runtime_now_milliseconds();
    release_application(&world, "orphaned");
    CHECK(gone_within(background, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    CHECK(runtime_now_milliseconds() - released_at < INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE);
    stop_if_alive(background);
    stop_if_alive(application);
    cJSON_Delete(started);
    finish_world(&world);
}

static void refuses_an_application_that_is_not_on_the_path_leaving_nothing_held(void) {
    host_world world;
    install_launch_world(&world, "launch", "absent", 0);
    char *empty = runtime_joined(world.base.root, "empty-path");
    CHECK(spisor_make_directories(empty) == SPISOR_OK);
    program launcher;
    const char *passed[] = {"absent", "0", NULL};
    launch(&world, &launcher, passed, empty);
    CHECK(program_finish(&launcher, 30000) == 1);
    expect_contains(launcher.err, APPLICATION_ID " is not on the PATH", "not on the PATH");
    expect_contains(launcher.err, "fix: ", "with a fix");
    CHECK(!exists_in(world.base.state, "processes/" BACKGROUND_ID ".json"));
    program_free(&launcher);
    spisor_memory_release(empty);
    finish_world(&world);
}

static void run_to_end(host_world *world, const char *tag) {
    program launcher;
    const char *passed[] = {tag, "0", NULL};
    launch(world, &launcher, passed, NULL);
    cJSON *started = await_application(world, tag);
    long background = await_holders(world, BACKGROUND_ID, 2);
    release_application(world, tag);
    CHECK(program_finish(&launcher, 30000) == 0);
    CHECK(gone_within(background, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(background);
    cJSON_Delete(started);
    program_free(&launcher);
}

static void runs_and_registers_the_loader_version_in_use(void) {
    host_world world;
    install_launch_world(&world, "launch", "switch", 0);
    use_second_loader(&world);
    run_to_end(&world, "switching");
    cJSON *switched = references_of(&world, LOADER_ID);
    check_text(text_at(cJSON_GetObjectItemCaseSensitive(switched, "run"), LOADER_ID), "2.0.0", "switched run");
    cJSON *registration = registration_in(&world, LOADER_ID);
    check_text(text_at(registration, "version"), "2.0.0", "registered version");
    sweep(&world);
    CHECK(!exists_in(world.base.cache, "bundles/" LOADER_ID "/1.0.0"));
    CHECK(exists_in(world.base.cache, "bundles/" LOADER_ID "/2.0.0"));
    cJSON_Delete(registration);
    cJSON_Delete(switched);
    finish_world(&world);
}

#if defined(_WIN32)
/** spisor-host launch started with no console at all, as a detached spawn starts it: the application gets no console window. */
static void gives_the_application_no_console_window_when_the_launcher_has_no_console(void) {
    host_world world;
    install_launch_world(&world, "launch", "no-console", 0);
    program launcher;
    const char *arguments[] = {"launch", LOADER_ID, "windowless", "0", NULL};
    world_start(&world, &launcher, SPISOR_HOST_PATH, arguments, NULL, 1);
    cJSON *started = await_application(&world, "windowless");
    CHECK(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(started, "consoleWindow")));
    long background = await_holders(&world, BACKGROUND_ID, 2);
    release_application(&world, "windowless");
    CHECK(program_finish(&launcher, 30000) == 0);
    CHECK(gone_within(background, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(background);
    cJSON_Delete(started);
    program_free(&launcher);
    finish_world(&world);
}
#endif

#if !defined(_WIN32)
static void passes_a_sigterm_on_to_the_application_and_answers_128_plus_its_number(void) {
    host_world world;
    install_launch_world(&world, "launch", "sigterm", 0);
    program launcher;
    const char *passed[] = {"terminated", "0", NULL};
    launch(&world, &launcher, passed, NULL);
    cJSON *started = await_application(&world, "terminated");
    long background = await_holders(&world, BACKGROUND_ID, 2);
    CHECK(launcher.child.pid > 0 && kill((pid_t)launcher.child.pid, SIGTERM) == 0);
    CHECK(program_finish(&launcher, 30000) == 143);
    CHECK(gone_within(started_pid(started), 5000));
    CHECK(gone_within(background, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(background);
    cJSON_Delete(started);
    program_free(&launcher);
    finish_world(&world);
}
#endif

static void starts_the_loader_s_session_host_on_typescript_host_when_its_settings_enable_plugins(void) {
    host_world world;
    install_launch_world(&world, "launch", "session", 1);
    world.layer_delay = "1000";
    program launcher;
    const char *passed[] = {"session", "0", NULL};
    launch(&world, &launcher, passed, NULL);
    cJSON *started = await_application(&world, "session");
    long session = await_holders(&world, LOADER_ID, 2);
    long background = await_holders(&world, BACKGROUND_ID, 2);
    expect_holders(&world, LOADER_ID, launcher.child.pid, started_pid(started), "session held");
    char *starts = await_starts_holding(&world, RUNTIME_FIXTURE_BINARY " typescript " LOADER_ID);
    expect_contains(starts, "typescript-host", "session host on typescript-host");
    expect_contains(starts, "host.js ", "the bundle's entry run by the JavaScript runtime");
    expect_contains(starts, RUNTIME_FIXTURE_BINARY " typescript " LOADER_ID, "its entry run for the loader");
    release_application(&world, "session");
    CHECK(program_finish(&launcher, 30000) == 0);
    CHECK(gone_within(session, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    CHECK(gone_within(background, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(session);
    stop_if_alive(background);
    spisor_memory_release(starts);
    cJSON_Delete(started);
    program_free(&launcher);
    finish_world(&world);
}

/**
 * Makes the shim of the loader's one required command unrewritable, as a running image was before it could
 * be set aside: its record asks for new content, and a directory stands where the shim was.
 */
static void make_shim_unrewritable(const host_world *world) {
    char *path = runtime_joined(world->base.state, "hosts/" LOADER_ID ".json");
    cJSON *registration = json_in(world->base.state, "hosts/" LOADER_ID ".json");
    cJSON *change;
    cJSON_ArrayForEach(change, cJSON_GetObjectItemCaseSensitive(registration, "changes")) {
        const char *changed = text_at(change, "path");
        if (changed != NULL && strstr(changed, "fx") != NULL && cJSON_HasObjectItem(change, "digest")) {
            cJSON_ReplaceItemInObjectCaseSensitive(change, "digest", cJSON_CreateString("stale"));
            CHECK(runtime_remove_file_entry(changed) == RUNTIME_ENTRY_DONE);
            CHECK(spisor_make_directories(changed) == SPISOR_OK);
        }
    }
    char *text = cJSON_PrintUnformatted(registration);
    write_file(path, text);
    cJSON_free(text);
    cJSON_Delete(registration);
    spisor_memory_release(path);
}

static void runs_the_application_when_the_loader_cannot_be_registered_again_saying_why(void) {
    host_world world;
    start_world_at(&world, "launch", "unregistrable");
    install_fake_application(&world);
    install_base *base = &world.base;
    list_native_spisor_host(base, "1.0.0");
    list_library(base, "runtime", "0.1.0");
    list_loader(base, LOADER_ID, "1.0.0", application_json(APPLICATION_ID, APPLICATION_ID, "{}"), "[\"fx\"]", 1,
                "[\"" BACKGROUND_ID "\"]");
    list_native_background(base, BACKGROUND_ID, 1);
    write_catalog(base);
    CHECK(world_install(&world, NULL, NULL) == 0);
    make_shim_unrewritable(&world);
    program launcher;
    const char *passed[] = {"unregistrable", "6", NULL};
    launch(&world, &launcher, passed, NULL);
    cJSON *started = await_application(&world, "unregistrable");
    long background = await_holders(&world, BACKGROUND_ID, 2);
    release_application(&world, "unregistrable");
    CHECK(program_finish(&launcher, 30000) == 6);
    expect_contains(launcher.err, "spisor could not register " LOADER_ID " again: ", "the problem named");
    expect_contains(launcher.err, "fix: ", "with its fix");
    CHECK(gone_within(background, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(background);
    cJSON_Delete(started);
    program_free(&launcher);
    finish_world(&world);
}

static void starts_the_session_host_on_a_javascript_runtime_found_again_when_the_recorded_one_is_gone(void) {
    host_world world;
    install_launch_world(&world, "launch", "node-gone", 1);
    char *recorded = runtime_joined(world.base.root, "node-bin/node" EXECUTABLE_ENDING);
    char *again = runtime_joined(world.base.root, "node-again");
    char *moved = runtime_joined(again, "node" EXECUTABLE_ENDING);
    CHECK(spisor_make_directories(again) == SPISOR_OK);
    copy_file(LAYER_FIXTURE_PATH, moved);
    CHECK(runtime_remove_file_entry(recorded) == RUNTIME_ENTRY_DONE);
    char path[4096];
    snprintf(path, sizeof path, "%s" PATH_SEPARATOR "%s", world.bin, again);
    program launcher;
    const char *passed[] = {"again", "0", NULL};
    launch(&world, &launcher, passed, path);
    cJSON *started = await_application(&world, "again");
    long session = await_holders(&world, LOADER_ID, 2);
    long background = await_holders(&world, BACKGROUND_ID, 2);
    char *starts = await_starts_holding(&world, RUNTIME_FIXTURE_BINARY " typescript " LOADER_ID);
    expect_contains(starts, RUNTIME_FIXTURE_BINARY " typescript " LOADER_ID, "session host started");
    cJSON *record = json_in(world.base.cache, "runtimes/javascript.json");
    expect_contains(text_at(record, "executable"), "node-again", "the runtime found again is recorded");
    release_application(&world, "again");
    CHECK(program_finish(&launcher, 30000) == 0);
    CHECK(gone_within(session, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    CHECK(gone_within(background, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(session);
    stop_if_alive(background);
    cJSON_Delete(record);
    spisor_memory_release(starts);
    cJSON_Delete(started);
    spisor_memory_release(moved);
    spisor_memory_release(again);
    spisor_memory_release(recorded);
    program_free(&launcher);
    finish_world(&world);
}

static void starts_the_session_host_on_its_bundle_s_sizes_without_hashing_it(void) {
    host_world world;
    install_launch_world(&world, "launch", "session-sizes", 1);
    char *script = runtime_joined(world.base.cache, "bundles/typescript-host/1.0.0/host.js");
    write_file(script, "export {}:\n");
    program launcher;
    const char *passed[] = {"sized", "0", NULL};
    launch(&world, &launcher, passed, NULL);
    cJSON *started = await_application(&world, "sized");
    long session = await_holders(&world, LOADER_ID, 2);
    long background = await_holders(&world, BACKGROUND_ID, 2);
    char *starts = await_starts_holding(&world, RUNTIME_FIXTURE_BINARY " typescript " LOADER_ID);
    expect_contains(starts, RUNTIME_FIXTURE_BINARY " typescript " LOADER_ID, "session host started on sizes");
    release_application(&world, "sized");
    CHECK(program_finish(&launcher, 30000) == 0);
    CHECK(gone_within(session, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    CHECK(gone_within(background, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(session);
    stop_if_alive(background);
    spisor_memory_release(starts);
    cJSON_Delete(started);
    spisor_memory_release(script);
    program_free(&launcher);
    finish_world(&world);
}

/** A file where acquired runtimes are unpacked, so acquiring the pinned one is refused before any download. */
static void block_runtime_acquisition(const host_world *world) {
    char *folder = runtime_joined(world->base.cache, "runtimes/node");
    CHECK(runtime_remove_tree(folder) == SPISOR_OK);
    write_file(folder, "no runtime may be unpacked here");
    spisor_memory_release(folder);
}

static void runs_the_application_without_its_session_host_when_no_javascript_runtime_can_be_found(void) {
    host_world world;
    install_launch_world(&world, "launch", "no-javascript", 1);
    char *record = runtime_joined(world.base.cache, "runtimes/javascript.json");
    char *node = runtime_joined(world.base.root, "node-bin/node" EXECUTABLE_ENDING);
    CHECK(runtime_remove_file_entry(record) == RUNTIME_ENTRY_DONE);
    CHECK(runtime_remove_file_entry(node) == RUNTIME_ENTRY_DONE);
    block_runtime_acquisition(&world);
    program launcher;
    const char *passed[] = {"bare", "0", NULL};
    launch(&world, &launcher, passed, NULL);
    cJSON *started = await_application(&world, "bare");
    long background = await_holders(&world, BACKGROUND_ID, 2);
    release_application(&world, "bare");
    CHECK(program_finish(&launcher, 30000) == 0);
    expect_contains(launcher.err, "could not start the session host of " LOADER_ID, "reported");
    expect_contains(launcher.err, "fix: ", "with its fix");
    CHECK(!exists_in(world.base.state, "processes/" LOADER_ID ".json"));
    CHECK(gone_within(background, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(background);
    cJSON_Delete(started);
    spisor_memory_release(node);
    spisor_memory_release(record);
    program_free(&launcher);
    finish_world(&world);
}

static void write_loader_setting(const host_world *world, const char *content) {
    cJSON *registration = registration_in(world, LOADER_ID);
    char *file = runtime_joined(text_at(registration, "home"), "config/settings.json");
    write_file(file, content);
    spisor_memory_release(file);
    cJSON_Delete(registration);
}

static void expect_refused_launch(host_world *world, const char *tag, const char *expected_message, const char *expected_fix) {
    program launcher;
    const char *passed[] = {tag, "0", NULL};
    launch(world, &launcher, passed, NULL);
    CHECK(program_finish(&launcher, 30000) == 1);
    expect_contains(launcher.err, expected_message, "the plugin named");
    expect_contains(launcher.err, expected_fix, "with its fix");
    cJSON *never = application_start(world, tag);
    CHECK(never == NULL);
    CHECK(!exists_in(world->base.state, "processes/" BACKGROUND_ID ".json"));
    CHECK(!exists_in(world->base.state, "processes/" LOADER_ID ".json"));
    cJSON_Delete(never);
    program_free(&launcher);
}

static void starts_the_session_host_for_the_plugins_the_loader_requires(void) {
    host_world world;
    install_launch_world_requiring_session_plugin(&world, "launch", "required");
    world.layer_delay = "1000";
    program launcher;
    const char *passed[] = {"required", "0", NULL};
    launch(&world, &launcher, passed, NULL);
    cJSON *started = await_application(&world, "required");
    long session = await_holders(&world, LOADER_ID, 2);
    long background = await_holders(&world, BACKGROUND_ID, 2);
    char *starts = await_starts_holding(&world, RUNTIME_FIXTURE_BINARY " typescript " LOADER_ID);
    expect_contains(starts, RUNTIME_FIXTURE_BINARY " typescript " LOADER_ID, "session host started");
    release_application(&world, "required");
    CHECK(program_finish(&launcher, 30000) == 0);
    CHECK(gone_within(session, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    CHECK(gone_within(background, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(session);
    stop_if_alive(background);
    spisor_memory_release(starts);
    cJSON_Delete(started);
    program_free(&launcher);
    finish_world(&world);
}

static void refuses_a_launch_naming_the_required_plugin_that_is_not_installed(void) {
    host_world world;
    install_launch_world_requiring_session_plugin(&world, "launch", "required-missing");
    char *folder = runtime_joined(world.base.cache, "bundles/" SESSION_PLUGIN);
    CHECK(runtime_remove_tree(folder) == SPISOR_OK);
    spisor_memory_release(folder);
    expect_refused_launch(&world, "missing", SESSION_PLUGIN, "spisor-host-test" EXECUTABLE_ENDING " update");
    char *node = runtime_joined(world.base.root, "node-bin");
    char path[4096];
    snprintf(path, sizeof path, "%s" PATH_SEPARATOR "%s", world.bin, node);
    CHECK(world_install(&world, NULL, path) == 0);
    CHECK(exists_in(world.base.cache, "bundles/" SESSION_PLUGIN));
    spisor_memory_release(node);
    finish_world(&world);
}

static void refuses_a_launch_naming_the_setting_of_a_required_plugin_that_is_disabled(void) {
    host_world world;
    install_launch_world_requiring_session_plugin(&world, "launch", "required-disabled");
    write_loader_setting(&world, "{\"plugins\": {\"" SESSION_PLUGIN "\": {\"enabled\": false}}}");
    cJSON *registration = registration_in(&world, LOADER_ID);
    char *file = runtime_joined(text_at(registration, "home"), "config/settings.json");
    char fix[2048];
    snprintf(fix, sizeof fix, "set plugins." SESSION_PLUGIN ".enabled to true in %s", file);
    expect_refused_launch(&world, "disabled", SESSION_PLUGIN, fix);
    spisor_memory_release(file);
    cJSON_Delete(registration);
    finish_world(&world);
}

static void refuses_a_launch_naming_the_portable_settings_file_when_the_portable_layer_disables_a_required_plugin(void) {
    host_world world;
    install_launch_world_requiring_session_plugin(&world, "launch", "required-disabled-portable");
    write_loader_setting(&world, "{}");
    set_portable(&world.base, "plugins." SESSION_PLUGIN ".enabled", cJSON_CreateFalse());
    char *file = runtime_joined(world.base.portable, "settings.json");
    char fix[2048];
    snprintf(fix, sizeof fix, "set plugins." SESSION_PLUGIN ".enabled to true in %s", file);
    expect_refused_launch(&world, "disabled-portable", SESSION_PLUGIN, fix);
    spisor_memory_release(file);
    finish_world(&world);
}

static void refuses_a_launch_when_the_session_host_of_a_loader_with_required_plugins_cannot_start(void) {
    host_world world;
    install_launch_world_requiring_session_plugin(&world, "launch", "required-no-javascript");
    char *record = runtime_joined(world.base.cache, "runtimes/javascript.json");
    char *node = runtime_joined(world.base.root, "node-bin/node" EXECUTABLE_ENDING);
    CHECK(runtime_remove_file_entry(record) == RUNTIME_ENTRY_DONE);
    CHECK(runtime_remove_file_entry(node) == RUNTIME_ENTRY_DONE);
    block_runtime_acquisition(&world);
    expect_refused_launch(&world, "blocked", "could not start the session host of " LOADER_ID, "fix: ");
    spisor_memory_release(node);
    spisor_memory_release(record);
    finish_world(&world);
}

static void starts_the_application_with_the_environment_its_session_host_publishes(void) {
    host_world world;
    install_launch_world(&world, "launch", "published", 1);
    world.fixture_ready = "{\"SPISOR_TEST\": \"1\"}";
    world.layer_delay = "500";
    program launcher;
    const char *passed[] = {"published", "0", NULL};
    launch(&world, &launcher, passed, NULL);
    cJSON *started = await_application(&world, "published");
    check_text(text_at(started, "spisorTest"), "1", "published variable seen by the application");
    long session = await_holders(&world, LOADER_ID, 2);
    long background = await_holders(&world, BACKGROUND_ID, 2);
    release_application(&world, "published");
    CHECK(program_finish(&launcher, 30000) == 0);
    CHECK(gone_within(session, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    CHECK(gone_within(background, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(session);
    stop_if_alive(background);
    cJSON_Delete(started);
    program_free(&launcher);
    finish_world(&world);
}

/** The launch world whose loader sets SPISOR_TEST beside a provider of acme.provider, its one plugin providing `provided`. */
static void install_session_variable_world(host_world *world, const char *label, const char *provided) {
    char manifest[256];
    cJSON *application = application_json(APPLICATION_ID, APPLICATION_ID, "{\"fake\": \"fixture-pkg\"}");
    cJSON_AddItemToObject(application, "proxy",
                          parsed("{\"baseUrlVariable\": \"ACME_URL\", \"placeholder\": {\"variable\": \"ACME_TOKEN\", "
                                 "\"authorizationPrefix\": \"\"}, \"ownLogin\": {\"variables\": []}, "
                                 "\"providerCapability\": \"acme.provider\", "
                                 "\"sessionVariables\": {\"default\": true, \"variables\": {\"SPISOR_TEST\": \"added\"}}}"));
    snprintf(manifest, sizeof manifest, "{\"id\": \"" SESSION_PLUGIN "\", \"version\": \"2.0.0\", "
             "\"language\": \"typescript\", \"capabilities\": {\"provides\": [\"%s\"]}}", provided);
    start_world_at(world, "launch", label);
    install_fake_application(world);
    list_launch_catalog(world, "[]", 1);
    list_loader(&world->base, LOADER_ID, "2.0.0", application, "[]", 0, "[\"" BACKGROUND_ID "\"]");
    list_file(&world->base, catalog_item(&world->base, SESSION_PLUGIN, "plugin", "typescript", "2.0.0"), SESSION_PLUGIN,
              "2.0.0", "plugin.json", manifest, 0);
    write_catalog(&world->base);
    char *node = install_fake_node(world);
    char path[4096];
    snprintf(path, sizeof path, "%s" PATH_SEPARATOR "%s", world->bin, node);
    const char *plugins[] = {"--plugin", SESSION_PLUGIN, NULL};
    CHECK(world_install(world, plugins, path) == 0);
    spisor_memory_release(node);
}

static void expect_session_variable(const char *label, const char *provided, const char *expected) {
    host_world world;
    install_session_variable_world(&world, label, provided);
    program launcher;
    const char *passed[] = {label, "0", NULL};
    launch(&world, &launcher, passed, NULL);
    cJSON *started = await_application(&world, label);
    const char *added = text_at(started, "spisorTest");
    CHECK(expected == NULL ? added == NULL : check_text(added, expected, label));
    long session = await_holders(&world, LOADER_ID, 2);
    long background = await_holders(&world, BACKGROUND_ID, 2);
    release_application(&world, label);
    CHECK(program_finish(&launcher, 30000) == 0);
    CHECK(gone_within(session, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    CHECK(gone_within(background, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(session);
    stop_if_alive(background);
    cJSON_Delete(started);
    program_free(&launcher);
    finish_world(&world);
}

static void adds_the_session_variables_only_beside_a_plugin_that_provides_the_declared_capability(void) {
    expect_session_variable("provider", "acme.provider", "added");
    expect_session_variable("no-provider", "acme.other", NULL);
}

/** A launch whose front door is a provider too and says who answers the one tier, where the user mapped nothing. */
static void install_unmapped_world(host_world *world, const char *label, const char *login) {
    char proxy[1024];
    cJSON *application = application_json(APPLICATION_ID, APPLICATION_ID, "{\"fake\": \"fixture-pkg\"}");
    snprintf(proxy, sizeof proxy,
             "{\"baseUrlVariable\": \"ACME_URL\", \"placeholder\": {\"variable\": \"ACME_TOKEN\", "
             "\"authorizationPrefix\": \"\"}, \"ownLogin\": {%s\"variables\": []}, \"providerCapability\": \"acme.provider\", "
             "\"modelVariables\": {\"tierModel\": \"SPISOR_{{TIER}}\", \"listing\": \"/models\", \"tiers\": [\"test\"]}}",
             login);
    cJSON_AddItemToObject(application, "proxy", parsed(proxy));
    start_world_at(world, "launch", label);
    install_fake_application(world);
    list_launch_catalog(world, "[]", 1);
    list_loader_requiring(&world->base, LOADER_ID, "2.0.0", application, "[]", 0, "[\"" BACKGROUND_ID "\"]", "[\"" SESSION_PLUGIN "\"]");
    list_file(&world->base, catalog_item(&world->base, SESSION_PLUGIN, "plugin", "typescript", "2.0.0"), SESSION_PLUGIN,
              "2.0.0", "plugin.json",
              "{\"id\": \"" SESSION_PLUGIN "\", \"version\": \"2.0.0\", \"language\": \"typescript\", "
              "\"capabilities\": {\"provides\": [\"acme.provider\"]}, \"settings\": {\"map\": {\"type\": \"structured\"}}, "
              "\"frontDoor\": {\"modelMap\": \"setting:map\"}}", 0);
    write_catalog(&world->base);
    char *node = install_fake_node(world);
    char path[4096];
    snprintf(path, sizeof path, "%s" PATH_SEPARATOR "%s", world->bin, node);
    CHECK(world_install(world, NULL, path) == 0);
    spisor_memory_release(node);
}

/** Records the loader's front door as running, since the session host of these tests runs no plugin. */
static void record_front_door(const host_world *world) {
    spisor_prepared_path removal = {0};
    int out_of_memory = 0;
    cJSON *run = parsed("{\"" LOADER_ID "\": \"2.0.0\", \"" SESSION_PLUGIN "\": \"2.0.0\"}");
    char *path = runtime_record_run(world->base.state, LOADER_ID, run, 600000, &removal, &out_of_memory);
    CHECK(path != NULL);
    spisor_release_prepared_path(&removal);
    spisor_memory_release(path);
    cJSON_Delete(run);
}

static void expect_tier_handed(const char *label, const char *login, const char *expected) {
    static const char LISTED[] = "{\"data\": []}";
    static const char ANSWERING[] = "{\"id\": \"local\"}";
    http_route routes[2] = {{"/models", 200, "", LISTED, sizeof LISTED - 1, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0},
                            {"/models/test", 200, "", ANSWERING, sizeof ANSWERING - 1, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0}};
    http_fixture *front_door = http_fixture_start(routes, 2);
    host_world world;
    char ready[96];
    install_unmapped_world(&world, label, login);
    record_front_door(&world);
    snprintf(ready, sizeof ready, "{\"ACME_URL\": \"http://127.0.0.1:%u\"}", (unsigned)http_fixture_port(front_door));
    world.fixture_ready = ready;
    program launcher;
    const char *passed[] = {label, "0", NULL};
    launch(&world, &launcher, passed, NULL);
    cJSON *started = await_application(&world, label);
    const char *handed = text_at(started, "spisorTest");
    CHECK(expected == NULL ? handed == NULL : check_text(handed, expected, label));
    long session = await_holders(&world, LOADER_ID, 2);
    long background = await_holders(&world, BACKGROUND_ID, 2);
    release_application(&world, label);
    CHECK(program_finish(&launcher, 30000) == 0);
    CHECK(gone_within(session, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    CHECK(gone_within(background, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(session);
    stop_if_alive(background);
    cJSON_Delete(started);
    program_free(&launcher);
    finish_world(&world);
    char *asked = http_fixture_stop(front_door);
    CHECK((strstr(asked, "/models") != NULL) == (expected != NULL));
    spisor_memory_release(asked);
}

/** The own login answers until the user maps a model, and its service knows the application's own names alone. */
static void hands_no_name_of_the_front_door_s_while_nothing_is_mapped_and_the_own_login_answers(void) {
    expect_tier_handed("own-login", "\"label\": \"Your Acme login\", ", NULL);
    expect_tier_handed("unnamed-login", "", "test");
}

static void starts_the_application_unchanged_when_its_session_host_publishes_nothing(void) {
    host_world world;
    install_launch_world(&world, "launch", "nothing-published", 1);
    program launcher;
    const char *passed[] = {"unchanged", "0", NULL};
    launch(&world, &launcher, passed, NULL);
    cJSON *started = await_application(&world, "unchanged");
    CHECK(text_at(started, "spisorTest") == NULL);
    long session = await_holders(&world, LOADER_ID, 2);
    long background = await_holders(&world, BACKGROUND_ID, 2);
    release_application(&world, "unchanged");
    CHECK(program_finish(&launcher, 30000) == 0);
    CHECK(gone_within(session, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    CHECK(gone_within(background, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(session);
    stop_if_alive(background);
    cJSON_Delete(started);
    program_free(&launcher);
    finish_world(&world);
}

static void expect_unheld(const host_world *world, const char *id, const char *label) {
    cJSON *holders = holders_of(world, id);
    if (holder_count(holders) != 0) {
        fprintf(stderr, "%s: %s is still held\n", label, id);
        check_failures++;
    }
    cJSON_Delete(holders);
}

static void starts_the_application_with_the_environment_of_a_session_host_an_earlier_launch_left_running(void) {
    host_world world;
    install_launch_world(&world, "launch", "running-host", 1);
    world.fixture_ready = "{\"SPISOR_TEST\": \"first\"}";
    program first;
    const char *first_arguments[] = {"first", "0", NULL};
    launch(&world, &first, first_arguments, NULL);
    cJSON *first_started = await_application(&world, "first");
    long session = await_holders(&world, LOADER_ID, 2);
    world.fixture_ready = "none";
    world.ready_timeout = "1500";
    program second;
    const char *second_arguments[] = {"second", "0", NULL};
    launch(&world, &second, second_arguments, NULL);
    cJSON *second_started = await_application(&world, "second");
    check_text(text_at(second_started, "spisorTest"), "first", "environment the running host published earlier");
    CHECK(await_holders(&world, LOADER_ID, 4) == session);
    long background = await_holders(&world, BACKGROUND_ID, 4);
    release_application(&world, "first");
    release_application(&world, "second");
    CHECK(program_finish(&first, 30000) == 0);
    CHECK(program_finish(&second, 30000) == 0);
    CHECK(gone_within(session, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(session);
    stop_if_alive(background);
    cJSON_Delete(second_started);
    cJSON_Delete(first_started);
    program_free(&second);
    program_free(&first);
    finish_world(&world);
}

static void waits_past_a_ready_record_an_earlier_dead_session_host_left(void) {
    host_world world;
    install_launch_world(&world, "launch", "stale-record", 1);
    write_in(world.base.state, "processes/" LOADER_ID ".ready.json", "{\"pid\":999999,\"environment\":{\"SPISOR_TEST\":\"stale\"}}");
    world.fixture_ready = "{\"SPISOR_TEST\": \"fresh\"}";
    world.layer_delay = "1000";
    program launcher;
    const char *passed[] = {"stale", "0", NULL};
    launch(&world, &launcher, passed, NULL);
    cJSON *started = await_application(&world, "stale");
    check_text(text_at(started, "spisorTest"), "fresh", "record of the new host, not the stale one");
    long session = await_holders(&world, LOADER_ID, 2);
    long background = await_holders(&world, BACKGROUND_ID, 2);
    release_application(&world, "stale");
    CHECK(program_finish(&launcher, 30000) == 0);
    CHECK(gone_within(session, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    CHECK(gone_within(background, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(session);
    stop_if_alive(background);
    cJSON_Delete(started);
    program_free(&launcher);
    finish_world(&world);
}

static void refuses_the_launch_with_the_refusal_its_session_host_publishes(void) {
    host_world world;
    install_launch_world(&world, "launch", "refused", 1);
    world.fixture_ready = "refuse";
    program launcher;
    const char *passed[] = {"refused", "0", NULL};
    launch(&world, &launcher, passed, NULL);
    CHECK(program_finish(&launcher, 30000) == 1);
    expect_contains(launcher.err, "the fixture session host refused", "published refusal");
    expect_contains(launcher.err, "fix: the fixture fix", "published fix");
    expect_unheld(&world, LOADER_ID, "after a published refusal");
    expect_unheld(&world, BACKGROUND_ID, "after a published refusal");
    cJSON *never = application_start(&world, "refused");
    CHECK(never == NULL);
    cJSON_Delete(never);
    program_free(&launcher);
    finish_world(&world);
}

static void refuses_the_launch_when_its_session_host_never_becomes_ready(void) {
    host_world world;
    install_launch_world(&world, "launch", "never-ready", 1);
    world.fixture_ready = "none";
    world.ready_timeout = "300";
    program launcher;
    const char *passed[] = {"unready", "0", NULL};
    launch(&world, &launcher, passed, NULL);
    CHECK(program_finish(&launcher, 30000) == 1);
    expect_contains(launcher.err, "the session host of " LOADER_ID " did not become ready within 0.3 seconds", "timeout");
    expect_unheld(&world, LOADER_ID, "after a timeout");
    expect_unheld(&world, BACKGROUND_ID, "after a timeout");
    cJSON *never = application_start(&world, "unready");
    CHECK(never == NULL);
    cJSON_Delete(never);
    program_free(&launcher);
    finish_world(&world);
}

static void refuses_a_background_host_that_records_no_start_before_anything_starts(void) {
    host_world world;
    start_world_at(&world, "launch", "no-start");
    install_fake_application(&world);
    install_base *base = &world.base;
    list_native_spisor_host(base, "1.0.0");
    list_library(base, "runtime", "0.1.0");
    list_loader(base, LOADER_ID, "1.0.0", application_json(APPLICATION_ID, APPLICATION_ID, "{}"), "[]", 0,
                "[\"" BACKGROUND_ID "\"]");
    list_native_background(base, BACKGROUND_ID, 0);
    write_catalog(base);
    CHECK(world_install(&world, NULL, NULL) == 0);
    program launcher;
    const char *passed[] = {"never", "0", NULL};
    launch(&world, &launcher, passed, NULL);
    CHECK(program_finish(&launcher, 30000) == 1);
    expect_contains(launcher.err, "records no start", "no start");
    cJSON *never = application_start(&world, "never");
    CHECK(never == NULL);
    CHECK(!exists_in(world.base.state, "processes/" BACKGROUND_ID ".json"));
    cJSON_Delete(never);
    program_free(&launcher);
    finish_world(&world);
}

#define FIXTURE_PLUGIN "compiled"
#define FIXTURE_LANGUAGE "fixture-one"

/** The fixture language's host item, native, the layer fixture as its entry, which install installs and hints. */
static void list_fixture_language_host(host_world *world) {
    install_base *base = &world->base;
    cJSON *item = catalog_item(base, FIXTURE_LANGUAGE "-host", "language-host", "native", "1.0.0");
    cJSON_AddStringToObject(item, "language", FIXTURE_LANGUAGE);
    cJSON *entry = cJSON_AddObjectToObject(cJSON_GetObjectItemCaseSensitive(item, "versions"), "1.0.0");
    cJSON *files = cJSON_AddObjectToObject(entry, "files");
    cJSON_AddItemToObject(files, "host.json",
                          served_reference(base, FIXTURE_LANGUAGE "-host", "1.0.0", "host.json",
                                           "{\"entry\": \"program" EXECUTABLE_ENDING "\", \"runtime\": \"native\"}"));
    cJSON_AddItemToObject(files, "program" EXECUTABLE_ENDING,
                          served_copy(base, FIXTURE_LANGUAGE "-host", "1.0.0", "program" EXECUTABLE_ENDING,
                                      LAYER_FIXTURE_PATH));
}

/**
 * The launch world whose settings enable SESSION_PLUGIN, in TypeScript and required first so its layer holds the front
 * door, and FIXTURE_PLUGIN in the fixture language, each language's host item installed by install.
 */
static void install_two_layer_world(host_world *world, const char *label) {
    start_world_at(world, "launch", label);
    install_fake_application(world);
    list_plugin(&world->base, FIXTURE_PLUGIN, "1.0.0", FIXTURE_LANGUAGE);
    list_fixture_language_host(world);
    list_launch_catalog_requiring(world, APPLICATION_ID, "[]", 1, "[\"" SESSION_PLUGIN "\"]");
    char *node = install_fake_node(world);
    char path[4096];
    snprintf(path, sizeof path, "%s" PATH_SEPARATOR "%s", world->bin, node);
    const char *plugins[] = {"--plugin", SESSION_PLUGIN, "--plugin", FIXTURE_PLUGIN, NULL};
    CHECK(world_install(world, plugins, path) == 0);
    spisor_memory_release(node);
}

static void starts_both_layers_of_a_loader_whose_plugins_span_two_each_under_its_identity(void) {
    host_world world;
    install_two_layer_world(&world, "two-layers");
    world.fixture_ready = "{\"SPISOR_TEST\": \"front\"}";
    world.tags_layer = 1;
    program launcher;
    const char *passed[] = {"layers", "0", NULL};
    launch(&world, &launcher, passed, NULL);
    cJSON *started = await_application(&world, "layers");
    check_text(text_at(started, "spisorTest"), "front@typescript", "the front door's environment, not the other's");
    long front = await_holders(&world, LOADER_ID, 2);
    long other = await_holders(&world, LOADER_ID "." FIXTURE_LANGUAGE, 2);
    long background = await_holders(&world, BACKGROUND_ID, 2);
    char *starts = await_starts_holding(&world, RUNTIME_FIXTURE_BINARY " " FIXTURE_LANGUAGE " " LOADER_ID);
    expect_contains(starts, RUNTIME_FIXTURE_BINARY " " FIXTURE_LANGUAGE " " LOADER_ID, "the fixture language's layer");
    expect_contains(starts, RUNTIME_FIXTURE_BINARY " typescript " LOADER_ID, "the typescript layer");
    release_application(&world, "layers");
    CHECK(program_finish(&launcher, 30000) == 0);
    CHECK(gone_within(front, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    CHECK(gone_within(other, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(front);
    CHECK(gone_within(background, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(other);
    stop_if_alive(background);
    spisor_memory_release(starts);
    cJSON_Delete(started);
    program_free(&launcher);
    finish_world(&world);
}

/** A launch reading only the front door's record would start the application without the other layer's plugins. */
static void refuses_the_launch_with_the_refusal_the_other_layer_publishes(void) {
    host_world world;
    install_two_layer_world(&world, "other-layer-refused");
    world.refusing_language = FIXTURE_LANGUAGE;
    program launcher;
    const char *passed[] = {"refused", "0", NULL};
    launch(&world, &launcher, passed, NULL);
    CHECK(program_finish(&launcher, 30000) == 1);
    expect_contains(launcher.err, "the fixture session host refused", "the other layer's refusal");
    expect_unheld(&world, LOADER_ID, "the front door after the other layer refused");
    expect_unheld(&world, LOADER_ID "." FIXTURE_LANGUAGE, "the other layer after it refused");
    cJSON *never = application_start(&world, "refused");
    CHECK(never == NULL);
    cJSON_Delete(never);
    program_free(&launcher);
    finish_world(&world);
}

/** The other layer starts only once the front door is ready, so a front door that refuses leaves it never started. */
static void refuses_the_launch_with_the_front_door_s_refusal_never_starting_the_other_layer(void) {
    host_world world;
    install_two_layer_world(&world, "front-door-refused");
    world.refusing_language = "typescript";
    program launcher;
    const char *passed[] = {"refused", "0", NULL};
    launch(&world, &launcher, passed, NULL);
    CHECK(program_finish(&launcher, 30000) == 1);
    expect_contains(launcher.err, "the fixture session host refused", "the front door's refusal");
    expect_unheld(&world, LOADER_ID, "the front door after it refused");
    expect_unheld(&world, LOADER_ID "." FIXTURE_LANGUAGE, "the other layer after the front door refused");
    char *starts = text_in(world.starts, "");
    CHECK(starts == NULL || strstr(starts, RUNTIME_FIXTURE_BINARY " " FIXTURE_LANGUAGE " " LOADER_ID) == NULL);
    cJSON *never = application_start(&world, "refused");
    CHECK(never == NULL);
    cJSON_Delete(never);
    spisor_memory_release(starts);
    program_free(&launcher);
    finish_world(&world);
}

int main(void) {
    user_path_guard guard;
    guard_user_path(&guard);
    runs_the_application_with_its_arguments_answers_its_exit_code_and_the_background_host_stops();
    hands_the_application_every_argument_after_the_loader_id_a_leading_dash_dash_included();
    shares_one_background_process_between_two_launchers();
    keeps_the_application_and_its_background_host_after_a_hard_killed_launcher();
    refuses_an_application_that_is_not_on_the_path_leaving_nothing_held();
    runs_and_registers_the_loader_version_in_use();
#if defined(_WIN32)
    gives_the_application_no_console_window_when_the_launcher_has_no_console();
#else
    passes_a_sigterm_on_to_the_application_and_answers_128_plus_its_number();
#endif
    starts_the_loader_s_session_host_on_typescript_host_when_its_settings_enable_plugins();
    starts_the_application_with_the_environment_its_session_host_publishes();
    adds_the_session_variables_only_beside_a_plugin_that_provides_the_declared_capability();
    hands_no_name_of_the_front_door_s_while_nothing_is_mapped_and_the_own_login_answers();
    starts_the_application_unchanged_when_its_session_host_publishes_nothing();
    starts_the_application_with_the_environment_of_a_session_host_an_earlier_launch_left_running();
    waits_past_a_ready_record_an_earlier_dead_session_host_left();
    refuses_the_launch_with_the_refusal_its_session_host_publishes();
    refuses_the_launch_when_its_session_host_never_becomes_ready();
    refuses_a_background_host_that_records_no_start_before_anything_starts();
    starts_the_session_host_on_a_javascript_runtime_found_again_when_the_recorded_one_is_gone();
    starts_the_session_host_on_its_bundle_s_sizes_without_hashing_it();
    runs_the_application_without_its_session_host_when_no_javascript_runtime_can_be_found();
    starts_the_session_host_for_the_plugins_the_loader_requires();
    refuses_a_launch_naming_the_required_plugin_that_is_not_installed();
    refuses_a_launch_naming_the_setting_of_a_required_plugin_that_is_disabled();
    refuses_a_launch_naming_the_portable_settings_file_when_the_portable_layer_disables_a_required_plugin();
    refuses_a_launch_when_the_session_host_of_a_loader_with_required_plugins_cannot_start();
    runs_the_application_when_the_loader_cannot_be_registered_again_saying_why();
    starts_both_layers_of_a_loader_whose_plugins_span_two_each_under_its_identity();
    refuses_the_launch_with_the_refusal_the_other_layer_publishes();
    refuses_the_launch_with_the_front_door_s_refusal_never_starting_the_other_layer();
    expect_user_path_unchanged(&guard);
    return check_summary("launch_test");
}
