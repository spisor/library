#include "cli/answer.h"

#include <string.h>

#include "allocation.h"
#include "cli/output.h"
#include "cli/terminal_look.h"
#include "cli/terminal_question.h"
#include "cli/text_width.h"
#include "text_builder.h"

#define JSON_OPTION "--json"
#define GAP 2
#define CUT_MARK "..."
/** What a column is cut to at most, so that something stands before the mark. */
#define NARROWEST 8
#define FIRST_ROWS 8

#define HEAD_LOOK "\x1b[1m"
#define END_OF_LOOK "\x1b[0m"

static const char *const LOOKS[] = {"", "\x1b[32m", "\x1b[33m", "\x1b[31m"};

int cli_take_json_option(int *count, char **arguments) {
    int kept = 0;
    for (int index = 0; index < *count; index++) {
        if (strcmp(arguments[index], JSON_OPTION) != 0) {
            arguments[kept++] = arguments[index];
        }
    }
    int asked = kept < *count;
    *count = kept;
    return asked;
}

int cli_answers_a_person(int json_asked) {
    return !json_asked && cli_output_is_terminal();
}

void cli_start_table(cli_table *table, const char *const *heads, size_t column_count) {
    memset(table, 0, sizeof *table);
    table->heads = heads;
    table->column_count = column_count;
}

static int reserve_row(cli_table *table) {
    if (table->cell_count + table->column_count <= table->capacity) {
        return 1;
    }
    size_t capacity = table->capacity == 0 ? FIRST_ROWS * table->column_count : table->capacity * 2;
    cli_cell *cells = spisor_memory_reallocate(table->cells, capacity * sizeof *cells);
    if (cells == NULL) {
        return 0;
    }
    table->cells = cells;
    table->capacity = capacity;
    return 1;
}

void cli_add_row(cli_table *table, const cli_cell *cells) {
    if (table->failed || !reserve_row(table)) {
        table->failed = 1;
        return;
    }
    for (size_t column = 0; column < table->column_count; column++) {
        cli_cell added = {cli_printable(cells[column].text == NULL ? "" : cells[column].text), cells[column].look};
        table->failed = table->failed || added.text == NULL;
        table->cells[table->cell_count++] = added;
    }
}

/** Narrows the widest of widths until count columns fit into width, leaving out from the right what cannot; how many fit. */
static size_t fit(size_t *widths, size_t count, size_t width) {
    for (;;) {
        size_t total = 0;
        size_t widest = 0;
        for (size_t column = 0; column < count; column++) {
            total += widths[column] + (column == 0 ? 0 : GAP);
            widest = widths[column] > widths[widest] ? column : widest;
        }
        if (total <= width) {
            return count;
        }
        if (widths[widest] > NARROWEST) {
            widths[widest]--;
        } else if (count > 1) {
            count--;
        } else {
            widths[0] = width;
        }
    }
}

static void measure(const cli_table *table, size_t *widths) {
    for (size_t column = 0; column < table->column_count; column++) {
        widths[column] = cli_text_width(table->heads[column], strlen(table->heads[column]));
        for (size_t cell = column; cell < table->cell_count; cell += table->column_count) {
            size_t width = cli_text_width(table->cells[cell].text, strlen(table->cells[cell].text));
            widths[column] = width > widths[column] ? width : widths[column];
        }
    }
}

/** Adds text cut to width; the columns it took. */
static size_t add_cut(spisor_text *drawn, const char *text, size_t width) {
    size_t length = strlen(text);
    size_t whole = cli_text_width(text, length);
    if (whole <= width) {
        spisor_text_add(drawn, text);
        return whole;
    }
    const char *mark = width > strlen(CUT_MARK) ? CUT_MARK : "";
    length = cli_fitting_length(text, width - strlen(mark));
    spisor_text_add_bytes(drawn, text, length);
    spisor_text_add(drawn, mark);
    return cli_text_width(text, length) + strlen(mark);
}

/** Adds one line, its texts taken from cells or, for NULL, the heads, unpadded at its end. */
static void add_line(spisor_text *drawn, const cli_table *table, const cli_cell *cells, const size_t *widths, size_t shown,
                     int in_colour) {
    size_t missing = 0;
    for (size_t column = 0; column < shown; column++) {
        const char *text = cells == NULL ? table->heads[column] : cells[column].text;
        const char *look = !in_colour ? "" : cells == NULL ? HEAD_LOOK : LOOKS[cells[column].look];
        if (text[0] == 0) {
            missing += widths[column] + GAP;
            continue;
        }
        for (; missing > 0; missing--) {
            spisor_text_add_character(drawn, ' ');
        }
        spisor_text_add(drawn, look);
        missing = widths[column] - add_cut(drawn, text, widths[column]) + GAP;
        spisor_text_add(drawn, look[0] == 0 ? "" : END_OF_LOOK);
    }
    spisor_text_add_character(drawn, '\n');
}

char *cli_drawn_table(const cli_table *table, size_t width, int in_colour) {
    size_t *widths = table->failed ? NULL : spisor_memory_allocate_zeroed(table->column_count, sizeof *widths);
    if (widths == NULL) {
        return NULL;
    }
    measure(table, widths);
    size_t shown = width == 0 ? table->column_count : fit(widths, table->column_count, width);
    spisor_text drawn;
    spisor_text_start(&drawn);
    add_line(&drawn, table, NULL, widths, shown, in_colour);
    for (size_t cell = 0; cell < table->cell_count; cell += table->column_count) {
        add_line(&drawn, table, table->cells + cell, widths, shown, in_colour);
    }
    spisor_memory_release(widths);
    return spisor_text_finish(&drawn);
}

int cli_print_table(const cli_table *table) {
    char *drawn = cli_drawn_table(table, cli_terminal_width(), cli_shows_colour());
    if (drawn != NULL) {
        cli_write(0, drawn);
    }
    spisor_memory_release(drawn);
    return drawn != NULL;
}

void cli_free_table(cli_table *table) {
    for (size_t index = 0; index < table->cell_count; index++) {
        spisor_memory_release((char *)table->cells[index].text);
    }
    spisor_memory_release(table->cells);
    memset(table, 0, sizeof *table);
}
