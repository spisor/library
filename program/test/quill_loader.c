#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <signal.h>
#include <unistd.h>
#endif

#include "cli/output.h"
#include "cli/refusal.h"
#include "program/cache_files.h"
#include "program/environment.h"
#include "program/layers.h"
#include "program/page_table.h"
#include "program/pages.h"
#include "program/program.h"
#include "program/service_refusal.h"
#include "runtime/changes.h"
#include "runtime/hosts.h"
#include "runtime/pages.h"
#include "runtime/src/pause.h"
#include "runtime/test/page_book.h"
#include "spisor/allocation.h"

#if defined(_WIN32)
#include "cli/arguments.h"
#endif

/**
 * @file
 * quill-loader <word>: `register` as an install starts it; `open` registers what is left, says so in the signals folder
 * and stays until it is released there; `show` shows its pages and prints what came of them; `pages` prints whether something draws; `plugins` prints the page of its
 * plugins; `action` runs one of a plugin's; `layers` asks how its layers start; `session` opens them, prints how they stand and what a launch
 * inside it has of the user's, and stays until it is released; `files` prints where the files lie an entry
 * may name; `signals` prints who takes a signal its own thread holds back. Files in the signals folder tell it what has
 * become of Quill, and where to wait or end.
 */

#define OPENED_CODE 5
#define LONGEST_WAIT_MILLISECONDS 240000

static void signal_path(char *path, size_t size, const char *name) {
    const char *signals = getenv("FAKE_APPLICATION_SIGNALS");
    snprintf(path, size, "%s/%s", signals == NULL ? "." : signals, name);
}

static int is_signalled(const char *name) {
    char path[2048];
    signal_path(path, sizeof path, name);
    FILE *file = fopen(path, "rb");
    if (file != NULL) {
        fclose(file);
    }
    return file != NULL;
}

static void give_signal(const char *name) {
    char path[2048];
    signal_path(path, sizeof path, name);
    FILE *file = fopen(path, "wb");
    if (file != NULL) {
        fclose(file);
    }
}

static void wait_for(const char *name) {
    for (int waited = 0; !is_signalled(name) && waited < LONGEST_WAIT_MILLISECONDS; waited += 20) {
        runtime_pause_milliseconds(20);
    }
}

/** The id of the program, which its file is called by, since more than one host is made of it. */
static char own_id[128];

static void take_own_id(const char *program) {
    const char *name = program;
    for (const char *at = program; *at != 0; at++) {
        name = *at == '/' || *at == '\\' ? at + 1 : name;
    }
    snprintf(own_id, sizeof own_id, "%.*s", (int)strcspn(name, "."), name);
}

#ifdef QUILL_IS_HELD
#define KILLED_CODE 9

void program_reached(const char *step);

/** At <id>.<step>.hold says that it is there and waits for a go; at <id>.<step>.die ends as one that is killed. */
void program_reached(const char *step) {
    char name[256];
    snprintf(name, sizeof name, "%s.%s.hold", own_id, step);
    if (is_signalled(name)) {
        snprintf(name, sizeof name, "%s.%s.held", own_id, step);
        give_signal(name);
        snprintf(name, sizeof name, "%s.%s.go", own_id, step);
        wait_for(name);
    }
    snprintf(name, sizeof name, "%s.%s.die", own_id, step);
    if (is_signalled(name)) {
        _Exit(KILLED_CODE);
    }
}
#endif

static int refuse(spisor_program *program, cJSON *refusal) {
    spisor_program_close(program);
    return cli_refuse(refusal);
}

/**
 * spisor_program_register, or only what is left of it, for a home below the user's and an entry of one folder, a file
 * in it and, when the signals ask for it, a member of Quill's settings.json.
 */
static int register_quill(spisor_program *program, int is_open, cJSON **refusal) {
    const spisor_program_home_place places[2] = {{"QUILL_HOME", NULL, 0}, {NULL, own_id, 0}};
    char root[2100];
    char file[2200];
    char *home = spisor_program_find_home(program, places, 2, refusal);
    if (home == NULL) {
        return 0;
    }
    snprintf(root, sizeof root, "%s/spisor", home);
    snprintf(file, sizeof file, "%s/entry.txt", root);
    runtime_change folder = SPISOR_INIT(runtime_change);
    runtime_change change = SPISOR_INIT(runtime_change);
    folder.kind = RUNTIME_CHANGE_KIND_DIRECTORY;
    folder.path = root;
    change.kind = RUNTIME_CHANGE_KIND_FILE;
    change.path = file;
    change.content = is_signalled("quill.changed") ? "another entry of Quill\n" : "the entry of Quill\n";
    char settings[2100];
    static const char *const PLUGINS_KEY[] = {"enabledPlugins", "quill"};
    spisor_value enabled = {.kind = SPISOR_VALUE_BOOLEAN, .boolean = 1};
    runtime_change setting = SPISOR_INIT(runtime_change);
    snprintf(settings, sizeof settings, "%s/settings.json", home);
    setting.kind = RUNTIME_CHANGE_KIND_JSON_KEY;
    setting.file = settings;
    setting.key = PLUGINS_KEY;
    setting.key_count = 2;
    setting.value = &enabled;
    setting.create = 1;
    runtime_settled_change changes[3] = {{&folder}, {&change}, {&setting}};
    spisor_program_registration registration = {home, 0, root, changes, is_signalled("quill.settings") ? 3 : 2};
    int is_done = is_open ? spisor_program_finish_registration(program, &registration, refusal)
                          : spisor_program_register(program, &registration, NULL, refusal);
    spisor_memory_release(home);
    return is_done;
}

/** Adds a line to a file of the signals folder, which counts how often a program was started to register. */
static void note_registration(void) {
    char path[2048];
    signal_path(path, sizeof path, "registrations");
    FILE *file = fopen(path, "ab");
    if (file != NULL) {
        fputc('+', file);
        fclose(file);
    }
}

static int answer_install(spisor_program *program) {
    cJSON *refusal = NULL;
    note_registration();
    if (is_signalled("register.silent")) {
        spisor_program_close(program);
        return 7;
    }
    if (is_signalled("quill.refuses")) {
        static const char *const FULL = "Quill has no room for a loader";
        cJSON *refused = cli_refusal(&FULL, 1, "make room for Quill");
        spisor_program_refuse(program, refused);
        return refuse(program, refused);
    }
    spisor_program_say(program, "Quill\x1b[2J was looked for", "say where Quill is");
    if (is_signalled("register.tells")) {
        spisor_program_say(program, spisor_program_variable(spisor_program_environment(program), "SPISOR_STATE"), NULL);
    }
    int is_done = is_signalled("quill.missing")
                      ? spisor_program_report_missing(program, "no Quill was found", "install Quill", &refusal)
                      : register_quill(program, 0, &refusal);
    if (!is_done) {
        return refuse(program, refusal);
    }
    spisor_program_close(program);
    return 0;
}

static int stay_open(spisor_program *program) {
    cJSON *refusal = NULL;
    const runtime_hosts_definition *hosts = spisor_program_service(program, "hosts.2", 1, &refusal);
    if (hosts == NULL || !register_quill(program, 1, &refusal)) {
        return refuse(program, refusal);
    }
    char version[64];
    snprintf(version, sizeof version, "Quill %s", spisor_program_version(program));
    spisor_program_say_passing(program, version, NULL);
    spisor_program_say(program, "Quill is open", NULL);
    give_signal("open.opened");
    wait_for("open.release");
    spisor_program_say_again(program);
    spisor_program_close(program);
    return OPENED_CODE;
}

/** Prints how many layers of the program's plugins start, as a layer that is started again by itself asks. */
static int show_layers(spisor_program *program) {
    cJSON *refusal = NULL;
    const runtime_hosts_definition *hosts = spisor_program_service(program, "hosts.2", 1, &refusal);
    if (hosts == NULL) {
        return refuse(program, refusal);
    }
    runtime_hosts_layer_start_argument argument = SPISOR_INIT(runtime_hosts_layer_start_argument);
    runtime_hosts_layer_start_answer answer = SPISOR_INIT(runtime_hosts_layer_start_answer);
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    runtime_variable *variables =
        spisor_program_variables(spisor_program_environment(program), &argument.environment_count);
    argument.environment = variables;
    argument.loader_id = own_id;
    argument.mode = RUNTIME_HOSTS_LAYER_SERVE;
    spisor_status status = hosts->layer_start(hosts->context, &argument, &answer, &why);
    if (status == SPISOR_OK) {
        printf("%d layers start\n", (int)answer.layer_count);
    } else {
        fprintf(stderr, "%s\n", why.detail == NULL ? "out of memory" : why.detail);
    }
    hosts->release_layer_start_answer(hosts->context, &answer);
    hosts->release_refusal(hosts->context, &why);
    spisor_memory_release(variables);
    spisor_program_close(program);
    return status == SPISOR_OK ? 0 : 1;
}

static spisor_status hear(void *context, const char *line, const char *fix, uint32_t is_passing) {
    (is_passing ? spisor_program_say_passing : spisor_program_say)(context, line, fix);
    return SPISOR_OK;
}

static spisor_status end_when_signalled(void *context, uint32_t wait) {
    (void)context;
    (void)wait;
    return is_signalled("session.stop") ? SPISOR_REFUSED : SPISOR_OK;
}

static void print_plugins(spisor_program_layers *layers) {
    runtime_layers_look_answer looked;
    if (spisor_program_layers_look(layers, &looked)) {
        for (size_t index = 0; index < looked.plugin_count; index++) {
            const char *stands = looked.plugins[index].standing == RUNTIME_LAYERS_SERVES ? "serves" : "is away";
            printf("%s %s\n", looked.plugins[index].id, stands);
        }
    }
    spisor_program_layers_release_look(layers, &looked);
}

/** Changes QUILL_INK for its application and prints what a launch inside that finds the user had; 0 with *refusal set. */
static int print_users(spisor_program *program, const spisor_program_layers_launch *launch, cJSON **refusal) {
    cJSON *given = cJSON_Duplicate(launch->environment, 1);
    spisor_program_layers_launch inner = {launch->loader, launch->command, given, 0};
    spisor_program_users_environment users = {NULL, NULL, 0};
    int is_found = given != NULL && spisor_program_set_variable(given, "QUILL_INK", "of the session") &&
                   spisor_program_add_launch_note(program, launch, given, launch->environment, NULL, refusal) &&
                   spisor_program_find_users_environment(program, &inner, &users, refusal);
    if (is_found) {
        printf("inside %s, the user's %s\n", spisor_program_variable(given, "QUILL_INK"),
               spisor_program_variable(users.variables, "QUILL_INK"));
    }
    spisor_program_free_users_environment(&users);
    cJSON_Delete(given);
    return is_found;
}

static int hold_session(spisor_program *program) {
    runtime_layers_caller caller = {sizeof caller, program, hear, end_when_signalled};
    spisor_program_layers_launch launch = {own_id, "quill", spisor_program_environment(program), 0};
    spisor_program_layers *layers = NULL;
    cJSON *refusal = NULL;
    spisor_program_layers_outcome outcome = spisor_program_layers_open(program, &launch, &caller, &layers, &refusal);
    if (outcome == SPISOR_PROGRAM_LAYERS_FAILED) {
        return refuse(program, refusal);
    }
    if (outcome == SPISOR_PROGRAM_LAYERS_STOPPED) {
        puts("stopped");
    } else {
        const char *address = spisor_program_layers_door(layers)->address;
        printf("front door %s\n", address == NULL ? "without an address" : address);
        print_plugins(layers);
        if (!print_users(program, &launch, &refusal)) {
            cli_refuse(refusal);
        }
        fflush(stdout);
        give_signal("session.opened");
        wait_for("session.release");
        spisor_program_layers_close(layers);
    }
    spisor_program_close(program);
    return OPENED_CODE;
}

static void print_freed(char *text) {
    puts(text == NULL ? "out of memory" : text);
    spisor_memory_release(text);
}

/** Prints what an entry may be told of the folders the program goes by. */
static int show_files(spisor_program *program) {
    const char *cache = spisor_program_cache(program);
    puts(spisor_program_state(program));
    print_freed(spisor_program_starter(cache));
    print_freed(spisor_program_set_file(cache));
    print_freed(spisor_program_mend_fix(cache));
    spisor_program_close(program);
    return 0;
}

static int show_pages(spisor_program *program) {
    cJSON *refusal = NULL;
    const void *pages = spisor_program_pages(program, "runtime.testing", 1, &refusal);
    if (refusal != NULL) {
        return refuse(program, refusal);
    }
    puts(pages == NULL ? "nothing draws" : "something draws");
    if (spisor_program_service(program, "quill.nothing", 1, &refusal) == NULL) {
        cli_print_refusal(refusal);
    }
    cJSON_Delete(refusal);
    spisor_program_close(program);
    return 0;
}

static spisor_status open_plugins(const spisor_program *program, const runtime_pages_definition *pages, page_book *book,
                                  runtime_pages_handle **opened) {
    runtime_pages_open_argument argument = SPISOR_INIT(runtime_pages_open_argument);
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    runtime_variable *variables =
        spisor_program_variables(spisor_program_environment(program), &argument.environment_count);
    argument.writer = &book->writer;
    argument.prefix = "quill/";
    argument.environment = variables;
    argument.host_id = own_id;
    spisor_status status = pages->open(pages->context, &argument, opened, &book->program, &why);
    if (status != SPISOR_OK) {
        fprintf(stderr, "%s\n", why.detail == NULL ? "out of memory" : why.detail);
    }
    pages->release_refusal(pages->context, &why);
    spisor_memory_release(variables);
    return status;
}

/** Prints the page of the program's plugins, made by the runtime it loaded. */
static int show_plugins(spisor_program *program) {
    static page_book book;
    cJSON *refusal = NULL;
    const runtime_pages_definition *pages = spisor_program_service(program, "pages.0", 1, &refusal);
    runtime_pages_handle *opened = NULL;
    if (pages == NULL) {
        return refuse(program, refusal);
    }
    book_start(&book);
    spisor_status status = open_plugins(program, pages, &book, &opened);
    if (status == SPISOR_OK) {
        book_open(&book, "quill/plugins");
        fputs(book.sheet, stdout);
        book_end(&book);
        pages->close(pages->context, opened);
    }
    spisor_program_close(program);
    return status == SPISOR_OK && check_failures == 0 ? 0 : 1;
}

/** Quill's own page `home` and those about its plugins, in one terminal. */
typedef struct quill_pages {
    spisor_program *program;
    spisor_program_page_table table;
    terminal_program own;
    const terminal_writer *writer;
    const runtime_pages_definition *service;
    runtime_pages_handle *opened;
} quill_pages;

static spisor_status tell_home(void *context, const char *page) {
    static const char *const ROWS[] = {"plugins", "write"};
    const terminal_writer *writer = ((const quill_pages *)context)->writer;
    (void)page;
    for (size_t index = 0; index < sizeof ROWS / sizeof *ROWS; index++) {
        terminal_row row = SPISOR_INIT(terminal_row);
        row.id = ROWS[index];
        row.label = ROWS[index];
        writer->row(writer->context, &row);
    }
    return SPISOR_OK;
}

static spisor_status choose_home(void *context, const char *page, const char *row, const char *key) {
    const quill_pages *pages = context;
    (void)page, (void)key;
    if (strcmp(row, "write") == 0) {
        spisor_program_leave_pages(pages->program, OPENED_CODE);
        return SPISOR_OK;
    }
    return pages->writer->go(pages->writer->context, "quill/plugins");
}

static spisor_status leave_home(void *context, const char *page) {
    (void)context, (void)page;
    return SPISOR_OK;
}

static const terminal_program *prepare_quill(void *context, cJSON **refusal) {
    quill_pages *pages = context;
    fputs("prepares, ", stdout);
    const char *id = is_signalled("show.lacks") ? "quill.nothing" : "pages.0";
    pages->service = spisor_program_service(pages->program, id, 1, refusal);
    pages->own = (terminal_program){.size = sizeof pages->own, .context = pages, .tell = tell_home, .chosen = choose_home,
                                    .left = leave_home};
    spisor_program_start_page_table(&pages->table);
    return pages->service == NULL ? NULL : &pages->table.program;
}

static int open_quill(void *context, const terminal_writer *writer, cJSON **refusal) {
    quill_pages *pages = context;
    const terminal_program *plugins = NULL;
    runtime_pages_open_argument argument = SPISOR_INIT(runtime_pages_open_argument);
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    runtime_variable *variables =
        spisor_program_variables(spisor_program_environment(pages->program), &argument.environment_count);
    pages->writer = writer;
    argument.writer = writer;
    argument.prefix = "quill/";
    argument.environment = variables;
    argument.host_id = is_signalled("show.unnamed") ? NULL : own_id;
    spisor_status status = pages->service->open(pages->service->context, &argument, &pages->opened, &plugins, &why);
    *refusal = status == SPISOR_OK ? NULL : spisor_program_service_refusal("quill", status, &why);
    pages->service->release_refusal(pages->service->context, &why);
    spisor_memory_release(variables);
    return status == SPISOR_OK &&
           spisor_program_add_page_part(&pages->table, (spisor_program_page_part){"quill/", plugins}) &&
           spisor_program_add_page_part(&pages->table, (spisor_program_page_part){"", &pages->own});
}

static void close_quill(void *context, int is_ended_by_signal) {
    quill_pages *pages = context;
    int is_terminal_open = pages->writer != NULL && pages->writer->changed(pages->writer->context) == SPISOR_OK;
    if (pages->opened != NULL) {
        pages->service->close(pages->service->context, pages->opened);
    }
    printf("closes %s%s, ", is_terminal_open ? "in the terminal" : "without a terminal",
           is_ended_by_signal ? " by a signal" : "");
}

static int show_quill(spisor_program *program) {
    quill_pages pages = {.program = program};
    spisor_program_shown_pages shown = {"quill", "home", &pages, prepare_quill, open_quill, close_quill};
    spisor_program_pages_ending ending;
    cJSON *refusal = NULL;
    spisor_program_pages_outcome outcome = spisor_program_show_pages(program, &shown, &ending, &refusal);
    if (outcome == SPISOR_PROGRAM_PAGES_FAILED) {
        return refuse(program, refusal);
    }
    puts(outcome == SPISOR_PROGRAM_PAGES_UNSEEN ? "unseen" : ending.is_asked ? "asked" : "ended");
    spisor_program_leave_pages(program, 1);
    spisor_program_close(program);
    return ending.code;
}

#if !defined(_WIN32)
static volatile sig_atomic_t is_taken;

static void take(int number) {
    (void)number;
    is_taken = 1;
}

/** Prints whether a signal this thread holds back still waits for it, or another thread of the program took it. */
static int show_signals(spisor_program *program) {
    struct sigaction action;
    sigset_t held;
    sigset_t pending;
    memset(&action, 0, sizeof action);
    action.sa_handler = take;
    sigemptyset(&action.sa_mask);
    sigaction(SIGUSR1, &action, NULL);
    sigemptyset(&held);
    sigaddset(&held, SIGUSR1);
    sigprocmask(SIG_BLOCK, &held, NULL);
    kill(getpid(), SIGUSR1);
    runtime_pause_milliseconds(200);
    sigpending(&pending);
    puts(!is_taken && sigismember(&pending, SIGUSR1) == 1 ? "left to the program" : "taken by another thread");
    spisor_program_close(program);
    return 0;
}
#endif

static int run(int count, char **arguments) {
    static const cli_program SPEAKER = {"quill-loader", NULL, NULL};
    spisor_program *program = NULL;
    cJSON *refusal = NULL;
    cli_speak_for(&SPEAKER);
    take_own_id(arguments[0]);
    if (!spisor_program_open(&program, count - 1, arguments + 1, &refusal)) {
        return cli_refuse(refusal);
    }
    if (spisor_program_is_registering(program)) {
        return answer_install(program);
    }
    if (count > 1 && strcmp(arguments[1], "action") == 0) {
        int code = spisor_program_action(program, count - 2, arguments + 2);
        spisor_program_close(program);
        return code;
    }
    if (count > 1 && strcmp(arguments[1], "layers") == 0) {
        return show_layers(program);
    }
    if (count > 1 && strcmp(arguments[1], "session") == 0) {
        return hold_session(program);
    }
    if (count > 1 && strcmp(arguments[1], "files") == 0) {
        return show_files(program);
    }
    if (count > 1 && strcmp(arguments[1], "plugins") == 0) {
        return show_plugins(program);
    }
    if (count > 1 && strcmp(arguments[1], "show") == 0) {
        return show_quill(program);
    }
#if !defined(_WIN32)
    if (count > 1 && strcmp(arguments[1], "signals") == 0) {
        return show_signals(program);
    }
#endif
    return count > 1 && strcmp(arguments[1], "pages") == 0 ? show_pages(program) : stay_open(program);
}

#if defined(_WIN32)

int wmain(int count, wchar_t **wide) {
    char **arguments = cli_utf8_arguments(count, wide);
    int code = arguments == NULL ? 2 : run(count, arguments);
    cli_free_arguments(arguments, count);
    return code;
}

#else

int main(int count, char **arguments) {
    return run(count, arguments);
}

#endif
