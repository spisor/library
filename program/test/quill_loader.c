#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli/output.h"
#include "program/program.h"
#include "runtime/changes.h"
#include "runtime/hosts.h"
#include "runtime/src/pause.h"

#if defined(_WIN32)
#include "cli/arguments.h"
#endif

/**
 * @file
 * quill-loader <word>: `register` as an install starts it; `open` registers what is left, says so in the signals folder
 * and stays until it is released there; `pages` prints whether something draws; `action` runs one of a plugin's; `layers`
 * asks how its layers start. Files in the signals folder tell it what has become of Quill, and where to wait or end.
 */

#define OPENED_CODE 5
#define LONGEST_WAIT_MILLISECONDS 60000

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

static const char *user_home(void) {
    const char *profile = getenv("USERPROFILE");
    return profile != NULL ? profile : getenv("HOME");
}

/** spisor_program_register, or only what is left of it, for a home below the user's and an entry of one folder and a file in it. */
static int register_quill(spisor_program *program, int is_open, cJSON **refusal) {
    char home[2048];
    char root[2100];
    char file[2200];
    snprintf(home, sizeof home, "%s/%s", user_home(), own_id);
    snprintf(root, sizeof root, "%s/spisor", home);
    snprintf(file, sizeof file, "%s/entry.txt", root);
    runtime_change folder = SPISOR_INIT(runtime_change);
    runtime_change change = SPISOR_INIT(runtime_change);
    folder.kind = RUNTIME_CHANGE_KIND_DIRECTORY;
    folder.path = root;
    change.kind = RUNTIME_CHANGE_KIND_FILE;
    change.path = file;
    change.content = is_signalled("quill.changed") ? "another entry of Quill\n" : "the entry of Quill\n";
    runtime_settled_change changes[2] = {{&folder}, {&change}};
    spisor_program_registration registration = {home, 0, root, changes, 2};
    return is_open ? spisor_program_finish_registration(program, &registration, refusal)
                   : spisor_program_register(program, &registration, NULL, refusal);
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
    spisor_program_say(program, "Quill\x1b[2J was looked for");
    if (is_signalled("register.tells")) {
        spisor_program_say(program, cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(
                                        spisor_program_environment(program), "SPISOR_STATE")));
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
    const runtime_hosts_definition *hosts = spisor_program_service(program, "hosts", 1, &refusal);
    if (hosts == NULL || !register_quill(program, 1, &refusal)) {
        return refuse(program, refusal);
    }
    spisor_program_say(program, "Quill is open");
    give_signal("open.opened");
    wait_for("open.release");
    spisor_program_say_again(program);
    spisor_program_close(program);
    return OPENED_CODE;
}

#define PASSED_VARIABLES 6

/** Of the environment what a layer's start is found by; how many variables there are. */
static size_t passed_environment(runtime_variable variables[PASSED_VARIABLES]) {
    static const char *const NAMES[PASSED_VARIABLES] = {"PATH",         "HOME",         "USERPROFILE",
                                                        "SPISOR_HOME",  "SPISOR_STATE", "SPISOR_CACHE"};
    size_t count = 0;
    for (size_t index = 0; index < PASSED_VARIABLES; index++) {
        const char *value = getenv(NAMES[index]);
        if (value != NULL) {
            variables[count].name = NAMES[index];
            variables[count++].value = value;
        }
    }
    return count;
}

/** Prints how many layers of the program's plugins start, as a layer that is started again by itself asks. */
static int show_layers(spisor_program *program) {
    cJSON *refusal = NULL;
    const runtime_hosts_definition *hosts = spisor_program_service(program, "hosts", 1, &refusal);
    if (hosts == NULL) {
        return refuse(program, refusal);
    }
    runtime_hosts_layer_start_argument argument = SPISOR_INIT(runtime_hosts_layer_start_argument);
    runtime_hosts_layer_start_answer answer = SPISOR_INIT(runtime_hosts_layer_start_answer);
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    runtime_variable variables[PASSED_VARIABLES];
    argument.environment_count = passed_environment(variables);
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
    spisor_program_close(program);
    return status == SPISOR_OK ? 0 : 1;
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
