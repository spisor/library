#ifndef PROGRAM_PAGES_H
#define PROGRAM_PAGES_H

#include "cJSON.h"
#include "program/program.h"
#include "terminal/pages.h"

/**
 * @file
 * The pages of a program in its terminal, drawn by the library that draws. The program says what its pages are; the frame
 * sees whether they can be shown, opens the terminal, runs it and closes both in their order.
 */

typedef enum spisor_program_pages_outcome {
    SPISOR_PROGRAM_PAGES_SHOWN,
    /** Nobody would see them: there is no terminal, it cannot be drawn on, or the user chose no library that draws. */
    SPISOR_PROGRAM_PAGES_UNSEEN,
    SPISOR_PROGRAM_PAGES_FAILED
} spisor_program_pages_outcome;

/** How pages that were shown ended: the exit code, and whether the program ended them with spisor_program_leave_pages. */
typedef struct spisor_program_pages_ending {
    int code;
    int is_asked;
} spisor_program_pages_ending;

/**
 * What is shown: `name`, the command the user typed, `page`, the first one, and what makes them, each call given `context`.
 */
typedef struct spisor_program_shown_pages {
    const char *name;
    const char *page;
    void *context;
    /**
     * Makes what the terminal is opened with, which lives until close; NULL with *refusal set, or with it NULL when memory
     * ran out. Called only once somebody would see the pages, and before the terminal is touched, so what may fail belongs
     * here.
     */
    const terminal_program *(*prepare)(void *context, cJSON **refusal);
    /** Opens what needs the writer, before the first page is told; 0 with *refusal set as above. */
    int (*open)(void *context, const terminal_writer *writer, cJSON **refusal);
    /** Called once after prepare, whatever that and open answered, while the terminal is still open. */
    void (*close)(void *context, int is_signalled);
} spisor_program_shown_pages;

/**
 * Shows the pages until the user leaves them, the program ends them or a signal does, whose code is then 128 and its
 * number. The terminal and its signals are free again when it returns. *ending is what the pages came to when they were
 * shown, *refusal why they failed, NULL when memory ran out.
 */
spisor_program_pages_outcome spisor_program_show_pages(spisor_program *program, const spisor_program_shown_pages *shown,
                                                       spisor_program_pages_ending *ending, cJSON **refusal);

/** Ends the pages that are shown with code, asked while the terminal calls the program. Nothing when none are. */
void spisor_program_leave_pages(spisor_program *program, int code);

#endif
