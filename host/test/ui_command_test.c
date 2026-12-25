#if !defined(_WIN32)
#define _XOPEN_SOURCE 700
#endif

#include "host_fixture.h"
#include "terminal_run.h"

#include "host_output.h"
#include "spisor/allocation.h"
#include "pause.h"

/**
 * @file
 * `spisor-host ui` as a person runs it: in a terminal it starts the entry of the interface item the install chose,
 * whatever that item is called, with the command line every interface takes, and refuses on a headless install with a
 * fix naming the `interface` setting and the catalog's interface items; without a terminal it refuses. The interface
 * here is the fake application, which records how it was started.
 */

#define INTERFACE_ID "fixture-interface"
#define OTHER_INTERFACE_ID "other-interface"

/**
 * The launch ecosystem with the interfaces `ids` lists, `interface_setting` set first unless NULL, installed, the
 * install answering 0 unless two interfaces and no setting leave the interface reported unavailable.
 */
static void install_ui_world(host_world *world, const char *label, const char *const *ids,
                             const char *interface_setting) {
    start_world_at(world, "ui", label);
    install_fake_application(world);
    list_launch_catalog(world, "[]", 0);
    for (const char *const *id = ids; id != NULL && *id != NULL; id++) {
        list_interface(&world->base, *id);
    }
    write_catalog(&world->base);
    if (interface_setting != NULL) {
        set_portable(&world->base, "interface", cJSON_CreateString(interface_setting));
    }
    int unchosen = interface_setting == NULL && ids != NULL && ids[0] != NULL && ids[1] != NULL;
    CHECK((world_install(world, NULL, world->bin) == 0) != unchosen);
}

static int run_ui(host_world *world, program *run, const char *const *arguments) {
    const char *command[8] = {"ui"};
    size_t count = 1;
    for (; arguments != NULL && *arguments != NULL && count < 7; arguments++) {
        command[count++] = *arguments;
    }
    command[count] = NULL;
    return world_run(world, run, command, NULL);
}

/** `ui` with the arguments in a terminal, the interface ending as soon as it started; *pid as run_in_a_terminal says. */
static int run_ui_in_a_terminal(host_world *world, program *run, const char *loader_id, long *pid) {
    const char *arguments[] = {"ui", loader_id, NULL};
    release_application(world, "ui");
    return run_in_a_terminal(world, run, arguments, pid);
}

static void expect_interface_arguments(const host_world *world, const char *expected_json, const char *label) {
    cJSON *started = application_start(world, "ui");
    cJSON *argv = cJSON_GetObjectItemCaseSensitive(started, "argv");
    const char *binary = cJSON_GetStringValue(cJSON_GetArrayItem(argv, 1));
    CHECK(binary != NULL && strstr(binary, RUNTIME_FIXTURE_BINARY) != NULL);
    if (binary != NULL) {
        cJSON_ReplaceItemInArray(argv, 1, cJSON_CreateString("<runtime binary>"));
    }
    expect_json(argv, expected_json, label);
    cJSON_Delete(started);
}

static void without_a_terminal_it_refuses_and_says_to_run_it_in_one(void) {
    static const char *const interfaces[] = {INTERFACE_ID, NULL};
    static const char *const loader[] = {LOADER_ID, NULL};
    host_world world;
    program run;
    install_ui_world(&world, "no-terminal", interfaces, NULL);
    for (int with_loader = 0; with_loader < 2; with_loader++) {
        CHECK(run_ui(&world, &run, with_loader ? loader : NULL) == HOST_EXIT_REFUSED);
        expect_contains(run.err, "the interface needs a terminal to be shown in", "why it refuses");
        expect_contains(run.err, "fix: run the command again in a terminal", "what to do");
        program_free(&run);
    }
    CHECK(application_start(&world, "ui") == NULL);
    finish_world(&world);
}

static void a_loader_s_interface_is_started_with_its_id(void) {
    static const char *const interfaces[] = {INTERFACE_ID, NULL};
    host_world world;
    program run;
    long pid = 0;
    install_ui_world(&world, "loader", interfaces, NULL);
    CHECK(run_ui_in_a_terminal(&world, &run, LOADER_ID, &pid) == HOST_EXIT_DONE);
    expect_interface_arguments(&world, "[\"ui\", \"<runtime binary>\", \"" LOADER_ID "\"]", "a loader's interface");
    program_free(&run);
    finish_world(&world);
}

/**
 * In a terminal the interface runs in spisor-host's place: on POSIX exec'd as the same process, on
 * Windows its child that spisor-host waits for, and either way its exit code is the command's.
 */
static void in_a_terminal_the_interface_runs_in_place_and_answers_its_exit_code(void) {
    static const char *const interfaces[] = {INTERFACE_ID, NULL};
    host_world world;
    program run;
    install_ui_world(&world, "terminal", interfaces, NULL);
    world.application_exit_code = TERMINAL_EXIT_CODE;
    long pid = 0;
    unsigned code = (unsigned)run_ui_in_a_terminal(&world, &run, NULL, &pid);
    if (code != TERMINAL_EXIT_VALUE) {
        fprintf(stderr, "the terminal run exited %u, expected %u: %s\n", code, TERMINAL_EXIT_VALUE, run.err);
        check_failures++;
    }
    expect_interface_arguments(&world, "[\"ui\", \"<runtime binary>\"]", "the terminal start");
#if !defined(_WIN32)
    cJSON *started = application_start(&world, "ui");
    CHECK(started_pid(started) == pid);
    cJSON_Delete(started);
#endif
    program_free(&run);
    finish_world(&world);
}

static void the_interface_the_setting_chooses_starts_when_the_catalog_lists_two(void) {
    static const char *const interfaces[] = {INTERFACE_ID, OTHER_INTERFACE_ID, NULL};
    host_world world;
    program run;
    long pid = 0;
    install_ui_world(&world, "chosen", interfaces, OTHER_INTERFACE_ID);
    CHECK(run_ui_in_a_terminal(&world, &run, NULL, &pid) == HOST_EXIT_DONE);
    expect_interface_arguments(&world, "[\"ui\", \"<runtime binary>\"]", "the chosen interface");
    program_free(&run);
    finish_world(&world);
}

static void expect_refused_with(const program *run, int code, const char *message_part, const char *fix_part,
                                const char *label) {
    if (code != HOST_EXIT_REFUSED) {
        fprintf(stderr, "%s: exited %d, expected a refusal\n", label, code);
        check_failures++;
    }
    expect_contains(run->err, message_part, label);
    expect_contains(run->err, fix_part, label);
    expect_contains(run->err, "interface setting", label);
}

static void a_headless_install_refuses_naming_the_setting_and_the_catalogs_interfaces(void) {
    static const char *const interfaces[] = {INTERFACE_ID, NULL};
    host_world world;
    program run;
    int code;
    long pid = 0;
    install_ui_world(&world, "headless-none", interfaces, "none");
    code = run_ui_in_a_terminal(&world, &run, NULL, &pid);
    expect_refused_with(&run, code, "interface setting is none", INTERFACE_ID,
                        "an install the setting made headless");
    CHECK(application_start(&world, "ui") == NULL);
    program_free(&run);
    finish_world(&world);
    install_ui_world(&world, "headless-unlisted", NULL, NULL);
    code = run_ui_in_a_terminal(&world, &run, NULL, &pid);
    expect_refused_with(&run, code, "lists no interface item", "add a catalog source",
                        "an install whose catalog lists no interface");
    program_free(&run);
    finish_world(&world);
}

static void a_refusal_exits_with_the_code_refused_exit_names_and_a_code_out_of_range_is_a_misuse(void) {
    static const char *const interfaces[] = {INTERFACE_ID, NULL};
    host_world world;
    program run;
    install_ui_world(&world, "refused-exit", interfaces, NULL);
    const char *mapped[] = {"--refused-exit", "2", "ui", LOADER_ID, NULL};
    CHECK(world_run(&world, &run, mapped, NULL) == 2);
    expect_contains(run.err, "needs a terminal", "the refusal is still printed");
    program_free(&run);
    const char *zero[] = {"--refused-exit", "0", "ui", NULL};
    CHECK(world_run(&world, &run, zero, NULL) == HOST_EXIT_MISUSED);
    expect_contains(run.err, "--refused-exit takes a code from 1 to 255", "names the range");
    program_free(&run);
    const char *missing[] = {"--refused-exit", NULL};
    CHECK(world_run(&world, &run, missing, NULL) == HOST_EXIT_MISUSED);
    program_free(&run);
    CHECK(application_start(&world, "ui") == NULL);
    finish_world(&world);
}

static void two_interfaces_and_none_chosen_are_refused_naming_both(void) {
    static const char *const interfaces[] = {INTERFACE_ID, OTHER_INTERFACE_ID, NULL};
    host_world world;
    program run;
    int code;
    long pid = 0;
    install_ui_world(&world, "unchosen", interfaces, NULL);
    code = run_ui_in_a_terminal(&world, &run, NULL, &pid);
    expect_refused_with(&run, code, OTHER_INTERFACE_ID, INTERFACE_ID,
                        "two interfaces and none chosen");
    program_free(&run);
    finish_world(&world);
}

static void an_argument_it_does_not_take_is_a_misuse(void) {
    static const char *const interfaces[] = {INTERFACE_ID, NULL};
    host_world world;
    program run;
    install_ui_world(&world, "misuse", interfaces, NULL);
    const char *arguments[] = {LOADER_ID, "--tabs", NULL};
    CHECK(run_ui(&world, &run, arguments) == HOST_EXIT_MISUSED);
    program_free(&run);
    const char *window[] = {"--window", NULL};
    CHECK(run_ui(&world, &run, window) == HOST_EXIT_MISUSED);
    program_free(&run);
    const char *two_loaders[] = {LOADER_ID, LOADER_ID, NULL};
    CHECK(run_ui(&world, &run, two_loaders) == HOST_EXIT_MISUSED);
    program_free(&run);
    CHECK(application_start(&world, "ui") == NULL);
    finish_world(&world);
}

int main(void) {
    without_a_terminal_it_refuses_and_says_to_run_it_in_one();
    a_loader_s_interface_is_started_with_its_id();
    the_interface_the_setting_chooses_starts_when_the_catalog_lists_two();
    in_a_terminal_the_interface_runs_in_place_and_answers_its_exit_code();
    a_headless_install_refuses_naming_the_setting_and_the_catalogs_interfaces();
    two_interfaces_and_none_chosen_are_refused_naming_both();
    a_refusal_exits_with_the_code_refused_exit_names_and_a_code_out_of_range_is_a_misuse();
    an_argument_it_does_not_take_is_a_misuse();
    return check_summary("ui_command_test");
}
