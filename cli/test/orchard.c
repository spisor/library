#include <string.h>

#include "cli/answer.h"
#include "cli/arguments.h"
#include "cli/child.h"
#include "cli/options.h"
#include "cli/output.h"
#include "cli/own_executable.h"
#include "cli/refusal.h"
#include "cli/words.h"
#include "spisor/allocation.h"
#include "spisor/json_allocation.h"

/** @file The invented program the tests of the command line library run: it looks after trees and knows no host. */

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
    int code = !parsed        ? cli_misuse(problem == NULL ? "out of memory" : problem)
               : last == NULL ? cli_misuse("--tree <name> is required")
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

static int start(int count, char **arguments) {
    char *own = cli_own_executable();
    int code = run_program(count > 0 ? arguments[0] : own, count > 1 ? count - 1 : 0, arguments + 1);
    spisor_memory_release(own);
    return code;
}

static int list(int count, char **arguments) {
    static const char *const heads[] = {"Tree", "State"};
    int json_asked = cli_take_json_option(&count, arguments);
    if (count > 0) {
        return cli_misuse("list takes no argument but --json");
    }
    if (!cli_answers_a_person(json_asked)) {
        cJSON *trees = cJSON_Parse("{\"apple\": \"ripe\", \"an old pear tree behind the house\": \"fallen\"}");
        cli_print_json(trees);
        cJSON_Delete(trees);
        return CLI_EXIT_DONE;
    }
    const cli_cell apple[] = {{"apple", CLI_LOOK_PLAIN}, {"ripe", CLI_LOOK_GOOD}};
    const cli_cell pear[] = {{"an old pear tree behind the house", CLI_LOOK_PLAIN}, {"fallen", CLI_LOOK_BAD}};
    cli_table table;
    cli_start_table(&table, heads, 2, 1);
    cli_add_row(&table, apple);
    cli_add_row(&table, pear);
    int code = cli_print_table(&table) ? CLI_EXIT_DONE : cli_refuse(NULL);
    cli_free_table(&table);
    return code;
}

static int press(int count, char **arguments) {
    (void)arguments;
    return count == 0 ? CLI_EXIT_DONE : cli_misuse("press takes no arguments");
}

static const cli_word FRUIT[] = {
    {"press", NULL, "presses the fruit", press, NULL, 0},
    {"dry", NULL, "dries the fruit", press, NULL, 0},
};

static const cli_word WORDS[] = {
    {"trees", "--tree <name>...", "counts the trees that are named", count_trees, NULL, 0},
    {"list", "[--json]", "lists the trees", list, NULL, 0},
    {"start", "[<program>]\n<program> <argument>...", "starts a program, orchard itself without one", start, NULL, 0},
    {"fruit", NULL, "what is done with the fruit", NULL, FRUIT, sizeof FRUIT / sizeof *FRUIT},
};

static int run(int count, char **arguments) {
    cli_speak_for(&ORCHARD);
    return cli_run_words(WORDS, sizeof WORDS / sizeof *WORDS, count, arguments);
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
