#include <string.h>

#include "cli/arguments.h"
#include "cli/child.h"
#include "cli/options.h"
#include "cli/output.h"
#include "cli/own_executable.h"
#include "cli/refusal.h"
#include "spisor/allocation.h"
#include "spisor/json_allocation.h"

/** @file The invented program the tests of the command line library run: it looks after trees and knows no host. */

#define USAGE "usage: orchard --tree <name>... | orchard run <program>\n"

static char *with_a_ladder(const char *fix) {
    static const char ladder[] = " on a ladder";
    char *shown = spisor_memory_allocate(strlen(fix) + sizeof ladder);
    if (shown != NULL) {
        strcpy(shown, fix);
        strcat(shown, ladder);
    }
    return shown;
}

static const cli_program ORCHARD = {"orchard", "run orchard plant", with_a_ladder};

static int refuse_tree(const char *tree) {
    const char *parts[2] = {tree, " is no tree of this orchard"};
    return cli_refuse_printably(cli_refusal(parts, 2, "look again"));
}

static int count_trees(int count, char **arguments) {
    cli_option options[1] = {{"tree", NULL}};
    char *problem = NULL;
    int parsed = cli_parse_options(count, arguments, options, 1, NULL, &problem);
    const char *last = parsed ? cli_last_value(&options[0]) : NULL;
    int code = !parsed        ? cli_misuse(problem == NULL ? "out of memory" : problem, USAGE)
               : last == NULL ? cli_misuse("--tree <name> is required", USAGE)
               : strncmp(last, "pear", 4) != 0 ? refuse_tree(last)
                                               : CLI_EXIT_DONE;
    if (code == CLI_EXIT_DONE) {
        cli_print_json(options[0].values);
    }
    spisor_memory_release(problem);
    cli_free_options(options, 1);
    return code;
}

static int run_program(const char *executable, int count, char **arguments) {
    cJSON *passed = cJSON_CreateArray();
    for (int index = 0; index < count; index++) {
        cJSON_AddItemToArray(passed, cJSON_CreateString(arguments[index]));
    }
    int code = 0;
    cJSON *refusal = NULL;
    int ran = cli_run_child(executable, passed, NULL, NULL, NULL, &code, &refusal);
    cJSON_Delete(passed);
    return ran ? code : cli_refuse(refusal);
}

static int run(int count, char **arguments) {
    cli_speak_for(&ORCHARD);
    if (count < 1 || strcmp(arguments[0], "run") != 0) {
        return count_trees(count, arguments);
    }
    char *own = cli_own_executable();
    int code = run_program(count > 1 ? arguments[1] : own, count > 2 ? count - 2 : 0, arguments + 2);
    spisor_memory_release(own);
    return code;
}

#if defined(_WIN32)

int wmain(int count, wchar_t **wide) {
    spisor_json_use_library_allocator();
    char **arguments = cli_utf8_arguments(count, wide);
    int code = arguments == NULL ? CLI_EXIT_MISUSED : run(count - 1, arguments + 1);
    cli_free_arguments(arguments, count);
    return code;
}

#else

int main(int count, char **arguments) {
    spisor_json_use_library_allocator();
    return run(count - 1, arguments + 1);
}

#endif
