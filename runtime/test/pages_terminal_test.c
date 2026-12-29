#if !defined(_WIN32)
#define _XOPEN_SOURCE 700
#endif

#include "pages_world.h"
#include "pseudo_terminal.h"

#if !defined(_WIN32)
#include <dlfcn.h>
#endif

/**
 * @file
 * The shared pages as a user sees them: this test starts itself as a program in a terminal of its own, 80 and 50 columns
 * wide, over the library that answers `terminal.pages.0`, and types into it.
 */

#define PROGRAM_MODE "program"
#define ENTER "\r"
#define ESCAPE "\x1b"
#define DOWN "\x1b[B"
#define END_OF_RUN "\x03"
/** How many rows of the plugin's page stand above `hang`. */
#define HANG_ROW 9

static const char *itself;

/* The program. */

static void *terminal_answer(void) {
#if defined(_WIN32)
    HMODULE library = LoadLibraryA(TERMINAL_LIBRARY_PATH);
    return library == NULL ? NULL : (void *)(uintptr_t)GetProcAddress(library, "terminal_pages_table");
#else
    void *library = dlopen(TERMINAL_LIBRARY_PATH, RTLD_NOW);
    return library == NULL ? NULL : dlsym(library, "terminal_pages_table");
#endif
}

static const terminal_pages *terminal_service(void) {
    const void *(*answer)(void) = NULL;
    void *found = terminal_answer();
    memcpy(&answer, &found, sizeof answer);
    return answer == NULL ? NULL : answer();
}

typedef struct passed_on {
    const terminal_program *program;
} passed_on;

static spisor_status pass_tell(void *context, const char *page) {
    const terminal_program *program = ((passed_on *)context)->program;
    return program->tell(program->context, page);
}

static spisor_status pass_chosen(void *context, const char *page, const char *row, const char *key) {
    const terminal_program *program = ((passed_on *)context)->program;
    return program->chosen(program->context, page, row, key);
}

static spisor_status pass_filled(void *context, const char *page, const char *field, const char *value) {
    const terminal_program *program = ((passed_on *)context)->program;
    return program->filled(program->context, page, field, value);
}

static spisor_status pass_left(void *context, const char *page) {
    const terminal_program *program = ((passed_on *)context)->program;
    return program->left(program->context, page);
}

static spisor_status pass_draw(void *context, const char *page, const char *area, uint32_t columns, uint32_t lines) {
    const terminal_program *program = ((passed_on *)context)->program;
    return program->draw(program->context, page, area, columns, lines);
}

static size_t inherited_environment(runtime_variable *variables) {
    static const char *const names[] = {"HOME", "USERPROFILE", "SPISOR_HOME", "SPISOR_STATE", "SPISOR_CACHE",
                                        "SPISOR_FIXTURE_REPORT", "SPISOR_FIXTURE_MARK", "SPISOR_FIXTURE_PIDS",
                                        "SPISOR_SECRETS"};
    size_t count = sizeof names / sizeof *names;
    for (size_t index = 0; index < count; index++) {
        variables[index] = (runtime_variable){names[index], getenv(names[index])};
        if (variables[index].value == NULL) {
            fprintf(stderr, "%s is not set\n", names[index]);
            exit(10);
        }
    }
    return count;
}

static int stop_program(const char *what, const spisor_refusal *refusal) {
    fprintf(stderr, "%s: %s\n", what, refusal->detail == NULL ? "no reason" : refusal->detail);
    return 11;
}

/** What a program that shows the pages does, its first page the one named. */
static int run_program(const char *page) {
    runtime_variable environment[9];
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    terminal_options options = SPISOR_INIT(terminal_options);
    terminal_ending ending = SPISOR_INIT(terminal_ending);
    passed_on passed = {NULL};
    terminal_program program = {(uint32_t)sizeof program, &passed, pass_tell, pass_chosen, pass_filled, pass_left, pass_draw};
    runtime_pages_open_argument argument = SPISOR_INIT(runtime_pages_open_argument);
    runtime_pages_handle *pages = NULL;
    terminal_opened *opened = NULL;
    const terminal_pages *terminal = terminal_service();
    if (terminal == NULL) {
        return stop_program(TERMINAL_LIBRARY_PATH, &refusal);
    }
    options.name = "orchard";
    options.page = page;
    if (terminal->open(terminal->context, &options, &program, &opened, &argument.writer, &refusal) != SPISOR_OK) {
        return stop_program("open", &refusal);
    }
    argument.prefix = PREFIX;
    argument.environment_count = inherited_environment(environment);
    argument.environment = environment;
    argument.host_id = LOADER;
    if (pages_service()->open(NULL, &argument, &pages, &passed.program, &refusal) != SPISOR_OK) {
        return stop_program("pages", &refusal);
    }
    spisor_status status = terminal->run(terminal->context, opened, &ending, &refusal);
    pages_service()->close(NULL, pages);
    terminal->close(terminal->context, opened);
    return status == SPISOR_OK ? 0 : stop_program("run", &refusal);
}

/* The user. */

static void set_variable(const char *name, const char *value) {
#if defined(_WIN32)
    CHECK(SetEnvironmentVariableA(name, value));
#else
    CHECK(setenv(name, value, 1) == 0);
#endif
}

static void start_at(pseudo_terminal *terminal, int columns, const char *page) {
    size_t count = 0;
    const runtime_variable *environment = pages_environment(&count);
    for (size_t index = 0; index < count; index++) {
        set_variable(environment[index].name, environment[index].value);
    }
    terminal_start(terminal, columns, itself, PROGRAM_MODE, page);
}

/** Ends the program and the world it ran in, and checks what it never may have written. */
static void finish_at(pseudo_terminal *terminal) {
    terminal_type_bytes(terminal, END_OF_RUN);
    CHECK(terminal_finish(terminal) == 0);
    CHECK(strstr(terminal->written, KEY) == NULL);
    spisor_memory_release(terminal->written);
    CHECK(results_left() == 0);
    finish_pages_world();
}

static void press_down(pseudo_terminal *terminal, int times) {
    for (int time = 0; time < times; time++) {
        terminal_press(terminal, DOWN);
    }
}

static void shows_the_plugins_and_one_of_them(int columns) {
    pseudo_terminal terminal;
    start_pages_world("terminal-plugins");
    start_at(&terminal, columns, PLUGINS_PAGE);
    terminal_wait_for(&terminal, "Orchard");
    CHECK(terminal_shows(&terminal, "Plugins") && terminal_shows(&terminal, "State") && terminal_shows(&terminal, "1.0.0"));
    terminal_press(&terminal, ENTER);
    terminal_wait_for(&terminal, "How deep");
    CHECK(terminal_shows(&terminal, "Settings") && terminal_shows(&terminal, "Token") && terminal_shows(&terminal, "Save"));
    terminal_press(&terminal, ESCAPE);
    terminal_wait_for(&terminal, "State");
    finish_at(&terminal);
}

static void switches_a_plugin_off_by_the_key_of_its_row(int columns) {
    pseudo_terminal terminal;
    start_pages_world("terminal-key");
    start_at(&terminal, columns, PLUGINS_PAGE);
    terminal_wait_for(&terminal, "switch off");
    CHECK(terminal_shows(&terminal, "open"));
    terminal_press(&terminal, "o");
    terminal_press(&terminal, "f");
    terminal_wait_for(&terminal, "No, leave it on");
    terminal_press(&terminal, DOWN);
    terminal_wait_for(&terminal, "switch it off");
    terminal_press(&terminal, ENTER);
    terminal_wait_for(&terminal, "It is off.");
    terminal_press(&terminal, ESCAPE);
    terminal_wait_for(&terminal, "switch on");
    finish_at(&terminal);
}

static void keeps_a_typed_secret_off_the_screen(int columns) {
    pseudo_terminal terminal;
    start_pages_world("terminal-secret");
    start_at(&terminal, columns, ACTION_PAGE("tell-secret"));
    terminal_wait_for(&terminal, "endpoint");
    terminal_type(&terminal, "near");
    terminal_press(&terminal, DOWN);
    terminal_type(&terminal, KEY);
    CHECK(!terminal_shows(&terminal, KEY));
    terminal_press(&terminal, DOWN);
    terminal_press(&terminal, ENTER);
    terminal_wait_for(&terminal, "It did not work");
    finish_at(&terminal);
}

static void keeps_a_typed_secret_off_the_screen_after_a_crash(int columns) {
    pseudo_terminal terminal;
    start_pages_world("terminal-crash");
    start_at(&terminal, columns, PLUGIN_PAGE);
    terminal_wait_for(&terminal, "Token");
    press_down(&terminal, 2);
    terminal_type(&terminal, KEY);
    CHECK(!terminal_shows(&terminal, KEY));
    terminal_kill(&terminal);
    CHECK(!terminal_shows(&terminal, KEY));
    terminal_release(&terminal);
    CHECK(terminal.written_length > 0 && strstr(terminal.written, KEY) == NULL);
    spisor_memory_release(terminal.written);
    finish_pages_world();
}

static void asks_one_question_more(int columns) {
    pseudo_terminal terminal;
    start_pages_world("terminal-ask");
    start_at(&terminal, columns, ACTION_PAGE("ask-place"));
    terminal_wait_for(&terminal, "name");
    terminal_type(&terminal, "ulm");
    terminal_press(&terminal, DOWN);
    terminal_press(&terminal, ENTER);
    terminal_wait_for(&terminal, "which?");
    terminal_wait_for(&terminal, "tags");
    terminal_type(&terminal, "river");
    terminal_press(&terminal, DOWN);
    terminal_press(&terminal, ENTER);
    terminal_wait_for(&terminal, "Done.");
    finish_at(&terminal);
}

static void stands_on_no_before_more_is_reached(int columns) {
    pseudo_terminal terminal;
    start_pages_world("terminal-reach");
    start_at(&terminal, columns, ACTION_PAGE("add-place"));
    terminal_wait_for(&terminal, "url");
    terminal_type(&terminal, "ulm");
    terminal_press(&terminal, DOWN);
    terminal_type(&terminal, "https://ulm.test");
    terminal_press(&terminal, DOWN);
    terminal_press(&terminal, ENTER);
    terminal_wait_for(&terminal, "No, leave it");
    CHECK(terminal_shows(&terminal, "may then reach"));
    terminal_press(&terminal, ENTER);
    terminal_wait_for(&terminal, "url");
    CHECK(!exists_in(scratch, "report.json"));
    terminal_press(&terminal, ENTER);
    terminal_wait_for(&terminal, "No, leave it");
    terminal_press(&terminal, DOWN);
    terminal_press(&terminal, ENTER);
    terminal_wait_for(&terminal, "Done.");
    CHECK(exists_in(scratch, "report.json"));
    finish_at(&terminal);
}

static void switch_the_plugin_off(void) {
    static pages_world world;
    open_pages_of(&world, LOADER);
    book_open(&world.book, PLUGIN_PAGE);
    book_choose(&world.book, "switch-off");
    book_choose(&world.book, "yes");
    book_end(&world.book);
    close_pages_of(&world);
}

static void stands_on_no_before_a_plugin_is_on(int columns) {
    pseudo_terminal terminal;
    start_pages_world("terminal-switch");
    switch_the_plugin_off();
    start_at(&terminal, columns, PLUGIN_PAGE);
    terminal_wait_for(&terminal, "Switch on");
    terminal_press(&terminal, ENTER);
    terminal_wait_for(&terminal, "No, leave it");
    CHECK(terminal_shows(&terminal, "network, connect") && terminal_shows(&terminal, "setting places"));
    terminal_press(&terminal, ENTER);
    terminal_wait_for(&terminal, "It is not on.");
    terminal_press(&terminal, ENTER);
    terminal_wait_for(&terminal, "No, leave it");
    terminal_press(&terminal, DOWN);
    terminal_press(&terminal, ENTER);
    terminal_wait_for(&terminal, "It is on.");
    finish_at(&terminal);
}

static void leaving_a_page_stops_its_action(int columns) {
    pseudo_terminal terminal;
    start_pages_world("terminal-leave");
    start_at(&terminal, columns, PLUGINS_PAGE);
    terminal_wait_for(&terminal, "Orchard");
    terminal_press(&terminal, ENTER);
    terminal_wait_for(&terminal, "How deep");
    press_down(&terminal, HANG_ROW);
    terminal_press(&terminal, ENTER);
    terminal_wait_for(&terminal, "Working...");
    wait_until_it_hangs();
    terminal_press(&terminal, ESCAPE);
    terminal_wait_for(&terminal, "Greet");
    expect_nothing_hangs(PATIENCE_MILLISECONDS);
    finish_at(&terminal);
}

static void ending_the_program_stops_its_action(int columns) {
    pseudo_terminal terminal;
    start_pages_world("terminal-end");
    start_at(&terminal, columns, ACTION_PAGE("hang"));
    terminal_wait_for(&terminal, "hang");
    terminal_press(&terminal, ENTER);
    terminal_wait_for(&terminal, "Working...");
    wait_until_it_hangs();
    terminal_type_bytes(&terminal, END_OF_RUN);
    CHECK(terminal_finish(&terminal) == 0);
    expect_nothing_hangs(0);
    CHECK(results_left() == 0);
    spisor_memory_release(terminal.written);
    finish_pages_world();
}

int main(int count, char **arguments) {
    static const int widths[] = {80, 50};
    itself = arguments[0];
    if (count == 3 && strcmp(arguments[1], PROGRAM_MODE) == 0) {
        return run_program(arguments[2]);
    }
    for (size_t index = 0; index < 2; index++) {
        shows_the_plugins_and_one_of_them(widths[index]);
        switches_a_plugin_off_by_the_key_of_its_row(widths[index]);
        keeps_a_typed_secret_off_the_screen(widths[index]);
        keeps_a_typed_secret_off_the_screen_after_a_crash(widths[index]);
        asks_one_question_more(widths[index]);
        stands_on_no_before_more_is_reached(widths[index]);
        stands_on_no_before_a_plugin_is_on(widths[index]);
        leaving_a_page_stops_its_action(widths[index]);
        ending_the_program_stops_its_action(widths[index]);
    }
    return check_summary("pages_terminal_test");
}
