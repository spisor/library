#if !defined(_WIN32)
#define _XOPEN_SOURCE 700
#endif

#include "cli/output.h"
#include "host_fixture.h"
#include "terminal_run.h"

#include "host_context.h"
#include "taken_commands.h"

/**
 * @file
 * `spisor-host open <loader> [words]`, what each command of a loader runs: bare in a terminal it shows the interface,
 * which can have the application started in its place; with words it is the application's, but for the loader's own
 * word; and without a terminal nothing ever waits at an interface.
 */

#define INTERFACE_ID "fixture-interface"
#define FIRST_COMMAND "firstcmd"
#define SECOND_COMMAND "secondcmd"
#define START_EXIT "90"

static void install_open_world(host_world *world, const char *label, const char *interface_setting) {
    start_world_at(world, "open", label);
    install_fake_application(world);
    list_launch_catalog(world, "[]", 0);
    list_interface(&world->base, INTERFACE_ID);
    write_catalog(&world->base);
    if (interface_setting != NULL) {
        set_portable(&world->base, "interface", cJSON_CreateString(interface_setting));
    }
    CHECK(world_install(world, NULL, world->bin) == 0);
    release_application(world, "ui");
}

static void expect_exit(int code, int expected, const program *run, const char *label) {
    if (code != expected) {
        fprintf(stderr, "%s: exited %d, expected %d: %s\n", label, code, expected, run->err);
        check_failures++;
    }
}

static void expect_argv(const host_world *world, const char *tag, const char *expected_json, const char *label) {
    cJSON *started = application_start(world, tag);
    cJSON *argv = cJSON_GetObjectItemCaseSensitive(started, "argv");
    if (strcmp(tag, "ui") == 0 && cJSON_GetArraySize(argv) > 1) {
        cJSON_ReplaceItemInArray(argv, 1, cJSON_CreateString("<runtime binary>"));
    }
    expect_json(argv, expected_json, label);
    cJSON_Delete(started);
}

static int never_started(const host_world *world, const char *tag) {
    cJSON *started = application_start(world, tag);
    int never = started == NULL;
    cJSON_Delete(started);
    return never;
}

/** Runs `open <loader>` with the interface ending with interface_exit and the application with application_exit. */
static int open_bare(host_world *world, program *run, const char *interface_exit, const char *application_exit) {
    static const char *const arguments[] = {"open", LOADER_ID, NULL};
    long pid = 0;
    world->interface_exit_code = interface_exit;
    world->application_exit_code = application_exit;
    return run_in_a_terminal(world, run, arguments, &pid);
}

static void a_bare_command_shows_the_interface_and_starts_nothing_else_when_the_user_leaves(void) {
    host_world world;
    program run;
    install_open_world(&world, "leave", NULL);
    expect_exit(open_bare(&world, &run, "0", "7"), 0, &run, "leaving");
    expect_argv(&world, "ui", "[\"ui\", \"<runtime binary>\", \"" LOADER_ID "\"]", "the interface");
    CHECK(never_started(&world, "bare"));
    program_free(&run);
    finish_world(&world);
}

static void starting_from_the_interface_runs_the_application_and_answers_its_exit_code(void) {
    host_world world;
    program run;
    install_open_world(&world, "start", NULL);
    expect_exit(open_bare(&world, &run, START_EXIT, "7"), 7, &run, "starting");
    expect_argv(&world, "bare", "[]", "the application starts without an argument");
    program_free(&run);
    finish_world(&world);
}

static void an_interface_that_fails_answers_its_own_exit_code_and_starts_nothing(void) {
    host_world world;
    program run;
    install_open_world(&world, "fails", NULL);
    expect_exit(open_bare(&world, &run, "3", "7"), 3, &run, "a failing interface");
    CHECK(never_started(&world, "bare"));
    program_free(&run);
    finish_world(&world);
}

static void without_a_terminal_a_bare_command_is_the_application(void) {
    host_world world;
    program run;
    install_open_world(&world, "no-terminal", NULL);
    world.application_exit_code = "5";
    const char *arguments[] = {"open", LOADER_ID, NULL};
    expect_exit(world_run(&world, &run, arguments, NULL), 5, &run, "a bare command in a script");
    CHECK(never_started(&world, "ui"));
    CHECK(!never_started(&world, "bare"));
    program_free(&run);
    finish_world(&world);
}

/** A terminal that calls itself dumb moves no cursor, so nothing could be drawn on it. */
static void a_terminal_that_cannot_be_drawn_on_starts_the_application(void) {
    host_world world;
    program run;
    install_open_world(&world, "dumb", NULL);
    world.terminal = "dumb";
    expect_exit(open_bare(&world, &run, "0", "6"), 6, &run, "a bare command on a dumb terminal");
    CHECK(never_started(&world, "ui") && !never_started(&world, "bare"));
    program_free(&run);
    finish_world(&world);
}

static void an_install_without_an_interface_starts_the_application(void) {
    host_world world;
    program run;
    install_open_world(&world, "headless", "none");
    expect_exit(open_bare(&world, &run, "0", "6"), 6, &run, "a headless install");
    CHECK(never_started(&world, "ui"));
    program_free(&run);
    finish_world(&world);
}

/** Whether `open <loader> words...` runs the application with exactly `expected`, tagged by the first of them. */
static void passes_on(host_world *world, const char *const *words, const char *expected, const char *tag) {
    const char *arguments[12] = {"open", LOADER_ID};
    size_t count = 2;
    program run;
    long pid = 0;
    for (; *words != NULL && count < 11; words++) {
        arguments[count++] = *words;
    }
    arguments[count] = NULL;
    release_application(world, tag);
    expect_exit(run_in_a_terminal(world, &run, arguments, &pid), 4, &run, tag);
    expect_argv(world, tag, expected, tag);
    program_free(&run);
}

static void words_that_are_not_the_loaders_reach_the_application_unchanged(void) {
    host_world world;
    install_open_world(&world, "words", NULL);
    world.application_exit_code = "4";
    passes_on(&world, (const char *const[]){"-p", "say hi", NULL}, "[\"-p\", \"say hi\"]", "-p");
    passes_on(&world, (const char *const[]){"-c", NULL}, "[\"-c\"]", "-c");
    passes_on(&world, (const char *const[]){"--resume", NULL}, "[\"--resume\"]", "--resume");
    passes_on(&world, (const char *const[]){"update", "", NULL}, "[\"update\", \"\"]", "update");
    passes_on(&world, (const char *const[]){"--", "loader", "providers", NULL}, "[\"loader\", \"providers\"]", "loader");
    CHECK(never_started(&world, "ui"));
    finish_world(&world);
}

static void the_loaders_word_opens_a_screen_and_starts_no_application(void) {
    host_world world;
    program run;
    long pid = 0;
    install_open_world(&world, "loader-word", NULL);
    world.interface_exit_code = "0";
    const char *screen[] = {"open", LOADER_ID, "loader", "providers", NULL};
    expect_exit(run_in_a_terminal(&world, &run, screen, &pid), 0, &run, "a screen");
    expect_argv(&world, "ui", "[\"ui\", \"<runtime binary>\", \"" LOADER_ID "\", \"--screen\", \"providers\"]",
                "the screen's interface");
    program_free(&run);
    const char *unknown[] = {"open", LOADER_ID, "loader", "providrs", NULL};
    CHECK(run_in_a_terminal(&world, &run, unknown, &pid) == CLI_EXIT_MISUSED);
    program_free(&run);
    CHECK(never_started(&world, "loader"));
    finish_world(&world);
}

static void the_loaders_word_without_a_terminal_is_refused_and_never_waits(void) {
    host_world world;
    program run;
    install_open_world(&world, "loader-word-script", NULL);
    const char *arguments[] = {"open", LOADER_ID, "loader", NULL};
    CHECK(world_run(&world, &run, arguments, NULL) == CLI_EXIT_MISUSED);
    expect_contains(run.err, "needs a terminal", "says why");
    CHECK(never_started(&world, "ui") && never_started(&world, "loader"));
    program_free(&run);
    finish_world(&world);
}

static void place_program(const host_world *world, const char *name) {
    char file[64];
    snprintf(file, sizeof file, "%s" EXECUTABLE_ENDING, name);
    char *path = runtime_joined(world->bin, file);
    copy_file(FAKE_APPLICATION_PATH, path);
    spisor_memory_release(path);
}

static int has_command(const host_world *world, const char *name) {
    char rest[80];
    snprintf(rest, sizeof rest, "bin/%s" EXECUTABLE_ENDING, name);
    return exists_in(world->base.state, rest);
}

static cJSON *install_two_commands(host_world *world, const char *label) {
    program run;
    start_world_at(world, "open", label);
    install_fake_application(world);
    list_launch_catalog(world, "[\"" FIRST_COMMAND "\", \"" SECOND_COMMAND "\"]", 0);
    place_program(world, FIRST_COMMAND);
    char *index = index_path_of(&world->base);
    const char *arguments[] = {"install", "--catalog", index, NULL};
    CHECK(world_run(world, &run, arguments, NULL) == 0);
    cJSON *report = parsed(run.out);
    program_free(&run);
    spisor_memory_release(index);
    return report;
}

static void a_taken_name_is_left_out_and_said_and_the_other_works(void) {
    host_world world;
    cJSON *report = install_two_commands(&world, "taken");
    const cJSON *loader = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(report, "loaders"), 0);
    const cJSON *refused = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(loader, "refusedCommands"), 0);
    expect_json(cJSON_GetObjectItemCaseSensitive(loader, "commands"), "[\"" SECOND_COMMAND "\"]", "what it got");
    check_text(text_at(refused, "name"), FIRST_COMMAND, "what was left out");
    expect_contains(text_at(refused, "message"), world.bin, "names what holds it");
    CHECK(!has_command(&world, FIRST_COMMAND) && has_command(&world, SECOND_COMMAND));
    cJSON_Delete(report);
    finish_world(&world);
}

static void a_taken_name_is_taken_over_once_named(void) {
    host_world world;
    program run;
    cJSON_Delete(install_two_commands(&world, "take"));
    char *index = index_path_of(&world.base);
    const char *arguments[] = {"install", "--catalog", index, "--take-command", FIRST_COMMAND, NULL};
    CHECK(world_run(&world, &run, arguments, NULL) == 0);
    CHECK(has_command(&world, FIRST_COMMAND) && has_command(&world, SECOND_COMMAND));
    spisor_memory_release(index);
    program_free(&run);
    finish_world(&world);
}

/** Told to take a command it cannot, the install says so by its exit code too, and everything else is installed. */
static void a_command_that_could_not_be_taken_is_an_install_left_undone(void) {
    host_world world;
    program run;
    cJSON_Delete(install_two_commands(&world, "untaken"));
    write_in(world.base.state, "bin/" FIRST_COMMAND EXECUTABLE_ENDING, "not of spisor\n");
    char *index = index_path_of(&world.base);
    const char *arguments[] = {"install", "--catalog", index, "--take-command", FIRST_COMMAND, NULL};
    expect_exit(world_run(&world, &run, arguments, NULL), 1, &run, "a command that could not be taken");
    expect_contains(run.err, FIRST_COMMAND " does not start " LOADER_ID, "says which one");
    CHECK(has_command(&world, SECOND_COMMAND));
    spisor_memory_release(index);
    program_free(&run);
    finish_world(&world);
}

/** A name no loader has is a slip of the user's, so nothing is installed and the names there are are told. */
static void a_command_nobody_has_is_refused_before_anything_is_installed(void) {
    host_world world;
    program run;
    start_world_at(&world, "open", "unknown-command");
    install_fake_application(&world);
    list_launch_catalog(&world, "[\"" FIRST_COMMAND "\", \"" SECOND_COMMAND "\"]", 0);
    char *index = index_path_of(&world.base);
    const char *arguments[] = {"install", "--catalog", index, "--take-command", "frstcmd", NULL};
    expect_exit(world_run(&world, &run, arguments, NULL), 2, &run, "a command nobody has");
    expect_contains(run.err, "frstcmd", "names the slip");
    expect_contains(run.err, FIRST_COMMAND ", " SECOND_COMMAND, "names the commands there are");
    CHECK(!has_command(&world, SECOND_COMMAND) && !exists_in(world.base.state, "hosts/" LOADER_ID ".json"));
    CHECK(!exists_in(world.base.portable, "settings.json"));
    spisor_memory_release(index);
    program_free(&run);
    finish_world(&world);
}

typedef struct scripted {
    const char *answer;
    char question[1024];
    int asked;
} scripted;

static char *answer_with(const char *question, void *context) {
    scripted *script = context;
    script->asked++;
    snprintf(script->question, sizeof script->question, "%s", question);
    return script->answer == NULL ? NULL : copy_text(script->answer);
}

static int approved_with(const host_context *context, const cJSON *loaders, const char *answer, scripted *script) {
    memset(script, 0, sizeof *script);
    script->answer = answer;
    cJSON *approved = host_approve_taken_commands(context, loaders, answer_with, script);
    int count = cJSON_GetArraySize(approved);
    cJSON_Delete(approved);
    return count;
}

static void only_a_yes_for_that_name_approves_taking_it(void) {
    host_world world;
    scripted script;
    cJSON *report = install_two_commands(&world, "ask");
    const cJSON *loaders = cJSON_GetObjectItemCaseSensitive(report, "loaders");
    cJSON *environment = world_environment(&world);
    host_context context;
    memset(&context, 0, sizeof context);
    context.state = world.base.state;
    context.environment = environment;
    CHECK(approved_with(&context, loaders, "y", &script) == 1 && script.asked == 1);
    expect_contains(script.question, FIRST_COMMAND, "asks for the name");
    expect_contains(script.question, world.bin, "names what it starts now");
#if defined(_WIN32)
    expect_contains(script.question, "renamed for that:\n  ", "names the files it would move");
    expect_contains(script.question, FIRST_COMMAND ".exe\nThey", "names nothing else");
#else
    expect_contains(script.question, "What it starts now is kept", "says that nothing is moved");
#endif
    CHECK(approved_with(&context, loaders, "YES", &script) == 1);
    CHECK(approved_with(&context, loaders, "", &script) == 0 && script.asked == 1);
    CHECK(approved_with(&context, loaders, "no", &script) == 0);
    CHECK(approved_with(&context, loaders, "yellow", &script) == 0);
    CHECK(approved_with(&context, loaders, NULL, &script) == 0);
    cJSON_Delete(environment);
    cJSON_Delete(report);
    finish_world(&world);
}

#if !defined(_WIN32)
/** A run without a window has a terminal it can open too, where nobody ever answers. */
static void nothing_is_asked_where_nobody_sees_it(void) {
    host_world world;
    program run;
    long pid = 0;
    cJSON_Delete(install_two_commands(&world, "unseen"));
    char *index = index_path_of(&world.base);
    const char *arguments[] = {"install", "--catalog", index, NULL};
    expect_exit(run_in_a_session(&world, &run, arguments, &pid, 0), 0, &run, "an install nobody sees");
    expect_contains(run.err, FIRST_COMMAND " does not start " LOADER_ID, "says who does not answer");
    expect_contains(run.err, "--take-command", "says how it is taken");
    CHECK(!has_command(&world, FIRST_COMMAND));
    spisor_memory_release(index);
    program_free(&run);
    finish_world(&world);
}
#else
/** A program that wrote its file again answers the name, which the report says and --take-command changes. */
static void a_name_taken_back_is_said_and_taken_again(void) {
    host_world world;
    program run;
    cJSON_Delete(install_two_commands(&world, "back"));
    char *index = index_path_of(&world.base);
    const char *taking[] = {"install", "--catalog", index, "--take-command", FIRST_COMMAND, NULL};
    CHECK(world_run(&world, &run, taking, NULL) == 0);
    program_free(&run);
    place_program(&world, FIRST_COMMAND);
    CHECK(world_run(&world, &run, (const char *const[]){"install", "--catalog", index, NULL}, NULL) == 0);
    cJSON *report = parsed(run.out);
    const cJSON *loader = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(report, "loaders"), 0);
    expect_json(cJSON_GetObjectItemCaseSensitive(loader, "commands"), "[\"" SECOND_COMMAND "\"]", "what is its own");
    expect_contains(run.err, world.bin, "says who answers");
    cJSON_Delete(report);
    program_free(&run);
    CHECK(world_run(&world, &run, taking, NULL) == 0);
    report = parsed(run.out);
    loader = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(report, "loaders"), 0);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(loader, "commands")) == 2);
    cJSON_Delete(report);
    program_free(&run);
    spisor_memory_release(index);
    finish_world(&world);
}
#endif

int main(void) {
    a_bare_command_shows_the_interface_and_starts_nothing_else_when_the_user_leaves();
    starting_from_the_interface_runs_the_application_and_answers_its_exit_code();
    an_interface_that_fails_answers_its_own_exit_code_and_starts_nothing();
    without_a_terminal_a_bare_command_is_the_application();
    a_terminal_that_cannot_be_drawn_on_starts_the_application();
    an_install_without_an_interface_starts_the_application();
    words_that_are_not_the_loaders_reach_the_application_unchanged();
    the_loaders_word_opens_a_screen_and_starts_no_application();
    the_loaders_word_without_a_terminal_is_refused_and_never_waits();
    a_taken_name_is_left_out_and_said_and_the_other_works();
    a_taken_name_is_taken_over_once_named();
    a_command_that_could_not_be_taken_is_an_install_left_undone();
    a_command_nobody_has_is_refused_before_anything_is_installed();
    only_a_yes_for_that_name_approves_taking_it();
#if !defined(_WIN32)
    nothing_is_asked_where_nobody_sees_it();
#else
    a_name_taken_back_is_said_and_taken_again();
#endif
    return check_summary("open_command_test");
}
