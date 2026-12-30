#include "native_host_fixture.h"
#include "old_starter.h"

#include "active_set.h"
#include "boot_stub.h"
#include "hosts_start.h"
#include "recorded_hints.h"
#include "run_records.h"
#include "session_layers.h"
#include "runnable.h"

/**
 * @file
 * The frame a native host stands on, proven by the loader of an invented editor called Quill, which links it alone: an
 * install stores it with the real runtime and has it register itself, and it is then started from the cache.
 */

#define OPENED 5
#define CLOSING "close every Quill window"
#define FRAME_MEMBERS                                                                                                 \
    "\"commands\": [\"quill\"], \"frontDoor\": \"" QUILL_FRONT_DOOR "\", \"requires\": [\"" QUILL_PLUGIN "\"], "      \
    "\"libraries\": [\"runtime\"], \"pages\": \"" QUILL_PAGES "\", \"closing\": \"" CLOSING "\""
#define ENTRY QUILL_ID "/spisor/entry.txt"
#define SETTINGS QUILL_ID "/settings.json"
#define SETTINGS_FIX "settings.json, or move it away, then try again"
#define QUILL_HOME_VARIABLE "QUILL_HOME"
#define NIB_ID "nib-loader"
#define STOPPED 70
#define KILLED 9
/** Long enough for a program that finishes an install, which takes 20 seconds under the sanitizers. */
#define WAIT_MILLISECONDS 120000

static char *declaration_text(const char *path) {
    size_t length = 0;
    return (char *)spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
}

/** Lists the library id at version with the declaration and the binary built here. */
static void list_built_library(install_base *base, const char *id, const char *version, const char *declaration,
                               const char *binary, const char *name) {
    char *text = declaration_text(declaration);
    cJSON *item = catalog_item(base, id, "library", NULL, version);
    list_file(base, item, id, version, "library.json", text, 1);
    list_platform_copy(base, item, id, version, name, binary);
    spisor_memory_release(text);
}

static void list_quill_loader(install_base *base, const char *version, const char *program) {
    char core[256];
    snprintf(core, sizeof core, "%s/%s", runtime_platform_key(), WEIVEL_CORE_NAME);
    list_native_program(base, QUILL_ID, version, QUILL_LABEL, program, FRAME_MEMBERS);
    list_platform_copy(base, cJSON_GetObjectItemCaseSensitive(base->items, QUILL_ID), QUILL_ID, version, core,
                       WEIVEL_CORE_PATH);
}

static void make_home(const host_world *world, const char *id) {
    char *home = runtime_joined(world->base.user, id);
    CHECK(spisor_make_directories(home) == SPISOR_OK);
    spisor_memory_release(home);
}

/** Lists the host of the language every plugin here is in, with a program that runs. */
static void list_layer_program(install_base *base) {
    static const char *const HOST = "{\"entry\": \"program" EXECUTABLE_ENDING "\", \"runtime\": \"native\"}";
    list_language_host(base, "fixture-one", "native", "1.0.0", HOST);
    cJSON *files = cJSON_GetObjectItemCaseSensitive(listed_version(base, "fixture-one-host", "1.0.0"), "files");
    cJSON_AddItemToObject(files, "program" EXECUTABLE_ENDING,
                          served_copy(base, "fixture-one-host", "1.0.0", "program" EXECUTABLE_ENDING,
                                      LAYER_FIXTURE_PATH));
}

/** The library that draws, as this build knows it. */
typedef struct drawing_library {
    const char *declaration;
    const char *path;
    const char *name;
} drawing_library;

static void start_program_world_drawn_by(host_world *world, const char *label, const char *program,
                                         const drawing_library *drawing) {
    start_world_at(world, "program", label);
    expect_scratch_places(world);
    make_home(world, QUILL_ID);
    list_native_world(&world->base);
    list_layer_program(&world->base);
    list_built_library(&world->base, "runtime", "1.0.0", RUNTIME_DECLARATION_PATH, RUNTIME_PATH, RUNTIME_BINARY_NAME);
    list_built_library(&world->base, QUILL_PAGES, "1.0.0", drawing->declaration, drawing->path, drawing->name);
    list_plugin(&world->base, QUILL_FRONT_DOOR, "1.0.0", "fixture-one");
    list_plugin(&world->base, QUILL_PLUGIN, "1.0.0", "fixture-one");
    list_quill_loader(&world->base, "1.0.0", program);
    write_catalog(&world->base);
}

static void start_program_world(host_world *world, const char *label, const char *program) {
    static const drawing_library PAGES = {PAGES_DECLARATION_PATH, PAGES_PATH, PAGES_NAME};
    start_program_world_drawn_by(world, label, program, &PAGES);
}

/** expect_install under environment, which is freed. */
static void expect_install_under(host_world *world, cJSON *environment, int code, const char *said, const char *label) {
    char *index = index_path_of(&world->base);
    const char *arguments[] = {"install", "--catalog", index, "--host", QUILL_ID, NULL};
    char streams[32];
    program run;
    snprintf(streams, sizeof streams, "run-%d", ++world->runs);
    prepare_program(&run, world->streams, streams);
    cJSON *list = strings_of(arguments);
    program_start(&run, SPISOR_HOST_PATH, list, environment, world->base.root, 1);
    int answered = program_finish(&run, WAIT_MILLISECONDS);
    if (answered != code || (said != NULL && strstr(run.out, said) == NULL && strstr(run.err, said) == NULL)) {
        fprintf(stderr, "%s: install answered %d, expected %d and \"%s\":\n%s\n%s\n", label, answered, code,
                said == NULL ? "" : said, run.out, run.err);
        check_failures++;
    }
    program_free(&run);
    cJSON_Delete(list);
    cJSON_Delete(environment);
    spisor_memory_release(index);
}

/** Expects an install with Quill's host to end with code, saying said when that is not NULL. */
static void expect_install(host_world *world, int code, const char *said, const char *label) {
    expect_install_under(world, world_environment(world), code, said, label);
}

static char *program_path(const host_world *world, const char *version) {
    char *key = runtime_executable_key(QUILL_ID, runtime_platform_key());
    const char *segments[5] = {world->base.cache, "bundles", QUILL_ID, version, key};
    char *path = runtime_joined_segments(segments, 5);
    spisor_memory_release(key);
    return path;
}

/** Starts version as the starter does, which makes it runnable first where the install was stopped before that. */
static void start_program(host_world *world, program *run, const char *version, const char *word) {
    const char *arguments[] = {word, NULL};
    char *path = program_path(world, version);
    runtime_make_runnable(path);
    world_start(world, run, path, arguments, NULL, 1);
    spisor_memory_release(path);
}

/** Expects the program that runs to end with code, having said said on standard error. */
static void expect_ended(program *run, int code, const char *said, const char *label) {
    int answered = program_finish(run, WAIT_MILLISECONDS);
    if (answered != code) {
        fprintf(stderr, "%s: the program answered %d, not %d: %s\n", label, answered, code, run->err);
        check_failures++;
    }
    if (said != NULL) {
        expect_contains(run->err, said, label);
    }
    program_free(run);
}

static void expect_signal(const host_world *world, const char *name) {
    double started = runtime_now_milliseconds();
    while (!exists_in(world->signals, name) && runtime_now_milliseconds() - started < WAIT_MILLISECONDS) {
        runtime_pause_milliseconds(20);
    }
    if (!exists_in(world->signals, name)) {
        fprintf(stderr, "the program never gave the signal %s\n", name);
        check_failures++;
    }
}

static void expect_registered_alone(const host_world *world, const char *version, const char *label) {
    cJSON *registration = registration_in(world, QUILL_ID);
    check_text(text_at(registration, "version"), version, label);
    cJSON_Delete(registration);
}

static void expect_registered(const host_world *world, const char *version, const char *label) {
    cJSON *registration = registration_in(world, QUILL_ID);
    cJSON *set = recorded_set(world->base.cache);
    check_text(text_at(registration, "version"), version, label);
    if (cJSON_HasObjectItem(cJSON_GetObjectItemCaseSensitive(set, "unfinished"), "nativeHosts")) {
        fprintf(stderr, "%s: the host is still to be registered\n", label);
        check_failures++;
    }
    CHECK(exists_in(world->base.user, ENTRY));
    cJSON_Delete(set);
    cJSON_Delete(registration);
}

static int count_live_runs(const host_world *world) {
    int has_newer = 0;
    cJSON *runs = runtime_live_runs(world->base.state, runtime_now_milliseconds(), &has_newer);
    int count = cJSON_GetArraySize(runs);
    cJSON_Delete(runs);
    return count;
}

static void an_install_has_it_register_itself_and_its_command_starts_it(void) {
    host_world world;
    program run;
    const char *arguments[] = {QUILL_ID, "open", NULL};
    const char *status[] = {"status", NULL};
    start_program_world(&world, "registers", QUILL_LOADER_PATH);
    expect_install(&world, 0, "Quill\\x1b[2J was looked for", "what it said is in the report");
    expect_registered(&world, "1.0.0", "after the install");
    CHECK(world_run(&world, &run, status, NULL) == 0);
    expect_contains(run.out, "\"label\": \"" QUILL_LABEL "\"", "status names what the host says it is called");
    program_free(&run);
    CHECK(count_live_runs(&world) == 0);
    put_old_starter(&world);
    expect_install(&world, 0, "say where Quill is", "what to do about it, over a starter that starts spisor-host alone");
    write_in(world.signals, "open.release", "");
    CHECK(run_starter(&world, &run, arguments) == OPENED);
    const char *said = strstr(run.err, "Quill is open");
    CHECK(said != NULL && strstr(said + 1, "Quill is open") != NULL);
    const char *passed = strstr(run.err, "Quill 1.0.0");
    CHECK(passed != NULL && strstr(passed + 1, "Quill 1.0.0") == NULL);
    program_free(&run);
    CHECK(count_live_runs(&world) == 0);
    finish_world(&world);
}

static void a_missing_application_is_done(void) {
    host_world world;
    start_program_world(&world, "missing", QUILL_LOADER_PATH);
    write_in(world.signals, "quill.missing", "");
    expect_install(&world, 0, "no Quill was found", "without the application");
    cJSON *registration = registration_in(&world, QUILL_ID);
    CHECK(registration == NULL);
    cJSON_Delete(registration);
    finish_world(&world);
}

static void what_a_program_refuses_is_the_reason_of_the_install(void) {
    static const char *const SAID[] = {
        "\"message\": \"" QUILL_HOME_VARIABLE " is \\\"quill\\\", which is a relative path",
        "\"fix\": \"set " QUILL_HOME_VARIABLE " to an absolute path, or unset it\""};
    host_world world;
    start_program_world(&world, "homeless", QUILL_LOADER_PATH);
    for (size_t index = 0; index < sizeof SAID / sizeof *SAID; index++) {
        cJSON *environment = world_environment(&world);
        cJSON_AddStringToObject(environment, QUILL_HOME_VARIABLE, "quill");
        expect_install_under(&world, environment, 1, SAID[index], "with a relative home");
    }
    write_in(world.signals, "quill.refuses", "");
    expect_install(&world, 1, "\"fix\": \"make room for Quill\"", "what the program refuses itself");
    finish_world(&world);
}

/** Runs register with the flags of the world's install but for the one at left_out, and expects it to refuse. */
static void expect_register_refused(host_world *world, int left_out, const char *said) {
    char *results = runtime_joined(world->base.state, "results");
    char *result = runtime_joined(results, "1-1-1.json");
    char *path = program_path(world, "1.0.0");
    const char *flags[4][2] = {{"--result", result}, {"--portable", world->base.portable},
                               {"--state", world->base.state}, {"--cache", world->base.cache}};
    const char *arguments[10] = {"register"};
    int count = 1;
    program run;
    for (int index = 0; index < 4; index++) {
        if (index != left_out) {
            arguments[count++] = flags[index][0];
            arguments[count++] = flags[index][1];
        }
    }
    CHECK(spisor_make_directories(results) == SPISOR_OK);
    world_start(world, &run, path, arguments, NULL, 1);
    expect_ended(&run, 1, said, said);
    if (left_out == 0) {
        CHECK(!exists_in(results, "1-1-1.json"));
    } else {
        char *written = text_in(results, "1-1-1.json");
        expect_contains(written, "\"refused\"", said);
        expect_contains(written, said, said);
        spisor_memory_release(written);
        CHECK(remove(result) == 0);
    }
    spisor_memory_release(path);
    spisor_memory_release(result);
    spisor_memory_release(results);
}

static void register_goes_by_the_folders_it_was_handed_alone(void) {
    host_world world;
    start_program_world(&world, "folders", QUILL_LOADER_PATH);
    write_in(world.signals, "quill.missing", "");
    expect_install(&world, 0, NULL, "without the application");
    char *missing = runtime_joined(world.signals, "quill.missing");
    CHECK(remove(missing) == 0);
    spisor_memory_release(missing);
    expect_register_refused(&world, 0, "register needs --result");
    expect_register_refused(&world, 1, "register needs --portable");
    expect_register_refused(&world, 2, "register needs --state");
    expect_register_refused(&world, 3, "register needs --cache");
    cJSON *registration = registration_in(&world, QUILL_ID);
    CHECK(registration == NULL);
    cJSON_Delete(registration);
    finish_world(&world);
}

static void its_environment_names_the_folders_it_was_handed(void) {
    host_world world;
    program run;
    start_program_world(&world, "handed", QUILL_LOADER_PATH);
    expect_install(&world, 0, NULL, "the first install");
    write_in(world.signals, "register.tells", "");
    char *results = runtime_joined(world.base.state, "results");
    char *result = runtime_joined(results, "1-1-1.json");
    char *path = program_path(&world, "1.0.0");
    char *state = world.base.state;
    const char *arguments[] = {"register", "--result", result, "--portable", world.base.portable,
                               "--state",  state,      "--cache", world.base.cache, NULL};
    CHECK(spisor_make_directories(results) == SPISOR_OK);
    world.base.state = runtime_joined(world.base.root, "another");
    world_start(&world, &run, path, arguments, NULL, 1);
    expect_ended(&run, 0, state, "the state it was handed");
    spisor_memory_release(world.base.state);
    world.base.state = state;
    spisor_memory_release(path);
    spisor_memory_release(result);
    spisor_memory_release(results);
    finish_world(&world);
}

/** Expects no install to replace the running program or what it loads, and no sweep to take either. */
static void expect_kept(host_world *world, const char *label) {
    list_quill_loader(&world->base, "1.1.0", QUILL_LOADER_HELD_PATH);
    write_catalog(&world->base);
    expect_install(world, 1, CLOSING, label);
    list_quill_loader(&world->base, "1.0.0", QUILL_LOADER_HELD_PATH);
    list_built_library(&world->base, "runtime", "1.1.0", RUNTIME_DECLARATION_PATH, RUNTIME_PATH, RUNTIME_BINARY_NAME);
    write_catalog(&world->base);
    expect_install(world, 1, CLOSING, label);
    sweep(world);
    CHECK(exists_in(world->base.cache, "bundles/" QUILL_ID "/1.0.0/host.json"));
    CHECK(exists_in(world->base.cache, "libraries/runtime/1.0.0"));
}

static void it_is_recorded_before_anything_else(void) {
    host_world world;
    program run;
    start_program_world(&world, "recorded", QUILL_LOADER_HELD_PATH);
    expect_install(&world, 0, NULL, "the first install");
    write_in(world.signals, QUILL_ID ".recorded.hold", "");
    write_in(world.signals, "open.release", "");
    start_program(&world, &run, "1.0.0", "open");
    expect_signal(&world, QUILL_ID ".recorded.held");
    CHECK(count_live_runs(&world) == 1);
    expect_kept(&world, "before it read the set");
    write_in(world.signals, QUILL_ID ".recorded.go", "");
    expect_ended(&run, OPENED, NULL, "once it goes on");
    expect_install(&world, 0, NULL, "once it ended");
    finish_world(&world);
}

static void it_holds_back_an_install_while_it_only_waits(void) {
    host_world world;
    program run;
    start_program_world(&world, "waiting", QUILL_LOADER_HELD_PATH);
    expect_install(&world, 0, NULL, "the first install");
    start_program(&world, &run, "1.0.0", "open");
    expect_signal(&world, "open.opened");
    expect_kept(&world, "while a page is open");
    write_in(world.signals, "open.release", "");
    expect_ended(&run, OPENED, NULL, "once it is closed");
    CHECK(count_live_runs(&world) == 0);
    finish_world(&world);
}

static void one_an_update_overtook_says_to_start_it_again(void) {
    host_world world;
    program run;
    start_program_world(&world, "overtaken", QUILL_LOADER_PATH);
    expect_install(&world, 0, NULL, "the first install");
    list_quill_loader(&world.base, "1.1.0", QUILL_LOADER_PATH);
    write_catalog(&world.base);
    expect_install(&world, 0, NULL, "the update");
    start_program(&world, &run, "1.0.0", "open");
    expect_ended(&run, 1, "start it again", "the version before");
    expect_registered(&world, "1.1.0", "the newer one stays registered");
    CHECK(count_live_runs(&world) == 0);
    finish_world(&world);
}

static void it_refuses_to_run_outside_of_its_install(void) {
    host_world world;
    program run;
    const char *arguments[] = {"open", NULL};
    start_program_world(&world, "outside", QUILL_LOADER_PATH);
    expect_install(&world, 0, NULL, "the first install");
    char *copied = runtime_joined(world.bin, "quill-loader" EXECUTABLE_ENDING);
    copy_file(QUILL_LOADER_PATH, copied);
    world_start(&world, &run, copied, arguments, NULL, 1);
    expect_ended(&run, 1, "is not where an install stores a program", "a copy elsewhere");
    char *cache = world.base.cache;
    char *path = program_path(&world, "1.0.0");
    world.base.cache = runtime_joined(world.base.root, "another-cache");
    CHECK(spisor_make_directories(world.base.cache) == SPISOR_OK);
    world_start(&world, &run, path, arguments, NULL, 1);
    expect_ended(&run, 1, "and the set it is to run with in", "an environment that names another install");
    spisor_memory_release(world.base.cache);
    world.base.cache = cache;
    spisor_memory_release(path);
    spisor_memory_release(copied);
    finish_world(&world);
}

static void a_library_cut_short_is_refused(void) {
    host_world world;
    program run;
    char rest[512];
    start_program_world(&world, "cut-short", QUILL_LOADER_PATH);
    expect_install(&world, 0, NULL, "the first install");
    snprintf(rest, sizeof rest, "libraries/runtime/1.0.0/%s/%s", runtime_platform_key(), RUNTIME_BINARY_NAME);
    char *binary = runtime_joined(world.base.cache, rest);
    size_t length = 0;
    uint8_t *bytes = spisor_read_file_reporting(binary, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    CHECK(bytes != NULL && spisor_replace_file(binary, bytes, length / 2) == SPISOR_OK);
    start_program(&world, &run, "1.0.0", "open");
    expect_ended(&run, 1, "what is stored as runtime cannot be used", "half a library");
    spisor_memory_release(bytes);
    spisor_memory_release(binary);
    finish_world(&world);
}

static void one_killed_hard_leaves_nothing_that_counts(void) {
    host_world world;
    program run;
    start_program_world(&world, "killed", QUILL_LOADER_PATH);
    expect_install(&world, 0, NULL, "the first install");
    start_program(&world, &run, "1.0.0", "open");
    expect_signal(&world, "open.opened");
    CHECK(count_live_runs(&world) == 1);
    kill_child(&run.child);
    release_child(&run.child);
    CHECK(count_live_runs(&world) == 0);
    finish_world(&world);
}

static void expect_pages(host_world *world, const char *said, const char *label) {
    program run;
    start_program(world, &run, "1.0.0", "pages");
    CHECK(program_finish(&run, WAIT_MILLISECONDS) == 0);
    expect_contains(run.out, said, label);
    expect_contains(run.err, "no library of Quill offers the service quill.nothing", label);
    program_free(&run);
}

static void the_library_that_draws_is_the_one_the_user_chose(void) {
    host_world world;
    start_program_world(&world, "pages", QUILL_LOADER_PATH);
    expect_install(&world, 0, NULL, "the first install");
    expect_pages(&world, "something draws", "the pages of its host.json");
    set_portable(&world.base, "interface", cJSON_CreateString("none"));
    expect_install(&world, 0, NULL, "without pages");
    expect_pages(&world, "nothing draws", "none chosen");
    finish_world(&world);
}

static void its_plugins_are_shown_on_a_page_of_the_runtime(void) {
    host_world world;
    program run;
    start_program_world(&world, "plugins", QUILL_LOADER_PATH);
    expect_install(&world, 0, NULL, "the first install");
    start_program(&world, &run, "1.0.0", "plugins");
    CHECK(program_finish(&run, WAIT_MILLISECONDS) == 0);
    expect_contains(run.out, "title Plugins", "the page");
    expect_contains(run.out, QUILL_PLUGIN, "the plugin it requires");
    program_free(&run);
    finish_world(&world);
}

static void start_drawn_world(host_world *world, const char *label) {
    static const drawing_library STAND_IN = {STAND_IN_TERMINAL_DECLARATION_PATH, STAND_IN_TERMINAL_PATH, STAND_IN_TERMINAL_NAME};
    start_program_world_drawn_by(world, label, QUILL_LOADER_DRAWN_PATH, &STAND_IN);
    expect_install(world, 0, NULL, label);
}

static void forget_signal(const host_world *world, const char *name) {
    char *path = runtime_joined(world->signals, name);
    (void)remove(path);
    spisor_memory_release(path);
}

/**
 * Has Quill show its pages in a terminal of kind, NULL for none, where keys, `<row> <key>` a line, are pressed. Expects it to
 * end with code, having printed printed and told told of its pages, NULL for no terminal that was opened.
 */
static void expect_shown(host_world *world, const char *kind, const char *keys, int code, const char *printed, const char *told) {
    program run;
    forget_signal(world, "pages.log");
    write_in(world->signals, "pages.keys", keys);
    world->terminal = kind;
    world->terminal_attached = kind != NULL;
    start_program(world, &run, "1.0.0", "show");
    if (program_finish(&run, WAIT_MILLISECONDS) != code || strstr(run.out, printed) == NULL) {
        fprintf(stderr, "Quill answered %d, expected %d and \"%s\": %s\n%s\n", run.exit_code, code, printed, run.out, run.err);
        check_failures++;
    }
    char *shown = text_in(world->signals, "pages.log");
    check_text(shown == NULL ? "none" : shown, told == NULL ? "none" : told, printed);
    spisor_memory_release(shown);
    program_free(&run);
}

/** Expects Quill to print printed and to end as refused with said, its pages having told told. */
static void expect_not_shown(host_world *world, const char *signal, const char *printed, const char *said, const char *told) {
    program run;
    write_in(world->signals, signal, "");
    expect_shown(world, "xterm", "", 1, printed, told);
    start_program(world, &run, "1.0.0", "show");
    expect_ended(&run, 1, said, signal);
    program_free(&run);
    forget_signal(world, signal);
}

#define HOME_TOLD "home: plugins write\n"

static void its_pages_are_shown_beside_those_of_a_service(void) {
    host_world world;
    start_drawn_world(&world, "shown");
    expect_shown(&world, "xterm", "plugins enter\n", 0, "prepares, closes in the terminal, ended",
                 HOME_TOLD "quill/plugins: plugin/" QUILL_PLUGIN " plugin/" QUILL_FRONT_DOOR "\n" HOME_TOLD "closed\n");
    expect_shown(&world, "xterm", "write enter\n", OPENED, "prepares, closes in the terminal, asked", HOME_TOLD "closed\n");
    expect_shown(&world, "xterm", "write interrupt\n", 130, "prepares, closes in the terminal by a signal, ended",
                 HOME_TOLD "closed\n");
    finish_world(&world);
}

static void pages_nobody_would_see_are_not_prepared(void) {
    host_world world;
    start_drawn_world(&world, "unseen");
    expect_shown(&world, NULL, "", 0, "unseen", NULL);
    expect_shown(&world, "dumb", "", 0, "unseen", NULL);
    set_portable(&world.base, "interface", cJSON_CreateString("none"));
    expect_install(&world, 0, NULL, "without pages");
    expect_shown(&world, "xterm", "", 0, "unseen", NULL);
    finish_world(&world);
}

static void pages_that_fail_are_closed_and_say_why(void) {
    host_world world;
    start_drawn_world(&world, "unshown");
    expect_not_shown(&world, "show.lacks", "prepares, closes without a terminal", "offers the service quill.nothing", NULL);
    expect_not_shown(&world, "pages.refuses", "prepares, closes without a terminal", "of no kind that can be drawn on", NULL);
    expect_not_shown(&world, "show.unnamed", "prepares, closes in the terminal", "fix: ", "closed\n");
    finish_world(&world);
}

#if !defined(_WIN32)
/** A signal another thread took would end no wait of the program's, such as the one for a child. */
static void a_signal_is_left_to_the_program(void) {
    host_world world;
    program run;
    start_program_world(&world, "signals", QUILL_LOADER_PATH);
    expect_install(&world, 0, NULL, "the first install");
    start_program(&world, &run, "1.0.0", "signals");
    CHECK(program_finish(&run, WAIT_MILLISECONDS) == 0);
    expect_contains(run.out, "left to the program", "who takes a signal");
    program_free(&run);
    finish_world(&world);
}
#endif

static void what_an_install_did_not_come_to_is_done_at_the_next_start(void) {
    host_world world;
    program run;
    start_program_world(&world, "left", QUILL_LOADER_PATH);
    write_in(world.signals, "register.silent", "");
    expect_install(&world, 1, "its program ended with 7", "a program that answers nothing");
    write_in(world.signals, "open.release", "");
    start_program(&world, &run, "1.0.0", "open");
    expect_ended(&run, OPENED, NULL, "the start after that");
    expect_registered(&world, "1.0.0", "registered by its own start");
    finish_world(&world);
}

/** Lists QUILL_PLUGIN with actions. */
#define ASKED_TOWN                                                                                 \
    "\"inputs\": {\"name\": {\"type\": \"text\"}, \"river\": {\"type\": \"text\", \"asked\": true}}, "  \
    "\"setting\": {\"key\": \"towns\", \"until\": {\"input\": \"river\", \"key\": \"asked\"}, "          \
    "\"add\": {\"id\": \"name\", \"river\": \"river\"}}"

static void list_acting_plugin(install_base *base) {
    static const char *const MANIFEST =
        "{\"id\": \"" QUILL_PLUGIN "\", \"version\": \"1.0.0\", \"language\": \"fixture-one\", \"actions\": {"
        "\"render\": {\"label\": \"Render\", \"inputs\": {\"name\": {\"label\": \"Name\", \"type\": \"text\"}}}, "
        "\"sign-in\": {\"label\": \"Sign in\", \"inputs\": {\"key\": {\"label\": \"Key\", \"type\": \"secret\"}}}, "
        "\"exit-5\": {\"label\": \"Fail\"}, "
        "\"exit-0-spoiling\": {\"label\": \"Ask\", " ASKED_TOWN "}, "
        "\"exit-5-spoiling\": {\"label\": \"Ask in vain\", " ASKED_TOWN "}}, "
        "\"settings\": {\"towns\": {\"type\": \"structured\", \"layer\": \"portable\"}, "
        "\"asked\": {\"type\": \"structured\", \"layer\": \"portable\"}}}";
    list_file(base, catalog_item(base, QUILL_PLUGIN, "plugin", "fixture-one", "1.0.0"), QUILL_PLUGIN, "1.0.0",
              "plugin.json", MANIFEST, 0);
    write_catalog(base);
}

/** Runs `action <words>` of the installed program to its end; its exit code. */
static int run_quill_action(host_world *world, program *run, const char *const *words) {
    const char *arguments[8] = {"action"};
    char *path = program_path(world, "1.0.0");
    for (size_t index = 0; index < 6 && words[index] != NULL; index++) {
        arguments[index + 1] = words[index];
    }
    world_start(world, run, path, arguments, NULL, 1);
    spisor_memory_release(path);
    return program_finish(run, WAIT_MILLISECONDS);
}

static void it_runs_an_action_of_one_of_its_plugins(void) {
    static const char *const RENDER[] = {QUILL_PLUGIN, "render", "--input", "name=value", NULL};
    static const char *const SHOWN[] = {QUILL_PLUGIN, "sign-in", "--input", "key=not-a-real-key", NULL};
    static const char *const FAIL[] = {QUILL_PLUGIN, "exit-5", NULL};
    static const char *const SHORT[] = {QUILL_PLUGIN, NULL};
    host_world world;
    program run;
    start_program_world(&world, "action", QUILL_LOADER_PATH);
    list_acting_plugin(&world.base);
    expect_install(&world, 0, NULL, "the first install");
    CHECK(run_quill_action(&world, &run, RENDER) == 0);
    expect_contains(run.out, "{\"name\":\"value\"}", "what the action was given");
    expect_contains(run.out, "{\"fixture\":\"result\"}", "its result");
    program_free(&run);
    const char *hosted[] = {"action", QUILL_ID, QUILL_PLUGIN, "render", "--input", "name=other", NULL};
    CHECK(world_run(&world, &run, hosted, NULL) == 0);
    expect_contains(run.out, "{\"name\":\"other\"}", "the same through spisor-host");
    program_free(&run);
    CHECK(run_quill_action(&world, &run, FAIL) == 5);
    program_free(&run);
    CHECK(run_quill_action(&world, &run, SHOWN) == 1);
    expect_contains(run.err, "is a secret, which a command line would show", "a secret on the command line");
    program_free(&run);
    CHECK(run_quill_action(&world, &run, SHORT) == 2);
    expect_contains(run.err, "action needs the plugin and the action", "without an action");
    program_free(&run);
    finish_world(&world);
}

static void expect_said_once(const char *text, const char *part) {
    const char *found = text == NULL ? NULL : strstr(text, part);
    if (found == NULL || strstr(found + 1, part) != NULL) {
        fprintf(stderr, "expected once \"%s\" in \"%s\"\n", part, text == NULL ? "" : text);
        check_failures++;
    }
}

/** Runs an action whose setting for the run cannot be taken back; the exit code stays the action's own. */
static void expect_told_what_stays(const char *action, int code) {
    const char *words[] = {QUILL_PLUGIN, action, "--input", "name=ulm", NULL};
    host_world world;
    program run;
    start_program_world(&world, "action-stays", QUILL_LOADER_PATH);
    list_acting_plugin(&world.base);
    expect_install(&world, 0, NULL, "the first install");
    CHECK(run_quill_action(&world, &run, words) == code);
    expect_said_once(run.err, "what it added to the setting asked stays there, since ");
    expect_said_once(run.err, "take it out of that setting yourself");
    CHECK((strstr(run.out, "{\"fixture\":\"result\"}") != NULL) == (code == 0));
    program_free(&run);
    finish_world(&world);
}

static void an_action_that_leaves_something_behind_still_ends_as_it_did(void) {
    expect_told_what_stays("exit-0-spoiling", 0);
    expect_told_what_stays("exit-5-spoiling", 5);
}

/** Removes the signals of the held program at step, if there are any. */
static void forget_step(const host_world *world, const char *id, const char *step) {
    static const char *const WORDS[] = {"hold", "held", "die", "go"};
    for (size_t index = 0; index < sizeof WORDS / sizeof *WORDS; index++) {
        char name[256];
        snprintf(name, sizeof name, "%s.%s.%s", id, step, WORDS[index]);
        char *path = runtime_joined(world->signals, name);
        remove(path);
        spisor_memory_release(path);
    }
}

static void signal_step(const host_world *world, const char *id, const char *step, const char *word) {
    char name[256];
    snprintf(name, sizeof name, "%s.%s.%s", id, step, word);
    write_in(world->signals, name, "");
}

static void expect_no_live_run(const host_world *world, const char *label) {
    double started = runtime_now_milliseconds();
    while (count_live_runs(world) > 0 && runtime_now_milliseconds() - started < WAIT_MILLISECONDS) {
        runtime_pause_milliseconds(20);
    }
    if (count_live_runs(world) > 0) {
        fprintf(stderr, "%s: a run is still recorded\n", label);
        check_failures++;
    }
}

/** Starts an install with Quill's host and the NULL-ended rest, and leaves it to run. */
static void start_install(host_world *world, program *run, const char *option, const char *value) {
    char *index = index_path_of(&world->base);
    const char *arguments[] = {"install", "--catalog", index, "--host", QUILL_ID, option, value, NULL};
    world_start(world, run, SPISOR_HOST_PATH, arguments, NULL, 1);
    spisor_memory_release(index);
}

/** Has an install killed while the program of id is at step, and then that program too. */
static void kill_install_at(host_world *world, const char *id, const char *step) {
    char held[256];
    program run;
    snprintf(held, sizeof held, "%s.%s.held", id, step);
    signal_step(world, id, step, "hold");
    start_install(world, &run, "--host", QUILL_ID);
    expect_signal(world, held);
    kill_child(&run.child);
    release_child(&run.child);
    signal_step(world, id, step, "die");
    signal_step(world, id, step, "go");
    expect_no_live_run(world, step);
    forget_step(world, id, step);
}

static void stop_install_at(host_world *world, const char *point) {
    world->stops_at = point;
    expect_install(world, STOPPED, NULL, point);
    world->stops_at = NULL;
}

static size_t registrations_started(const host_world *world) {
    char *text = text_in(world->signals, "registrations");
    size_t count = text == NULL ? 0 : strlen(text);
    spisor_memory_release(text);
    return count;
}

/** Has version ask for its layers; its exit code. */
static int ask_for_layers(host_world *world, const char *version, const char *label) {
    program run;
    start_program(world, &run, version, "layers");
    int code = program_finish(&run, WAIT_MILLISECONDS);
    if (code != 0 && strstr(run.err, "is not finished") == NULL && strstr(run.err, "not registered") == NULL) {
        fprintf(stderr, "%s: the layers were refused for another reason: %s\n", label, run.err);
        check_failures++;
    }
    program_free(&run);
    return code;
}

static void expect_command_opens(host_world *world, const char *label) {
    const char *arguments[] = {QUILL_ID, "open", NULL};
    program run;
    write_in(world->signals, "open.release", "");
    int code = run_starter(world, &run, arguments);
    if (code != OPENED) {
        fprintf(stderr, "%s: the command answered %d: %s\n", label, code, run.err);
        check_failures++;
    }
    program_free(&run);
}

/** Expects a layer to start no program that registers, Quill's command to open, and an install to find nothing left. */
static void expect_mended(host_world *world, const char *used, const char *label) {
    size_t started = registrations_started(world);
    ask_for_layers(world, used, label);
    CHECK(registrations_started(world) == started);
    expect_command_opens(world, label);
    CHECK(registrations_started(world) == started);
    expect_registered_alone(world, used, label);
    expect_install(world, 0, NULL, label);
    expect_registered(world, "1.1.0", label);
    expect_command_opens(world, label);
    cJSON *references = references_of(world, "spisor-host");
    char *text = cJSON_PrintUnformatted(references);
    CHECK(text != NULL && strstr(text, QUILL_ID) == NULL);
    cJSON_free(text);
    cJSON_Delete(references);
    finish_world(world);
}

static void start_updated_world(host_world *world, const char *label) {
    start_program_world(world, label, QUILL_LOADER_HELD_PATH);
    expect_install(world, 0, NULL, "the first install");
    list_quill_loader(&world->base, "1.1.0", QUILL_LOADER_HELD_PATH);
    write_catalog(&world->base);
}

static void an_install_killed_anywhere_is_finished_by_the_command(void) {
    static const char *const STEPS[] = {"recorded", "read", "registered", "settled"};
    host_world world;
    start_updated_world(&world, "before-switch");
    stop_install_at(&world, "before the switch");
    expect_mended(&world, "1.0.0", "before the switch");
    start_updated_world(&world, "after-switch");
    stop_install_at(&world, "after the switch");
    expect_mended(&world, "1.1.0", "after the switch");
    for (size_t index = 0; index < sizeof STEPS / sizeof *STEPS; index++) {
        start_updated_world(&world, STEPS[index]);
        kill_install_at(&world, QUILL_ID, STEPS[index]);
        expect_mended(&world, "1.1.0", STEPS[index]);
    }
}

/** Another host made of the same program, which an install registers beside Quill's. */
static void list_nib_loader(host_world *world) {
    char core[256];
    snprintf(core, sizeof core, "%s/%s", runtime_platform_key(), WEIVEL_CORE_NAME);
    make_home(world, NIB_ID);
    list_native_program(&world->base, NIB_ID, "1.0.0", "Nib", QUILL_LOADER_HELD_PATH,
                        "\"commands\": [\"nib\"], \"libraries\": [\"runtime\"]");
    list_platform_copy(&world->base, cJSON_GetObjectItemCaseSensitive(world->base.items, NIB_ID), NIB_ID, "1.0.0", core,
                       WEIVEL_CORE_PATH);
    write_catalog(&world->base);
}

static void one_killed_between_two_hosts_is_finished_by_either(void) {
    static const char *const HOSTS[] = {QUILL_ID, NIB_ID};
    char *index;
    program run;
    for (size_t host = 0; host < 2; host++) {
        host_world world;
        start_updated_world(&world, HOSTS[host]);
        list_nib_loader(&world);
        index = index_path_of(&world.base);
        const char *both[] = {"install", "--catalog", index, "--host", NIB_ID, NULL};
        CHECK(world_run(&world, &run, both, NULL) == 0);
        program_free(&run);
        list_quill_loader(&world.base, "1.1.0", QUILL_LOADER_HELD_PATH);
        write_catalog(&world.base);
        kill_install_at(&world, HOSTS[host], "recorded");
        expect_mended(&world, "1.1.0", HOSTS[host]);
        spisor_memory_release(index);
    }
}

static void a_layer_starts_while_a_plugin_is_added_beside_an_open_window(void) {
    host_world world;
    program window;
    program adding;
    start_program_world(&world, "added", QUILL_LOADER_HELD_PATH);
    list_acting_plugin(&world.base);
    expect_install(&world, 0, NULL, "the first install");
    CHECK(ask_for_layers(&world, "1.0.0", "before anything is added") == 0);
    start_program(&world, &window, "1.0.0", "open");
    expect_signal(&world, "open.opened");
    list_plugin(&world.base, "quill-extra", "1.0.0", "fixture-one");
    write_catalog(&world.base);
    signal_step(&world, QUILL_ID, "recorded", "hold");
    start_install(&world, &adding, "--plugin", "quill-extra");
    expect_signal(&world, QUILL_ID ".recorded.held");
    forget_step(&world, QUILL_ID, "recorded");
    CHECK(ask_for_layers(&world, "1.0.0", "while it is added") == 0);
    signal_step(&world, QUILL_ID, "recorded", "go");
    CHECK(program_finish(&adding, WAIT_MILLISECONDS) == 0);
    program_free(&adding);
    write_in(world.signals, "open.release", "");
    expect_ended(&window, OPENED, NULL, "the window");
    finish_world(&world);
}

/** Starts Quill's session for a user who has QUILL_INK. */
static void start_session(host_world *world, program *run) {
    const char *arguments[] = {"session", NULL};
    char *path = program_path(world, "1.0.0");
    cJSON *environment = world_environment(world);
    cJSON *list = strings_of(arguments);
    char streams[32];
    cJSON_AddStringToObject(environment, "QUILL_INK", "of the user");
    snprintf(streams, sizeof streams, "run-%d", ++world->runs);
    prepare_program(run, world->streams, streams);
    runtime_make_runnable(path);
    program_start(run, path, list, environment, world->base.root, 1);
    cJSON_Delete(list);
    cJSON_Delete(environment);
    spisor_memory_release(path);
}

static void its_session_is_opened_looked_at_and_given_back(void) {
    host_world world;
    program run;
    start_program_world(&world, "session", QUILL_LOADER_PATH);
    world.fixture_ready = "{\"address\": \"http://quill\"}";
    world.front_door_language = "fixture-one";
    expect_install(&world, 0, NULL, "the first install");
    start_session(&world, &run);
    expect_signal(&world, "session.opened");
    cJSON *ready = runtime_read_ready_record(world.base.state, QUILL_ID, &(int){0});
    double layer = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(ready, "pid"));
    CHECK(runtime_process_is_alive(layer));
    write_in(world.signals, "session.release", "");
    CHECK(program_finish(&run, WAIT_MILLISECONDS) == OPENED);
    expect_contains(run.out, "front door http://quill", "the front door");
    expect_contains(run.out, QUILL_FRONT_DOOR " serves", "the plugin that is the front door");
    expect_contains(run.out, QUILL_PLUGIN " serves", "the plugin it requires");
    expect_contains(run.out, "inside of the session, the user's of the user", "what a launch inside it finds");
    CHECK(gone_within((long)layer, STOP_ALLOWANCE));
    cJSON_Delete(ready);
    program_free(&run);
    forget_signal(&world, "session.opened");
    write_in(world.signals, "session.stop", "");
    start_session(&world, &run);
    CHECK(program_finish(&run, WAIT_MILLISECONDS) == OPENED);
    expect_contains(run.out, "stopped", "an opening that is ended");
    CHECK(!exists_in(world.signals, "session.opened"));
    program_free(&run);
    finish_world(&world);
}

#define EXTRA_PLUGIN "quill-extra"

/** Has Quill's session run once, which records the plugins it ran. */
static void run_a_session(host_world *world) {
    program run;
    write_in(world->signals, "session.release", "");
    start_session(world, &run);
    CHECK(program_finish(&run, WAIT_MILLISECONDS) == OPENED);
    expect_contains(run.out, EXTRA_PLUGIN " serves", "the plugin the session ran");
    program_free(&run);
}

/** Expects the layer to plan EXTRA_PLUGIN at version for an action of it. */
static void expect_action_planned(const host_world *world, const char *version, const char *label) {
    cJSON *environment = world_environment(world);
    cJSON *libraries = parsed("{\"runtime\": \"1.0.0\"}");
    cJSON *refusal = NULL;
    const runtime_hosts_start_request request = {environment, QUILL_ID, "fixture-one-host", "1.0.0", libraries, 0, 0,
                                                 "fixture-one", EXTRA_PLUGIN, 0};
    cJSON *started = runtime_hosts_start(&request, &refusal);
    const cJSON *plan = cJSON_GetObjectItemCaseSensitive(started, "plan");
    CHECK(started != NULL);
    check_text(text_at(cJSON_GetObjectItemCaseSensitive(plan, "plugins"), EXTRA_PLUGIN), version, label);
    if (plan != NULL) {
        runtime_hosts_start_undo(plan);
    }
    cJSON_Delete(refusal);
    cJSON_Delete(started);
    cJSON_Delete(libraries);
    cJSON_Delete(environment);
}

/** An install leaves what the last session ran on record, and a program that only shows its pages is no session. */
static void an_action_of_an_updated_plugin_is_planned_as_installed_while_the_program_is_open(void) {
    host_world world;
    program run;
    start_program_world(&world, "action-updated", QUILL_LOADER_PATH);
    world.fixture_ready = "{\"address\": \"http://quill\"}";
    world.front_door_language = "fixture-one";
    list_plugin(&world.base, EXTRA_PLUGIN, "1.0.0", "fixture-one");
    write_catalog(&world.base);
    start_install(&world, &run, "--plugin", EXTRA_PLUGIN);
    CHECK(program_finish(&run, WAIT_MILLISECONDS) == 0);
    program_free(&run);
    run_a_session(&world);
    list_plugin(&world.base, EXTRA_PLUGIN, "1.1.0", "fixture-one");
    write_catalog(&world.base);
    expect_install(&world, 0, NULL, "the update");
    start_program(&world, &run, "1.0.0", "open");
    expect_signal(&world, "open.opened");
    expect_action_planned(&world, "1.1.0", "the plugin an action runs after the update");
    write_in(world.signals, "open.release", "");
    expect_ended(&run, OPENED, NULL, "the program");
    finish_world(&world);
}

static void one_that_can_never_finish_goes_on_and_says_so(void) {
    host_world world;
    program run;
    start_program_world(&world, "refused", QUILL_LOADER_PATH);
    list_acting_plugin(&world.base);
    expect_install(&world, 0, NULL, "the first install");
    char *entry = runtime_joined(world.base.user, ENTRY);
    CHECK(remove(entry) == 0 && spisor_make_directories(entry) == SPISOR_OK);
    write_in(entry, "kept.txt", "the user's");
    write_in(world.signals, "quill.changed", "");
    expect_install(&world, 1, "could not be installed", "with a folder where its entry stands");
    write_in(world.signals, "open.release", "");
    start_program(&world, &run, "1.0.0", "open");
    expect_ended(&run, OPENED, "the last install is not finished", "it goes on");
    CHECK(ask_for_layers(&world, "1.0.0", "its layers go on") == 0);
    spisor_memory_release(entry);
    finish_world(&world);
}

static void what_was_left_of_an_entry_is_told_by_whoever_finishes(void) {
    static const char *const UPDATE[] = {"update", NULL};
    host_world world;
    program run;
    for (int is_stopped = 0; is_stopped < 2; is_stopped++) {
        start_updated_world(&world, is_stopped ? "told-later" : "told");
        write_in(world.base.user, ENTRY, "what the user made of it");
        write_in(world.signals, "quill.changed", "");
        if (is_stopped) {
            stop_install_at(&world, "after the switch");
        }
        CHECK(world_run(&world, &run, UPDATE, NULL) == 0);
        expect_contains(run.err, "entry.txt.yours", is_stopped ? "a command that finishes it" : "the update itself");
        program_free(&run);
        finish_world(&world);
    }
}

static void what_the_program_left_of_an_entry_is_told_by_it(void) {
    host_world world;
    program run;
    start_updated_world(&world, "told-itself");
    write_in(world.base.user, ENTRY, "what the user made of it");
    write_in(world.signals, "quill.changed", "");
    write_in(world.signals, "open.release", "");
    stop_install_at(&world, "after the switch");
    start_program(&world, &run, "1.1.0", "open");
    expect_ended(&run, OPENED, "entry.txt.yours", "the start that finishes it");
    start_program(&world, &run, "1.1.0", "open");
    CHECK(program_finish(&run, WAIT_MILLISECONDS) == OPENED && strstr(run.err, "entry.txt") == NULL);
    program_free(&run);
    finish_world(&world);
}

static void an_entry_is_told_the_files_of_the_cache_it_runs(void) {
    static const char *const FILES[] = {"hosts/spisor-host.json", "boot/" RUNTIME_BOOT_STUB_NAME};
    host_world world;
    program run;
    start_program_world(&world, "files", QUILL_LOADER_PATH);
    expect_install(&world, 0, NULL, "the first install");
    start_program(&world, &run, "1.0.0", "files");
    CHECK(program_finish(&run, WAIT_MILLISECONDS) == 0);
    for (size_t index = 0; index < sizeof FILES / sizeof *FILES; index++) {
        char *path = runtime_joined(world.base.cache, FILES[index]);
        expect_contains(run.out, path, FILES[index]);
        CHECK(spisor_probe_file(path) == SPISOR_FILE_PRESENT);
        spisor_memory_release(path);
    }
    expect_contains(run.out, world.base.state, "the state");
    expect_contains(run.out, "close every window, then run ", "the fix");
    expect_contains(run.out, "spisor-host", "what the fix runs");
    program_free(&run);
    finish_world(&world);
}

static void expect_open(host_world *world, const char *said, const char *label) {
    program run;
    start_program(world, &run, "1.0.0", "open");
    expect_ended(&run, OPENED, said, label);
}

static void a_loaders_test_stops_it_at_a_step(void) {
    static const char *const STEPS[] = {"recorded", "read", "registered", "settled"};
    host_world world;
    program run;
    for (size_t index = 0; index < sizeof STEPS / sizeof *STEPS; index++) {
        start_program_world(&world, STEPS[index], QUILL_LOADER_STOPPED_PATH);
        write_in(world.signals, "quill.missing", "");
        expect_install(&world, 0, "no Quill was found", "without the application");
        char *missing = runtime_joined(world.signals, "quill.missing");
        CHECK(remove(missing) == 0);
        world.stops_at = STEPS[index];
        start_program(&world, &run, "1.0.0", "open");
        expect_ended(&run, STOPPED, NULL, STEPS[index]);
        CHECK(exists_in(world.base.user, ENTRY) == (strcmp(STEPS[index], "settled") == 0));
        world.stops_at = NULL;
        write_in(world.signals, "open.release", "");
        expect_open(&world, NULL, STEPS[index]);
        expect_registered(&world, "1.0.0", STEPS[index]);
        spisor_memory_release(missing);
        finish_world(&world);
    }
}

static void a_sweep_takes_a_version_nothing_uses(void) {
    host_world world;
    start_updated_world(&world, "swept");
    expect_install(&world, 0, NULL, "the first update");
    list_quill_loader(&world.base, "1.2.0", QUILL_LOADER_HELD_PATH);
    write_catalog(&world.base);
    expect_install(&world, 0, NULL, "the second update");
    sweep(&world);
    CHECK(!exists_in(world.base.cache, "bundles/" QUILL_ID "/1.0.0/host.json"));
    CHECK(exists_in(world.base.cache, "bundles/" QUILL_ID "/1.2.0/host.json"));
    finish_world(&world);
}

/** Quill is not there at the install and is put there afterwards, so that the next start is the first to register. */
static void start_world_quill_came_to_later(host_world *world, const char *label) {
    start_program_world(world, label, QUILL_LOADER_HELD_PATH);
    write_in(world->signals, "quill.missing", "");
    expect_install(world, 0, "no Quill was found", "without the application");
    char *missing = runtime_joined(world->signals, "quill.missing");
    CHECK(remove(missing) == 0);
    spisor_memory_release(missing);
    write_in(world->signals, "open.release", "");
}

static void a_name_another_program_holds_is_told_by_the_start_that_registers(void) {
    host_world world;
    program run;
    start_world_quill_came_to_later(&world, "later-taken");
    char *holder = runtime_joined(world.bin, "quill" EXECUTABLE_ENDING);
    copy_file(FAKE_APPLICATION_PATH, holder);
    start_program(&world, &run, "1.0.0", "open");
    CHECK(program_finish(&run, WAIT_MILLISECONDS) == OPENED);
    expect_contains(run.err, "quill does not start Quill: ", "the name it could not take");
    expect_contains(run.err, holder, "what holds the name");
    expect_contains(run.err, "--take-command", "what to do about it");
    program_free(&run);
    expect_registered(&world, "1.0.0", "without its command");
    start_program(&world, &run, "1.0.0", "open");
    CHECK(program_finish(&run, WAIT_MILLISECONDS) == OPENED && strstr(run.err, "does not start") == NULL);
    program_free(&run);
    spisor_memory_release(holder);
    finish_world(&world);
}

static void an_entry_refused_at_the_first_start_is_tried_at_every_later_one(void) {
    host_world world;
    program run;
    start_world_quill_came_to_later(&world, "later-refused");
    char *entry = runtime_joined(world.base.user, ENTRY);
    char *aside = runtime_joined(world.base.user, "aside");
    CHECK(spisor_make_directories(entry) == SPISOR_OK);
    write_in(entry, "kept.txt", "the user's");
    expect_open(&world, "the last install is not finished", "the first start");
    expect_open(&world, "the last install is not finished", "the second start");
    CHECK(rename(entry, aside) == 0);
    expect_open(&world, NULL, "once it can be written");
    expect_registered(&world, "1.0.0", "once it can be written");
    start_program(&world, &run, "1.0.0", "open");
    CHECK(program_finish(&run, WAIT_MILLISECONDS) == OPENED && strstr(run.err, "not finished") == NULL);
    program_free(&run);
    spisor_memory_release(aside);
    spisor_memory_release(entry);
    finish_world(&world);
}

static void an_entry_the_first_start_was_killed_before_is_written_by_the_next(void) {
    static const char *const STATUS[] = {"status", NULL};
    host_world world;
    program run;
    for (int is_command_first = 0; is_command_first < 2; is_command_first++) {
        start_world_quill_came_to_later(&world, is_command_first ? "later-command" : "later-killed");
        signal_step(&world, QUILL_ID, "registered", "die");
        start_program(&world, &run, "1.0.0", "open");
        CHECK(program_finish(&run, WAIT_MILLISECONDS) == KILLED);
        program_free(&run);
        forget_step(&world, QUILL_ID, "registered");
        CHECK(!exists_in(world.base.user, ENTRY));
        if (is_command_first) {
            CHECK(world_run(&world, &run, STATUS, NULL) == 0);
            program_free(&run);
        } else {
            expect_open(&world, NULL, "the next start");
        }
        expect_registered(&world, "1.0.0", "after the next start");
        finish_world(&world);
    }
}

/** Settings of the user no member can be put into: no JSON, and a list where the entry has an object. */
static const char *const UNUSABLE_SETTINGS[] = {"{\"theme\": ", "{\"enabledPlugins\": []}"};

static void expect_settings(const host_world *world, const char *expected) {
    char *settings = text_in(world->base.user, SETTINGS);
    check_text(settings, expected, "the user's settings");
    spisor_memory_release(settings);
}

static void expect_nothing_registered(const host_world *world, const char *label) {
    static const char *const LEFT[] = {"bin/quill", "bin/quill.exe", "bin/quill.shim", "bundles/" QUILL_ID ".json"};
    cJSON *registration = registration_in(world, QUILL_ID);
    if (registration != NULL) {
        fprintf(stderr, "%s: the host is still registered\n", label);
        check_failures++;
    }
    cJSON_Delete(registration);
    for (size_t index = 0; index < sizeof LEFT / sizeof *LEFT; index++) {
        if (exists_in(world->base.state, LEFT[index])) {
            fprintf(stderr, "%s: %s is still there\n", label, LEFT[index]);
            check_failures++;
        }
    }
    CHECK(!exists_in(world->base.user, ENTRY));
    CHECK(!exists_in(world->base.user, QUILL_ID "/config"));
}

/** An install that is refused before Quill registers, so nothing is said of taking anything back. */
static void expect_refused_at_the_look(host_world *world, const char *label) {
    char *index = index_path_of(&world->base);
    const char *arguments[] = {"install", "--catalog", index, "--host", QUILL_ID, NULL};
    program run;
    CHECK(world_run(world, &run, arguments, NULL) == 1);
    expect_contains(run.out, SETTINGS_FIX, label);
    if (strstr(run.out, "taken back") != NULL || strstr(run.out, "stays registered") != NULL) {
        fprintf(stderr, "%s: Quill was registered first: %s\n", label, run.out);
        check_failures++;
    }
    expect_nothing_registered(world, label);
    program_free(&run);
    spisor_memory_release(index);
}

/** Starts an install that finds the user's settings in order, and breaks them once Quill is registered. */
static void break_settings_after_the_look(host_world *world, program *adding, const char *option, const char *value) {
    write_in(world->signals, "quill.settings", "");
    write_in(world->base.user, SETTINGS, "{}");
    signal_step(world, QUILL_ID, "registered", "hold");
    start_install(world, adding, option, value);
    expect_signal(world, QUILL_ID ".registered.held");
    write_in(world->base.user, SETTINGS, UNUSABLE_SETTINGS[0]);
    signal_step(world, QUILL_ID, "registered", "go");
}

static void expect_refused(program *adding, const char *said, const char *label) {
    CHECK(program_finish(adding, WAIT_MILLISECONDS) == 1);
    expect_contains(adding->out, SETTINGS_FIX, label);
    expect_contains(adding->out, said, label);
    CHECK(strstr(adding->out, "the settings of its plugins") == NULL);
    program_free(adding);
}

static void a_first_install_refused_after_it_registered_is_taken_back(void) {
    host_world world;
    program adding;
    start_program_world(&world, "after-look", QUILL_LOADER_HELD_PATH);
    break_settings_after_the_look(&world, &adding, NULL, NULL);
    expect_refused(&adding, "what was registered of Quill is taken back", "what became of the registration");
    expect_nothing_registered(&world, "refused after the look");
    expect_settings(&world, UNUSABLE_SETTINGS[0]);
    write_in(world.base.user, SETTINGS, "{}");
    expect_install(&world, 0, NULL, "once the file is repaired");
    expect_registered(&world, "1.0.0", "once the file is repaired");
    finish_world(&world);
}

static void a_first_install_that_cannot_be_settled_registers_nothing(void) {
    for (size_t index = 0; index < sizeof UNUSABLE_SETTINGS / sizeof *UNUSABLE_SETTINGS; index++) {
        host_world world;
        start_program_world(&world, index == 0 ? "unread" : "listed", QUILL_LOADER_PATH);
        write_in(world.signals, "quill.settings", "");
        write_in(world.base.user, SETTINGS, UNUSABLE_SETTINGS[index]);
        expect_refused_at_the_look(&world, "the first refusal");
        expect_refused_at_the_look(&world, "the second refusal");
        expect_settings(&world, UNUSABLE_SETTINGS[index]);
        write_in(world.base.user, SETTINGS, "{}");
        expect_install(&world, 0, NULL, "once the file is repaired");
        expect_registered(&world, "1.0.0", "once the file is repaired");
        expect_command_opens(&world, "once the file is repaired");
        finish_world(&world);
    }
}

/** The install is refused by the settings it found, and a start registers Quill once they are mended, before it ends. */
static void an_install_refused_at_the_look_takes_nothing_from_a_start_that_registered(void) {
    host_world world;
    program adding;
    program beside;
    start_program_world(&world, "look-beside", QUILL_LOADER_HELD_PATH);
    write_in(world.signals, "quill.settings", "");
    write_in(world.base.user, SETTINGS, UNUSABLE_SETTINGS[0]);
    signal_step(&world, QUILL_ID, "registered", "hold");
    start_install(&world, &adding, NULL, NULL);
    expect_signal(&world, QUILL_ID ".registered.held");
    forget_step(&world, QUILL_ID, "registered");
    write_in(world.base.user, SETTINGS, "{}");
    write_in(world.signals, "open.release", "");
    start_program(&world, &beside, "1.0.0", "open");
    expect_ended(&beside, OPENED, NULL, "the start that registers");
    expect_registered_alone(&world, "1.0.0", "before the install ends");
    signal_step(&world, QUILL_ID, "registered", "go");
    CHECK(program_finish(&adding, WAIT_MILLISECONDS) == 1);
    expect_contains(adding.out, SETTINGS_FIX, "what the install found");
    program_free(&adding);
    expect_registered_alone(&world, "1.0.0", "after the refused install");
    CHECK(exists_in(world.base.user, ENTRY));
    finish_world(&world);
}

static void an_update_that_is_refused_says_what_stays(void) {
    host_world world;
    start_program_world(&world, "stays", QUILL_LOADER_PATH);
    expect_install(&world, 0, NULL, "the first install");
    list_quill_loader(&world.base, "1.1.0", QUILL_LOADER_PATH);
    write_catalog(&world.base);
    write_in(world.signals, "quill.settings", "");
    write_in(world.base.user, SETTINGS, UNUSABLE_SETTINGS[0]);
    expect_install(&world, 1, "Quill stays registered with its commands", "what stays");
    expect_install(&world, 1, SETTINGS_FIX, "the fix names the file");
    expect_registered_alone(&world, "1.1.0", "after the update");
    CHECK(exists_in(world.base.user, ENTRY));
    expect_settings(&world, UNUSABLE_SETTINGS[0]);
    expect_command_opens(&world, "its command goes on");
    finish_world(&world);
}

static void a_name_taken_over_is_given_back_with_a_refused_install(void) {
    host_world world;
    program run;
    start_program_world(&world, "given-back", QUILL_LOADER_HELD_PATH);
    char *index = index_path_of(&world.base);
    char *holder = runtime_joined(world.bin, "quill" EXECUTABLE_ENDING);
    const char *taking[] = {"install", "--catalog", index, "--host", QUILL_ID, "--take-command", "quill", NULL};
    copy_file(FAKE_APPLICATION_PATH, holder);
    break_settings_after_the_look(&world, &run, "--take-command", "quill");
    expect_refused(&run, "what was registered of Quill is taken back", "with a name taken over");
    CHECK(spisor_probe_file(holder) == SPISOR_FILE_PRESENT);
    expect_nothing_registered(&world, "with a name taken over");
    write_in(world.base.user, SETTINGS, "{}");
    CHECK(world_run(&world, &run, taking, NULL) == 0);
    program_free(&run);
    expect_registered(&world, "1.0.0", "once the file is repaired");
    spisor_memory_release(holder);
    spisor_memory_release(index);
    finish_world(&world);
}

static void a_refused_install_takes_nothing_from_a_program_that_runs(void) {
    host_world world;
    program window;
    program adding;
    start_world_quill_came_to_later(&world, "beside");
    write_in(world.signals, QUILL_ID ".read.hold", "");
    start_program(&world, &window, "1.0.0", "open");
    expect_signal(&world, QUILL_ID ".read.held");
    forget_step(&world, QUILL_ID, "read");
    break_settings_after_the_look(&world, &adding, NULL, NULL);
    expect_refused(&adding, "Quill stays registered with its commands", "beside a program that runs");
    expect_registered_alone(&world, "1.0.0", "beside a program that runs");
    signal_step(&world, QUILL_ID, "read", "go");
    expect_ended(&window, OPENED, "the last install is not finished", "the one that ran");
    finish_world(&world);
}

/** Gives Quill's registration a change of a kind nobody here knows, or takes it away again. */
static void set_unknown_change(const host_world *world, int is_there) {
    static const char *const RECORD = "hosts/" QUILL_ID ".json";
    char *recorded = text_in(world->base.state, RECORD);
    cJSON *registration = cJSON_Parse(recorded);
    cJSON *changes = cJSON_GetObjectItemCaseSensitive(registration, "changes");
    if (is_there) {
        cJSON *change = cJSON_CreateObject();
        cJSON_AddNumberToObject(change, "sequence", 99);
        cJSON_AddStringToObject(change, "kind", "feather");
        cJSON_AddFalseToObject(change, "reversed");
        CHECK(cJSON_InsertItemInArray(changes, 0, change));
    } else {
        cJSON_DeleteItemFromArray(changes, 0);
    }
    char *text = cJSON_Print(registration);
    write_in(world->base.state, RECORD, text);
    cJSON_free(text);
    spisor_memory_release(recorded);
    cJSON_Delete(registration);
}

static void one_that_is_not_taken_back_completely_is_said_so(void) {
    host_world world;
    program adding;
    start_program_world(&world, "stuck", QUILL_LOADER_HELD_PATH);
    signal_step(&world, QUILL_ID, "settled", "hold");
    break_settings_after_the_look(&world, &adding, NULL, NULL);
    expect_signal(&world, QUILL_ID ".settled.held");
    set_unknown_change(&world, 1);
    signal_step(&world, QUILL_ID, "settled", "go");
    CHECK(program_finish(&adding, WAIT_MILLISECONDS) == 1);
    expect_contains(adding.out, "; Quill could not be taken back completely: ", "that not all is undone, and why");
    expect_contains(adding.out, SETTINGS_FIX, "the fix still names the file");
    program_free(&adding);
    expect_registered_alone(&world, "1.0.0", "what could not be taken back");
    forget_step(&world, QUILL_ID, "settled");
    set_unknown_change(&world, 0);
    write_in(world.base.user, SETTINGS, "{}");
    expect_install(&world, 0, NULL, "once the file is repaired");
    expect_registered(&world, "1.0.0", "once the file is repaired");
    finish_world(&world);
}

static void a_registration_nobody_can_read_is_said_to_stay(void) {
    host_world world;
    program adding;
    start_program_world(&world, "unread-one", QUILL_LOADER_HELD_PATH);
    signal_step(&world, QUILL_ID, "registered", "hold");
    start_install(&world, &adding, NULL, NULL);
    expect_signal(&world, QUILL_ID ".registered.held");
    write_in(world.base.state, "hosts/" QUILL_ID ".json", "{\"id\": ");
    signal_step(&world, QUILL_ID, "registered", "go");
    CHECK(program_finish(&adding, WAIT_MILLISECONDS) == 1);
    expect_contains(adding.out, "; what was registered of Quill stays, since its registration cannot be read",
                    "that it stays, and why");
    program_free(&adding);
    finish_world(&world);
}

#if defined(_WIN32)
/** Only on Windows, since elsewhere replacing a file asks for no right to the file itself. */
static void a_file_that_is_only_held_from_writing_is_never_to_be_moved_away(void) {
    host_world world;
    start_program_world(&world, "held", QUILL_LOADER_PATH);
    write_in(world.signals, "quill.settings", "");
    write_in(world.base.user, SETTINGS, "{}");
    char *settings = runtime_joined(world.base.user, SETTINGS);
    CHECK(SetFileAttributesA(settings, FILE_ATTRIBUTE_READONLY));
    expect_install(&world, 1, "settings.json can be written, then try again", "the fix leaves the file where it is");
    CHECK(SetFileAttributesA(settings, FILE_ATTRIBUTE_NORMAL));
    expect_settings(&world, "{}");
    expect_install(&world, 0, NULL, "once it can be written");
    spisor_memory_release(settings);
    finish_world(&world);
}
#endif

typedef struct program_case {
    const char *name;
    void (*prove)(void);
} program_case;

#define CASE(name) {#name, name}

/** Whether asked is the name of the case at index, or a part of all cases that holds it, as "2/4". */
static int is_asked_for(const char *asked, const char *name, size_t index) {
    unsigned part = 0;
    unsigned parts = 0;
    return strcmp(asked, name) == 0 ||
           (sscanf(asked, "%u/%u", &part, &parts) == 2 && parts > 0 && index % parts + 1 == part);
}

/** Proves every case, or those the first argument asks for. */
int main(int count, char **arguments) {
    static const program_case CASES[] = {
        CASE(an_install_has_it_register_itself_and_its_command_starts_it),
        CASE(a_missing_application_is_done),
        CASE(what_a_program_refuses_is_the_reason_of_the_install),
        CASE(register_goes_by_the_folders_it_was_handed_alone),
        CASE(its_environment_names_the_folders_it_was_handed),
        CASE(it_is_recorded_before_anything_else),
        CASE(it_holds_back_an_install_while_it_only_waits),
        CASE(one_an_update_overtook_says_to_start_it_again),
        CASE(it_refuses_to_run_outside_of_its_install),
        CASE(a_library_cut_short_is_refused),
        CASE(one_killed_hard_leaves_nothing_that_counts),
        CASE(the_library_that_draws_is_the_one_the_user_chose),
        CASE(its_plugins_are_shown_on_a_page_of_the_runtime),
        CASE(its_pages_are_shown_beside_those_of_a_service),
        CASE(pages_nobody_would_see_are_not_prepared),
        CASE(pages_that_fail_are_closed_and_say_why),
        CASE(it_runs_an_action_of_one_of_its_plugins),
        CASE(an_action_that_leaves_something_behind_still_ends_as_it_did),
        CASE(an_action_of_an_updated_plugin_is_planned_as_installed_while_the_program_is_open),
        CASE(an_install_killed_anywhere_is_finished_by_the_command),
        CASE(one_killed_between_two_hosts_is_finished_by_either),
        CASE(a_layer_starts_while_a_plugin_is_added_beside_an_open_window),
        CASE(its_session_is_opened_looked_at_and_given_back),
        CASE(one_that_can_never_finish_goes_on_and_says_so),
        CASE(a_name_another_program_holds_is_told_by_the_start_that_registers),
        CASE(an_entry_refused_at_the_first_start_is_tried_at_every_later_one),
        CASE(an_entry_the_first_start_was_killed_before_is_written_by_the_next),
        CASE(a_first_install_that_cannot_be_settled_registers_nothing),
        CASE(a_first_install_refused_after_it_registered_is_taken_back),
        CASE(an_install_refused_at_the_look_takes_nothing_from_a_start_that_registered),
        CASE(an_update_that_is_refused_says_what_stays),
        CASE(a_name_taken_over_is_given_back_with_a_refused_install),
        CASE(a_refused_install_takes_nothing_from_a_program_that_runs),
        CASE(one_that_is_not_taken_back_completely_is_said_so),
        CASE(a_registration_nobody_can_read_is_said_to_stay),
#if defined(_WIN32)
        CASE(a_file_that_is_only_held_from_writing_is_never_to_be_moved_away),
#endif
        CASE(what_was_left_of_an_entry_is_told_by_whoever_finishes),
        CASE(what_the_program_left_of_an_entry_is_told_by_it),
        CASE(an_entry_is_told_the_files_of_the_cache_it_runs),
#if !defined(_WIN32)
        CASE(a_signal_is_left_to_the_program),
#endif
        CASE(a_loaders_test_stops_it_at_a_step),
        CASE(a_sweep_takes_a_version_nothing_uses),
        CASE(what_an_install_did_not_come_to_is_done_at_the_next_start),
    };
    for (size_t index = 0; index < sizeof CASES / sizeof *CASES; index++) {
        if (count < 2 || is_asked_for(arguments[1], CASES[index].name, index)) {
            CASES[index].prove();
        }
    }
    return check_summary("program_test");
}
