#ifndef PROGRAM_PAGE_TABLE_H
#define PROGRAM_PAGE_TABLE_H

#include <stddef.h>

#include "terminal/pages.h"

/** The pages one maker tells: those whose names begin with `prefix`, the empty one taking every name. */
typedef struct spisor_program_page_part {
    const char *prefix;
    const terminal_program *program;
} spisor_program_page_part;

#define SPISOR_PROGRAM_MOST_PAGE_PARTS 16

/** What a terminal is given for the pages of several makers. Its parts are asked in their order. */
typedef struct spisor_program_page_table {
    /** What `open` of the terminal takes; the table must stay where it is while the terminal is open. */
    terminal_program program;
    spisor_program_page_part parts[SPISOR_PROGRAM_MOST_PAGE_PARTS];
    size_t count;
    /** The part whose page was told last, NULL before the first. */
    const spisor_program_page_part *shown;
} spisor_program_page_table;

void spisor_program_start_page_table(spisor_program_page_table *table);

/** Adds part, whose texts and program are borrowed, behind those there are; 0 when the table is full. */
int spisor_program_add_page_part(spisor_program_page_table *table, spisor_program_page_part part);

#endif
