#ifndef CLI_ANSWER_H
#define CLI_ANSWER_H

#include <stddef.h>

/** @file What a command answers: a table for a person at a terminal, and JSON (cli_print_json) for a program. */

/** What a cell says of its row, shown by its colour where there is colour, so its text has to say it too. */
typedef enum cli_look { CLI_LOOK_PLAIN, CLI_LOOK_GOOD, CLI_LOOK_WARNING, CLI_LOOK_BAD } cli_look;

/** One cell to add; a NULL text is an empty one. */
typedef struct cli_cell {
    const char *text;
    cli_look look;
} cli_cell;

/** Rows under a head for each column. That memory ran out for a row is kept until the table is printed. */
typedef struct cli_table {
    const char *const *heads;
    size_t column_count;
    size_t vital;
    cli_cell *cells;
    size_t cell_count;
    size_t capacity;
    int failed;
} cli_table;

/**
 * Takes `--json` out of the arguments wherever it stands before CLI_END_OF_OPTIONS (cli/options.h): whether it was
 * there. What stands after that is left alone, since it is for the program the arguments are handed on to.
 */
int cli_take_json_option(int *count, char **arguments);

/** Whether the answer is for a person: standard output is a terminal, and no JSON was asked for. */
int cli_answers_a_person(int json_asked);

/**
 * An empty table under column_count heads, which live as long as it does, freed with cli_free_table. vital is the index
 * of the column that says what matters most, such as that something is damaged; it is never cut.
 */
void cli_start_table(cli_table *table, const char *const *heads, size_t column_count, size_t vital);

/** Adds a copy of a row, a cell for each head, with what cli_printable escapes made visible. */
void cli_add_row(cli_table *table, const cli_cell *cells);

/**
 * The table as lines, freed; NULL when memory ran out for it or for a row before. No line is wider than width columns,
 * 0 for as wide as it is: the widest columns but the vital one are cut first, a cut text ending in "...". Where not even
 * that makes room for every column, each row is written as lines of its own, a head and its whole text on each, so
 * nothing is left out. A wide character counts as two columns and a combining one as none.
 */
char *cli_drawn_table(const cli_table *table, size_t width, int in_colour);

/**
 * Prints the table on standard output, cut to the terminal's width and in colour where the terminal shows some; 0 when
 * memory ran out, with nothing printed.
 */
int cli_print_table(const cli_table *table);

void cli_free_table(cli_table *table);

#endif
