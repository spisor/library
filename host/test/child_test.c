#include "host_fixture.h"
#include "spisor/allocation.h"

#include "application_run.h"

typedef struct child_run {
    const host_world *world;
    const char *tag;
    int terminate;
} child_run;

static void on_started(double pid, void *context) {
    child_run *run = context;
    (void)pid;
#if !defined(_WIN32)
    if (run->terminate) {
        kill(getpid(), SIGTERM);
        return;
    }
#endif
    char *signals = runtime_joined(run->world->signals, "");
    char name[256];
    snprintf(name, sizeof name, "%s.release", run->tag);
    write_in(signals, name, "");
    spisor_memory_release(signals);
}

static int run_application(const host_world *world, const char *binary, const char *const *arguments, int terminate,
                           cJSON **refusal) {
    child_run run = {world, arguments[0] == NULL ? "" : arguments[0], terminate};
    cJSON *list = strings_of(arguments);
    cJSON *environment = world_environment(world);
    int exit_code = -1;
    *refusal = NULL;
    host_child_watch watch = {on_started, NULL, 0, &run};
    int ran = host_run_application(binary, list, environment, &watch, &exit_code, refusal);
    cJSON_Delete(environment);
    cJSON_Delete(list);
    return ran ? exit_code : -1;
}

static char *fake_binary(const host_world *world) {
    return runtime_joined(world->bin, APPLICATION_ID EXECUTABLE_ENDING);
}

static void answers_the_application_s_exit_code(void) {
    host_world world;
    start_world_at(&world, "child", "exit-code");
    install_fake_application(&world);
    char *binary = fake_binary(&world);
    cJSON *refusal = NULL;
    const char *none[] = {NULL};
    const char *three[] = {"", "3", NULL};
    CHECK(run_application(&world, binary, none, 0, &refusal) == 0);
    CHECK(run_application(&world, binary, three, 0, &refusal) == 3);
    spisor_memory_release(binary);
    finish_world(&world);
}

static void passes_every_argument_through_unchanged(void) {
    host_world world;
    start_world_at(&world, "child", "passes");
    install_fake_application(&world);
    char *binary = fake_binary(&world);
    cJSON *refusal = NULL;
    const char *given[] = {"passes", "5", "two words", "a&b", "say \"hi\"", "(x|y)", "back\\slash\\", "J\xc3\xb6rg", NULL};
    CHECK(run_application(&world, binary, given, 0, &refusal) == 5);
    cJSON *started = application_start(&world, "passes");
    cJSON *expected = strings_of(given);
    CHECK(started != NULL && cJSON_Compare(cJSON_GetObjectItemCaseSensitive(started, "argv"), expected, 1));
    cJSON_Delete(expected);
    cJSON_Delete(started);
    spisor_memory_release(binary);
    finish_world(&world);
}

#if defined(_WIN32)
static void hands_a_batch_file_each_argument_it_can_take_byte_identical(void) {
    host_world world;
    start_world_at(&world, "child", "vectors");
    install_fake_application(&world);
    char *application = fake_binary(&world);
    char wrapper[2048];
    snprintf(wrapper, sizeof wrapper, "@\"%s\" %%*\r\n", application);
    write_in(world.bin, "shim-app.cmd", wrapper);
    char *shim = runtime_joined(world.bin, "shim-app.cmd");
    const char *given[] = {"vectors", "0", "x; y, z = 1", "(x) [y] *?", "a\\\\", "", NULL};
    cJSON *refusal = NULL;
    CHECK(run_application(&world, shim, given, 0, &refusal) == 0);
    cJSON *started = application_start(&world, "vectors");
    cJSON *expected = strings_of(given);
    CHECK(started != NULL && cJSON_Compare(cJSON_GetObjectItemCaseSensitive(started, "argv"), expected, 1));
    cJSON_Delete(expected);
    cJSON_Delete(started);
    spisor_memory_release(shim);
    spisor_memory_release(application);
    finish_world(&world);
}

#define NPM_SHIM_HEAD                                                                                                 \
    "@ECHO off\r\nGOTO start\r\n:find_dp0\r\nSET dp0=%~dp0\r\nEXIT /b\r\n:start\r\nSETLOCAL\r\nCALL :find_dp0\r\n"
/** Past the 8,191 characters the command shell takes, short of the 32,766 a program takes. */
#define LONG_ARGUMENT 12000
/** Past what Windows hands any program. */
#define OVERLONG_ARGUMENT 40000

static char *filled_text(size_t length) {
    char *text = spisor_memory_allocate(length + 1);
    memset(text, 'p', length);
    text[length] = 0;
    return text;
}

static char *write_shim(const host_world *world, const char *name, const char *text) {
    write_in(world->bin, name, text);
    return runtime_joined(world->bin, name);
}

static void starts_the_program_an_npm_shim_names_with_line_breaks_and_a_long_line_whole(void) {
    host_world world;
    start_world_at(&world, "child", "npm shim");
    install_fake_application(&world);
    char *shim = write_shim(&world, "npm-app.cmd", NPM_SHIM_HEAD "\"%dp0%\\" APPLICATION_ID EXECUTABLE_ENDING "\"   %*\r\n");
    char *prompt = filled_text(LONG_ARGUMENT);
    const char *given[] = {"vectors", "4", "first\nsecond\r\nthird", "--after", prompt, "%PATH%", "", NULL};
    cJSON *refusal = NULL;
    CHECK(run_application(&world, shim, given, 0, &refusal) == 4);
    cJSON *started = application_start(&world, "vectors");
    cJSON *expected = strings_of(given);
    CHECK(started != NULL && cJSON_Compare(cJSON_GetObjectItemCaseSensitive(started, "argv"), expected, 1));
    cJSON_Delete(expected);
    cJSON_Delete(started);
    cJSON_Delete(refusal);
    spisor_memory_release(prompt);
    spisor_memory_release(shim);
    finish_world(&world);
}

static void expect_unstarted(const host_world *world, const char *binary, const char *argument, const char *reason) {
    const char *given[] = {"unstarted", "0", argument, "--after", NULL};
    cJSON *refusal = NULL;
    CHECK(run_application(world, binary, given, 0, &refusal) == -1);
    expect_contains(text_at(refusal, "message"), reason, "why it was not started");
    CHECK(strstr(text_at(refusal, "message") == NULL ? "" : text_at(refusal, "message"), "ppp") == NULL);
    cJSON *started = application_start(world, "unstarted");
    CHECK(started == NULL);
    cJSON_Delete(started);
    cJSON_Delete(refusal);
}

static void refuses_what_another_batch_file_or_windows_would_cut_with_the_reason(void) {
    host_world world;
    start_world_at(&world, "child", "cut");
    install_fake_application(&world);
    char *shim = write_shim(&world, "other-app.cmd", "@\"%~dp0" APPLICATION_ID EXECUTABLE_ENDING "\" %*\r\n");
    char *application = fake_binary(&world);
    char *prompt = filled_text(LONG_ARGUMENT);
    char *overlong = filled_text(OVERLONG_ARGUMENT);
    expect_unstarted(&world, shim, "first\nsecond", "argument 3 holds a line break");
    expect_unstarted(&world, shim, "first\rsecond", "argument 3 holds a line break");
    expect_unstarted(&world, shim, prompt, "8191");
    expect_unstarted(&world, application, overlong, "32766");
    spisor_memory_release(overlong);
    spisor_memory_release(prompt);
    spisor_memory_release(application);
    spisor_memory_release(shim);
    finish_world(&world);
}
/** What a batch file reads once more than it is escaped for runs or replaces, as the review of S-179 measured. */
static void refuses_what_a_batch_file_that_reads_its_arguments_again_would_act_on(void) {
    static const char *const wrappers[] = {"@call \"%~dp0inner.cmd\" %*\r\n", "@\"%~dp0inner.cmd\" %*\r\n",
                                           "@set A=%*\r\n@\"%~dp0" APPLICATION_ID EXECUTABLE_ENDING "\" %A%\r\n",
                                           "@set \"A=%*\"\r\n@\"%~dp0" APPLICATION_ID EXECUTABLE_ENDING "\" %A%\r\n"};
    host_world world;
    start_world_at(&world, "child", "read again");
    install_fake_application(&world);
    write_in(world.bin, "inner.cmd", "@\"%~dp0" APPLICATION_ID EXECUTABLE_ENDING "\" %*\r\n");
    char *marker = runtime_joined(world.signals, "injected");
    char quoted[2048];
    snprintf(quoted, sizeof quoted, "x\" & echo INJECTED> %s & \"y", marker);
    char unquoted[2048];
    snprintf(unquoted, sizeof unquoted, "x & echo INJECTED> %s", marker);
    for (size_t index = 0; index < sizeof wrappers / sizeof *wrappers; index++) {
        char *batch = write_shim(&world, "outer.cmd", wrappers[index]);
        expect_unstarted(&world, batch, quoted, "argument 3 holds a quote");
        expect_unstarted(&world, batch, unquoted, "argument 3 holds an ampersand");
        expect_unstarted(&world, batch, "x | y", "argument 3 holds a pipe character");
        expect_unstarted(&world, batch, "x < y", "argument 3 holds an angle bracket");
        expect_unstarted(&world, batch, "x > y", "argument 3 holds an angle bracket");
        expect_unstarted(&world, batch, "x^y", "argument 3 holds a caret");
        expect_unstarted(&world, batch, "100%PATH%", "argument 3 holds a percent sign");
        expect_unstarted(&world, batch, "wow!PATH!", "argument 3 holds an exclamation mark");
        spisor_memory_release(batch);
    }
    CHECK(spisor_probe_file(marker) != SPISOR_FILE_PRESENT);
    spisor_memory_release(marker);
    finish_world(&world);
}
#else
static void passes_a_sigterm_on_to_the_application_and_answers_128_plus_its_number(void) {
    host_world world;
    start_world_at(&world, "child", "sigterm");
    install_fake_application(&world);
    char *binary = fake_binary(&world);
    cJSON *refusal = NULL;
    const char *given[] = {"terminated", "0", NULL};
    CHECK(run_application(&world, binary, given, 1, &refusal) == 143);
    spisor_memory_release(binary);
    finish_world(&world);
}
#endif

static void refuses_an_application_that_cannot_be_started_with_what_to_do(void) {
    host_world world;
    start_world_at(&world, "child", "missing");
    char *missing = runtime_joined(world.base.root, "absent/missing-app" EXECUTABLE_ENDING);
    cJSON *refusal = NULL;
    const char *none[] = {NULL};
    CHECK(run_application(&world, missing, none, 0, &refusal) == -1);
    expect_contains(text_at(refusal, "fix"), "install", "the fix");
    cJSON_Delete(refusal);
    spisor_memory_release(missing);
    finish_world(&world);
}

int main(void) {
    answers_the_application_s_exit_code();
    passes_every_argument_through_unchanged();
#if defined(_WIN32)
    hands_a_batch_file_each_argument_it_can_take_byte_identical();
    starts_the_program_an_npm_shim_names_with_line_breaks_and_a_long_line_whole();
    refuses_what_another_batch_file_or_windows_would_cut_with_the_reason();
    refuses_what_a_batch_file_that_reads_its_arguments_again_would_act_on();
#else
    passes_a_sigterm_on_to_the_application_and_answers_128_plus_its_number();
#endif
    refuses_an_application_that_cannot_be_started_with_what_to_do();
    return check_summary("child_test");
}
