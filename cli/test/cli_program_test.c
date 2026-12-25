#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "orchard_run.h"

#define USAGE "usage: orchard --tree <name>... | orchard run <program>\n"

static void takes_an_option_as_often_as_it_is_given_in_both_forms(void) {
    expect_run("--tree apple --tree=pear", 0, "[\n  \"apple\",\n  \"pear\"\n]\n");
}

static void refuses_with_the_fix_as_the_program_shows_it(void) {
    expect_run("--tree=fig", 1, "fig is no tree of this orchard\nfix: look again on a ladder\n");
}

static void names_an_unknown_option_without_its_value_and_says_how_it_is_used(void) {
    expect_run("--key=hush", 2, "unknown option --key\n" USAGE);
    expect_run("--tree", 2, "--tree needs a value\n" USAGE);
}

static void runs_a_program_and_answers_its_exit_code(void) {
    expect_run("run \"" ORCHARD_PATH "\" --tree=pear", 0, "[\n  \"pear\"\n]\n");
    expect_run("run \"" ORCHARD_PATH "\" --tree=fig", 1, "fig is no tree of this orchard\nfix: look again on a ladder\n");
}

static void says_how_to_mend_what_does_not_start_in_the_program_s_words(void) {
    orchard_run run = run_orchard("run \"" ORCHARD_PATH ".absent.exe\"");
    CHECK(run.code == 1);
    CHECK(strstr(run.said, "could not be started: ") != NULL);
    CHECK(strstr(run.said, "fix: install the application again, or run orchard plant on a ladder\n") != NULL);
}

int main(void) {
    takes_an_option_as_often_as_it_is_given_in_both_forms();
    refuses_with_the_fix_as_the_program_shows_it();
    names_an_unknown_option_without_its_value_and_says_how_it_is_used();
    runs_a_program_and_answers_its_exit_code();
    says_how_to_mend_what_does_not_start_in_the_program_s_words();
    return check_summary("cli_program_test");
}
