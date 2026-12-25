#include "cli/words.h"

#include <string.h>

#include "cli/output.h"

#define HELP_OPTION "--help"
#define DEEPEST_WORD 8

/** The words a run came through, the first of them the program's own, whose name and help stand elsewhere. */
typedef struct word_path {
    const cli_word *at[DEEPEST_WORD];
    size_t depth;
} word_path;

static word_path running;

static void write_command(int to_error) {
    cli_write(to_error, cli_speaker()->name);
    for (size_t index = 1; index < running.depth; index++) {
        cli_write(to_error, " ");
        cli_write(to_error, running.at[index]->name);
    }
}

static void write_bytes(int to_error, const char *text, size_t length) {
    char part[256];
    while (length > 0) {
        size_t taken = length < sizeof part ? length : sizeof part - 1;
        memcpy(part, text, taken);
        part[taken] = 0;
        cli_write(to_error, part);
        text += taken;
        length -= taken;
    }
}

/** The word's usage, a line for each form of its arguments. */
static void write_forms(int to_error, const cli_word *word) {
    const char *form = word->arguments == NULL && word->below_count > 0 ? "<command>" : word->arguments;
    const char *beginning = "usage: ";
    do {
        size_t length = form == NULL ? 0 : strcspn(form, "\n");
        cli_write(to_error, beginning);
        write_command(to_error);
        cli_write(to_error, length == 0 ? "" : " ");
        write_bytes(to_error, form, length);
        cli_write(to_error, "\n");
        beginning = "       ";
        form = form == NULL || form[length] == 0 ? NULL : form + length + 1;
    } while (form != NULL);
}

static void write_below(int to_error, const cli_word *word) {
    size_t longest = 0;
    for (size_t index = 0; index < word->below_count; index++) {
        size_t length = strlen(word->below[index].name);
        longest = length > longest ? length : longest;
    }
    for (size_t index = 0; index < word->below_count; index++) {
        const cli_word *below = &word->below[index];
        cli_write(to_error, "  ");
        cli_write(to_error, below->name);
        for (size_t column = strlen(below->name); column < longest + 2; column++) {
            cli_write(to_error, " ");
        }
        cli_write(to_error, below->help);
        cli_write(to_error, "\n");
    }
}

static void write_help(int to_error) {
    const cli_word *word = running.at[running.depth - 1];
    write_forms(to_error, word);
    if (word->help != NULL) {
        cli_write(to_error, "  ");
        cli_write(to_error, word->help);
        cli_write(to_error, "\n");
    }
    if (word->below_count > 0) {
        cli_write(to_error, "\n");
        write_below(to_error, word);
    }
    if (running.depth == 1) {
        cli_write(to_error, "\n");
        cli_write(to_error, cli_speaker()->name);
        cli_write(to_error, " <command> " HELP_OPTION " says how a command is used.\n");
    }
}

int cli_misuse(const char *message) {
    cli_write(1, message);
    cli_write(1, "\n");
    if (running.depth > 0) {
        write_help(1);
    }
    return CLI_EXIT_MISUSED;
}

static const cli_word *word_named(const cli_word *word, const char *name) {
    for (size_t index = 0; index < word->below_count; index++) {
        if (strcmp(word->below[index].name, name) == 0) {
            return &word->below[index];
        }
    }
    return NULL;
}

static int run_running(int count, char **arguments) {
    const cli_word *word = running.at[running.depth - 1];
    while (count > 0 && word->run == NULL && running.depth < DEEPEST_WORD) {
        const cli_word *next = word_named(word, arguments[0]);
        if (next == NULL) {
            break;
        }
        running.at[running.depth++] = word = next;
        count--;
        arguments++;
    }
    if (count > 0 && strcmp(arguments[0], HELP_OPTION) == 0) {
        write_help(0);
        return CLI_EXIT_DONE;
    }
    return word->run != NULL ? word->run(count, arguments)
           : count == 0      ? cli_misuse("no command was given")
                             : cli_misuse("there is no such command");
}

int cli_run_words(const cli_word *words, size_t word_count, int count, char **arguments) {
    const cli_word program = {cli_speaker()->name, NULL, NULL, NULL, words, word_count};
    running.at[0] = &program;
    running.depth = 1;
    int code = run_running(count, arguments);
    running.depth = 0;
    return code;
}
