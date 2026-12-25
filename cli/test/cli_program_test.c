#if !defined(_WIN32)
#define _GNU_SOURCE
#define _DARWIN_C_SOURCE
#endif

#include "orchard_run.h"

#define TREES_USAGE "usage: orchard trees --tree <name>...\n  counts the trees that are named\n"
#define ORCHARD_HELP                                                                                                  \
    "usage: orchard <command>\n"                                                                                     \
    "\n"                                                                                                              \
    "  trees  counts the trees that are named\n"                                                                      \
    "  list   lists the trees\n"                                                                                       \
    "  start  starts a program, orchard itself without one\n"                                                         \
    "  fruit  what is done with the fruit\n"                                                                          \
    "\n"                                                                                                              \
    "orchard <command> --help says how a command is used.\n"
#define FRUIT_HELP                                                                                                    \
    "usage: orchard fruit <command>\n"                                                                                \
    "  what is done with the fruit\n"                                                                                 \
    "\n"                                                                                                              \
    "  press  presses the fruit\n"                                                                                    \
    "  dry    dries the fruit\n"

static void takes_an_option_as_often_as_it_is_given_in_both_forms(void) {
    expect_run("trees --tree apple --tree=pear", 0, "[\n  \"apple\",\n  \"pear\"\n]\n");
}

static void refuses_with_the_fix_as_the_program_shows_it(void) {
    expect_run("trees --tree=fig", 1, "fig is no tree of this orchard\nfix: look again on a ladder\n");
}

static void names_an_unknown_option_without_its_value_and_says_how_it_is_used(void) {
    expect_run("trees --key=hush", 2, "unknown option --key\n" TREES_USAGE);
    expect_run("trees --tree", 2, "--tree needs a value\n" TREES_USAGE);
}

static void runs_a_program_and_answers_its_exit_code(void) {
    expect_run("start \"" ORCHARD_PATH "\" trees --tree=pear", 0, "[\n  \"pear\"\n]\n");
    expect_run("start \"" ORCHARD_PATH "\" trees --tree=fig", 1, "fig is no tree of this orchard\nfix: look again on a ladder\n");
}

static void says_how_to_mend_what_does_not_start_in_the_program_s_words(void) {
    orchard_run run = run_orchard("start \"" ORCHARD_PATH ".absent.exe\"");
    CHECK(run.code == 1);
    CHECK(strstr(run.said, "could not be started: ") != NULL);
    CHECK(strstr(run.said, "fix: install the application again, or run orchard plant on a ladder\n") != NULL);
}

static void a_misspelt_word_and_a_secret_after_it_are_never_printed(void) {
    expect_run("treees hush-hush", 2, "there is no such command\n" ORCHARD_HELP);
    expect_run("hush-hush", 2, "there is no such command\n" ORCHARD_HELP);
    expect_run("fruit prss hush-hush", 2, "there is no such command\n" FRUIT_HELP);
}

static void no_word_is_misused_and_shows_the_words(void) {
    expect_run("", 2, "no command was given\n" ORCHARD_HELP);
    expect_run("fruit", 2, "no command was given\n" FRUIT_HELP);
}

static void help_says_what_there_is_and_how_each_word_is_used(void) {
    expect_run("--help", 0, ORCHARD_HELP);
    expect_run("trees --help", 0, TREES_USAGE);
    expect_run("start --help", 0,
               "usage: orchard start [<program>]\n"
               "       orchard start <program> <argument>...\n"
               "  starts a program, orchard itself without one\n");
    expect_run("fruit --help", 0, FRUIT_HELP);
    expect_run("fruit dry --help", 0, "usage: orchard fruit dry\n  dries the fruit\n");
}

static void a_word_below_a_word_runs_and_names_both_when_it_is_misused(void) {
    expect_run("fruit press", 0, "");
    expect_run("fruit press hard", 2, "press takes no arguments\nusage: orchard fruit press\n  presses the fruit\n");
}

static void help_after_an_argument_belongs_to_the_command(void) {
    expect_run("start \"" ORCHARD_PATH "\" fruit --help", 0, FRUIT_HELP);
}

static void a_stray_argument_is_never_printed(void) {
    expect_run("trees --tree=pear a-secret", 2, "one argument too many\n" TREES_USAGE);
}

#define LISTED_JSON "{\n  \"apple\": \"ripe\",\n  \"an old pear tree behind the house\": \"fallen\"\n}\n"

static void a_program_that_reads_the_answer_gets_json(void) {
    expect_run("list", 0, LISTED_JSON);
    expect_run("list --json", 0, LISTED_JSON);
}

#if !defined(_WIN32)
static void a_person_gets_a_table_as_wide_as_the_terminal(void) {
    expect_run_in_a_terminal("list", NULL, 30,
                             "\x1b[1mTree\x1b[0m                    \x1b[1mState\x1b[0m\n"
                             "apple                   \x1b[32mripe\x1b[0m\n"
                             "an old pear tree be...  \x1b[31mfallen\x1b[0m\n");
    expect_run_in_a_terminal("list --json", NULL, 30, LISTED_JSON);
}

static void no_colour_is_shown_where_none_is_wanted(void) {
    static const char plain[] =
        "Tree                    State\napple                   ripe\nan old pear tree be...  fallen\n";
    expect_run_in_a_terminal("list", "NO_COLOR=1", 30, plain);
    expect_run_in_a_terminal("list", "TERM=dumb", 30, plain);
}
#endif

int main(void) {
    a_program_that_reads_the_answer_gets_json();
#if !defined(_WIN32)
    a_person_gets_a_table_as_wide_as_the_terminal();
    no_colour_is_shown_where_none_is_wanted();
#endif
    a_misspelt_word_and_a_secret_after_it_are_never_printed();
    no_word_is_misused_and_shows_the_words();
    help_says_what_there_is_and_how_each_word_is_used();
    a_word_below_a_word_runs_and_names_both_when_it_is_misused();
    help_after_an_argument_belongs_to_the_command();
    a_stray_argument_is_never_printed();
    takes_an_option_as_often_as_it_is_given_in_both_forms();
    refuses_with_the_fix_as_the_program_shows_it();
    names_an_unknown_option_without_its_value_and_says_how_it_is_used();
    runs_a_program_and_answers_its_exit_code();
    says_how_to_mend_what_does_not_start_in_the_program_s_words();
    return check_summary("cli_program_test");
}
