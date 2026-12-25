#include "old_starter.h"

#include "active_set.h"
#include "file_age.h"
#include "places.h"
#include "recorded_hints.h"

/**
 * @file
 * An install puts the spisor-boot of the spisor-host it is about to use in the place of the one that is there, and only
 * then replaces the set in use. An invented second host of the set carries a program of its own, whose version stands
 * where a starter of 2026-12-23 does not look.
 */

#define OLD_VERSION "0.4.0"
#define NEW_VERSION "1.0.0"
#define SECOND_HOST "second-host"
#define ANSWERED 5
#define STOPPED 70

static void list_second_host(install_base *base) {
    char key[256];
    list_interface(base, SECOND_HOST);
    snprintf(key, sizeof key, "%s/" SECOND_HOST EXECUTABLE_ENDING, runtime_platform_key());
    list_platform_copy(base, cJSON_GetObjectItemCaseSensitive(base->items, SECOND_HOST), SECOND_HOST, "1.0.0", key,
                       FAKE_APPLICATION_PATH);
    write_catalog(base);
}

/** No install of this test reaches the places or the PATH of whoever runs it. */
static void expect_scratch_places(const host_world *world) {
    runtime_places_answer places = SPISOR_INIT(runtime_places_answer);
    cJSON *refusal = NULL;
    cJSON *environment = world_environment(world);
    CHECK(runtime_resolve_places_answer(environment, &places, &refusal));
    check_text(places.portable, world->base.portable, "the portable place");
    check_text(places.state, world->base.state, "the state place");
    check_text(places.cache, world->base.cache, "the cache place");
    check_text(places.path_entries, world->base.entries, "the PATH entries");
    const runtime_places_definition *definition = runtime_places_definition_of();
    definition->release_answer(definition->context, &places);
    cJSON_Delete(environment);
    cJSON_Delete(refusal);
}

/** The launch ecosystem beside the second host, spisor-host's newest version carrying the starter of this build. */
static void start_starter_world(host_world *world, const char *label) {
    start_world_at(world, "starter", label);
    expect_scratch_places(world);
    install_fake_application(world);
    list_launch_catalog(world, "[]", 0);
    list_second_host(&world->base);
}

static void list_newest_spisor_host(host_world *world, const char *version) {
    catalog_item(&world->base, "spisor-host", "host", "native", version);
    write_catalog(&world->base);
}

/** A world whose set in use is of a spisor-host that carries the old starter, while the catalog lists the next one. */
static void start_world_before_the_update(host_world *world, const char *label) {
    start_starter_world(world, label);
    list_spisor_host_carrying(&world->base, OLD_VERSION, OLD_STARTER_PATH);
    write_catalog(&world->base);
    CHECK(world_install(world, NULL, NULL) == 0);
    CHECK(is_starter(world, OLD_STARTER_PATH));
    list_newest_spisor_host(world, NEW_VERSION);
}

static int run_index_install(host_world *world, program *run) {
    char *index = index_path_of(&world->base);
    const char *arguments[] = {"install", "--catalog", index, NULL};
    int code = world_run(world, run, arguments, NULL);
    spisor_memory_release(index);
    return code;
}

static void expect_spisor_host_in_use(const host_world *world, const char *version) {
    cJSON *set = recorded_set(world->base.cache);
    check_text(runtime_active_version(set, "spisor-host"), version, "the spisor-host in use");
    check_text(text_at(set, "host"), version, "the spisor-host the starter boots");
    cJSON_Delete(set);
}

static void expect_second_host_starts(host_world *world, const char *tag) {
    program run;
    const char *arguments[] = {SECOND_HOST, tag, "5", NULL};
    release_application(world, tag);
    int code = run_starter(world, &run, arguments);
    if (code != ANSWERED) {
        fprintf(stderr, "%s: the second host answered %d: %s\n", tag, code, run.err);
        check_failures++;
    }
    program_free(&run);
}

static void expect_second_host_unknown(host_world *world) {
    program run;
    const char *arguments[] = {SECOND_HOST, "unknown", "5", NULL};
    CHECK(run_starter(world, &run, arguments) == 1);
    expect_contains(run.err, "no host version is recorded for " SECOND_HOST, "all the old starter knows");
    program_free(&run);
}

static void expect_status_runs(host_world *world) {
    program run;
    const char *arguments[] = {"spisor-host", "status", NULL};
    CHECK(run_starter(world, &run, arguments) == 0);
    expect_contains(run.out, "\"hosts\"", "status ran");
    program_free(&run);
}

static void starts_a_program_the_old_starter_cannot_after_an_install(void) {
    host_world world;
    start_starter_world(&world, "installed");
    CHECK(world_install(&world, NULL, NULL) == 0);
    put_old_starter(&world);
#if defined(_WIN32)
    char *starter = starter_path_of(&world);
    char placed[DOWNLOAD_SHA256_HEX_SIZE];
    CHECK(spisor_sha256_file(starter, placed) == SPISOR_OK);
    check_text(placed, OLD_STARTER_SHA256, "the starter of the release itself");
    spisor_memory_release(starter);
#endif
    expect_second_host_unknown(&world);
    CHECK(world_install(&world, NULL, NULL) == 0);
    CHECK(is_starter(&world, SPISOR_BOOT_PATH));
    expect_second_host_starts(&world, "found");
    expect_status_runs(&world);
    finish_world(&world);
}

static void starts_it_after_an_update_too(void) {
    host_world world;
    start_world_before_the_update(&world, "updated");
    expect_second_host_unknown(&world);
    program run;
    const char *arguments[] = {"update", NULL};
    CHECK(world_run(&world, &run, arguments, NULL) == 0);
    CHECK(is_starter(&world, SPISOR_BOOT_PATH));
    expect_spisor_host_in_use(&world, NEW_VERSION);
    expect_second_host_starts(&world, "found");
    program_free(&run);
    finish_world(&world);
}

static void starts_it_after_an_install_over_the_set_of_the_release_before(void) {
    host_world world;
    start_world_before_the_update(&world, "over-a-set");
    CHECK(world_install(&world, NULL, NULL) == 0);
    CHECK(is_starter(&world, SPISOR_BOOT_PATH));
    expect_spisor_host_in_use(&world, NEW_VERSION);
    expect_second_host_starts(&world, "found");
    finish_world(&world);
}

static void leaves_a_starter_that_is_the_same_already_unwritten(void) {
    static const double LONG_AGO = 1700000000000.0;
    host_world world;
    start_starter_world(&world, "same");
    CHECK(world_install(&world, NULL, NULL) == 0);
    char *starter = starter_path_of(&world);
    set_modified(starter, LONG_AGO);
    CHECK(world_install(&world, NULL, NULL) == 0);
    double changed = 0;
    int out_of_memory = 0;
    CHECK(runtime_own_change(starter, &changed, &out_of_memory) && changed == LONG_AGO);
    spisor_memory_release(starter);
    finish_world(&world);
}

/** An application open under the old starter, which runs as long as it does on Windows. */
static void open_under_the_starter(host_world *world, program *launcher, const char *tag) {
    char *starter = starter_path_of(world);
    const char *arguments[] = {"spisor-host", "launch", LOADER_ID, tag, "5", NULL};
    world_start(world, launcher, starter, arguments, NULL, 0);
    cJSON_Delete(await_application(world, tag));
    spisor_memory_release(starter);
}

static void close_under_the_starter(host_world *world, program *launcher, const char *tag) {
    long background = await_holders(world, BACKGROUND_ID, 2);
    release_application(world, tag);
    CHECK(program_finish(launcher, 30000) == ANSWERED);
    CHECK(gone_within(background, INTERVAL_MILLISECONDS * 2 + STOP_ALLOWANCE));
    stop_if_alive(background);
    program_free(launcher);
}

static void replaces_a_starter_that_runs_and_sweeps_it_once_it_ended(void) {
    static const char ASIDE[] = "boot/spisor-boot" EXECUTABLE_ENDING ".old";
    host_world world;
    start_starter_world(&world, "running");
    CHECK(world_install(&world, NULL, NULL) == 0);
    put_old_starter(&world);
    program launcher;
    open_under_the_starter(&world, &launcher, "open");
    CHECK(world_install(&world, NULL, NULL) == 0);
    CHECK(is_starter(&world, SPISOR_BOOT_PATH));
    sweep(&world);
#if defined(_WIN32)
    CHECK(exists_in(world.base.cache, ASIDE));
#endif
    expect_second_host_starts(&world, "beside");
    close_under_the_starter(&world, &launcher, "open");
    sweep(&world);
    CHECK(!exists_in(world.base.cache, ASIDE));
    CHECK(is_starter(&world, SPISOR_BOOT_PATH));
    finish_world(&world);
}

static void leaves_the_starter_when_an_open_window_refuses_the_install(void) {
    host_world world;
    start_world_before_the_update(&world, "window");
    program launcher;
    open_under_the_starter(&world, &launcher, "open");
    program run;
    CHECK(run_index_install(&world, &run) == 1);
    expect_contains(run.err, "still runs what this install replaces", "refused for the window");
    CHECK(is_starter(&world, OLD_STARTER_PATH));
    expect_spisor_host_in_use(&world, OLD_VERSION);
    close_under_the_starter(&world, &launcher, "open");
    program_free(&run);
    finish_world(&world);
}

static void leaves_the_starter_when_an_item_is_missing(void) {
    host_world world;
    start_world_before_the_update(&world, "missing");
    list_loader(&world.base, LOADER_ID, "1.1.0", application_json(APPLICATION_ID, APPLICATION_ID, "{}"), "[]", 0,
                "[\"" BACKGROUND_ID "\"]");
    write_catalog(&world.base);
    char *served = runtime_joined(world.base.catalog, "files/" LOADER_ID "/1.1.0/host.json");
    CHECK(remove(served) == 0);
    program run;
    CHECK(run_index_install(&world, &run) == 1);
    expect_contains(run.out, "the installed ones stay in use", "refused for the item");
    CHECK(is_starter(&world, OLD_STARTER_PATH));
    expect_spisor_host_in_use(&world, OLD_VERSION);
    spisor_memory_release(served);
    program_free(&run);
    finish_world(&world);
}

static void starts_the_set_before_when_stopped_between_the_starter_and_the_switch(void) {
    host_world world;
    start_world_before_the_update(&world, "stopped");
    world.stops_before_switch = 1;
    program run;
    CHECK(run_index_install(&world, &run) == STOPPED);
    world.stops_before_switch = 0;
    CHECK(is_starter(&world, SPISOR_BOOT_PATH));
    expect_spisor_host_in_use(&world, OLD_VERSION);
    expect_status_runs(&world);
    expect_second_host_starts(&world, "stopped");
    program launcher;
    open_under_the_starter(&world, &launcher, "launched");
    close_under_the_starter(&world, &launcher, "launched");
    CHECK(world_install(&world, NULL, NULL) == 0);
    expect_spisor_host_in_use(&world, NEW_VERSION);
    expect_status_runs(&world);
    program_free(&run);
    finish_world(&world);
}

static void forbid_writing_in(const char *folder, int forbidden) {
#if defined(_WIN32)
    char command[2048];
    snprintf(command, sizeof command, "icacls \"%s\" %s >NUL", folder,
             forbidden ? "/deny *S-1-1-0:(WD)" : "/remove:d *S-1-1-0");
    CHECK(system(command) == 0);
#else
    CHECK(chmod(folder, forbidden ? 0555 : 0755) == 0);
#endif
}

static int writes_everywhere(void) {
#if defined(_WIN32)
    return 0;
#else
    return geteuid() == 0;
#endif
}

static void switches_nothing_when_the_starter_cannot_be_written(void) {
    if (writes_everywhere()) {
        fprintf(stderr, "root writes in every folder; the read-only one was not run\n");
        return;
    }
    host_world world;
    start_world_before_the_update(&world, "read-only");
    char *folder = runtime_joined(world.base.cache, "boot");
    forbid_writing_in(folder, 1);
    program run;
    int code = run_index_install(&world, &run);
    forbid_writing_in(folder, 0);
    CHECK(code == 1);
    cJSON *report = parsed(run.out);
    const cJSON *row = value_at(report, "unavailable")->child;
    char *starter = starter_path_of(&world);
    char message[2048];
    snprintf(message, sizeof message, "spisor-boot could not be put at %s", starter);
    check_text(text_at(row, "message"), message, "the file");
    check_text(text_at(row, "fix"), "make sure that this file and its folder can be written, then install again",
               "what to do");
    CHECK(is_starter(&world, OLD_STARTER_PATH));
    expect_spisor_host_in_use(&world, OLD_VERSION);
    expect_status_runs(&world);
    spisor_memory_release(starter);
    cJSON_Delete(report);
    program_free(&run);
    spisor_memory_release(folder);
    finish_world(&world);
}

#if defined(_WIN32)
/** Runs the program under bundles by its own path, as a fix names it to the user, with the NULL-ended arguments. */
static int run_installed_host(host_world *world, program *run, const char *const *arguments) {
    char rest[256];
    snprintf(rest, sizeof rest, "bundles/spisor-host/" NEW_VERSION "/%s/spisor-host.exe", runtime_platform_key());
    char *executable = runtime_joined(world->base.cache, rest);
    world_start(world, run, executable, arguments, NULL, 1);
    spisor_memory_release(executable);
    return program_finish(run, 60000);
}

static void start_world_without_a_starter(host_world *world, const char *label) {
    start_starter_world(world, label);
    CHECK(world_install(world, NULL, NULL) == 0);
    leave_no_starter(world);
}

static void puts_the_starter_back_when_a_command_runs_by_its_own_path(void) {
    host_world world;
    start_world_without_a_starter(&world, "gap-command");
    program run;
    const char *arguments[] = {"status", NULL};
    CHECK(run_installed_host(&world, &run, arguments) == 0);
    CHECK(is_starter(&world, SPISOR_BOOT_PATH));
    expect_second_host_starts(&world, "found");
    expect_status_runs(&world);
    program_free(&run);
    finish_world(&world);
}

/** The window that ran the starter set aside is still open, so the install is refused when it is tried again. */
static void puts_the_starter_back_also_when_the_next_install_is_refused(void) {
    host_world world;
    start_world_before_the_update(&world, "gap-window");
    program launcher;
    open_under_the_starter(&world, &launcher, "open");
    leave_no_starter(&world);
    program run;
    CHECK(run_index_install(&world, &run) == 1);
    expect_contains(run.err, "still runs what this install replaces", "refused for the window");
    CHECK(is_starter(&world, OLD_STARTER_PATH));
    expect_status_runs(&world);
    close_under_the_starter(&world, &launcher, "open");
    program_free(&run);
    finish_world(&world);
}

static void a_sweep_keeps_the_last_starter(void) {
    host_world world;
    start_world_without_a_starter(&world, "gap-sweep");
    sweep(&world);
    CHECK(is_starter(&world, SPISOR_BOOT_PATH));
    expect_second_host_starts(&world, "found");
    finish_world(&world);
}
#endif

int main(void) {
    user_path_guard guard;
    guard_user_path(&guard);
    starts_a_program_the_old_starter_cannot_after_an_install();
    starts_it_after_an_update_too();
    starts_it_after_an_install_over_the_set_of_the_release_before();
    leaves_a_starter_that_is_the_same_already_unwritten();
    replaces_a_starter_that_runs_and_sweeps_it_once_it_ended();
    leaves_the_starter_when_an_open_window_refuses_the_install();
    leaves_the_starter_when_an_item_is_missing();
    starts_the_set_before_when_stopped_between_the_starter_and_the_switch();
    switches_nothing_when_the_starter_cannot_be_written();
#if defined(_WIN32)
    puts_the_starter_back_when_a_command_runs_by_its_own_path();
    puts_the_starter_back_also_when_the_next_install_is_refused();
    a_sweep_keeps_the_last_starter();
#endif
    expect_user_path_unchanged(&guard);
    return check_summary("starter_replaced_test");
}
