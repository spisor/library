#ifndef CLI_WORDS_H
#define CLI_WORDS_H

#include <stddef.h>

/** One word of a command line, which runs a command or leads to the words below it. */
typedef struct cli_word {
    const char *name;
    /** What follows the word, as its usage shows it, one line for each form; NULL for nothing, or for the words below. */
    const char *arguments;
    /** What the word does, in one line. */
    const char *help;
    /** Runs the word with the arguments after it and answers the exit code; NULL for a word that has some below it. */
    int (*run)(int count, char **arguments);
    const struct cli_word *below;
    size_t below_count;
} cli_word;

/**
 * Runs the word of words the arguments begin with and answers its exit code. `--help` in place of a word, or right after
 * one, prints what there is on standard output. No word or one that is not there is misused, with what there is on
 * standard error.
 *
 * @implNote A word that is not there is never repeated, nor is what follows it, since either may be a secret.
 */
int cli_run_words(const cli_word *words, size_t word_count, int count, char **arguments);

/**
 * Prints message and how the word being run is used on standard error, message alone outside of one, and answers
 * CLI_EXIT_MISUSED.
 */
int cli_misuse(const char *message);

#endif
