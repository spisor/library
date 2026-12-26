#ifndef TERMINAL_PAGES_H
#define TERMINAL_PAGES_H

/**
 * @file
 * The contract of the pages a program shows in its terminal, as `weivel-library header` makes it from
 * `terminal/pages.contracts`. What each operation means stands in the CONTRACT.md of the
 * library that answers it.
 *
 * Two things were changed by hand after the tool: its own `spisor_refusal` was taken out, since `spisor/status.h` defines
 * it, and the status is `spisor_status`. Do the same when it is made anew.
 *
 * Whoever makes pages needs a `terminal_writer` only, which another library may hand on: it is bound to one opened
 * terminal, and can neither run nor close it.
 */

#include <stddef.h>
#include <stdint.h>

#include "spisor/status.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct terminal_opened terminal_opened;

typedef enum terminal_scheme {
    TERMINAL_SCHEME_SYSTEM = 0,
    TERMINAL_SCHEME_LIGHT = 1,
    TERMINAL_SCHEME_DARK = 2
} terminal_scheme;

typedef enum terminal_role {
    TERMINAL_ROLE_TEXT = 0,
    TERMINAL_ROLE_TEXT_MUTED = 1,
    TERMINAL_ROLE_ACCENT_TEXT = 2,
    TERMINAL_ROLE_SUCCESS_TEXT = 3,
    TERMINAL_ROLE_WARNING_TEXT = 4,
    TERMINAL_ROLE_DANGER_TEXT = 5,
    TERMINAL_ROLE_BACKGROUND = 6,
    TERMINAL_ROLE_SELECTION = 7,
    TERMINAL_ROLE_BORDER = 8
} terminal_role;

typedef enum terminal_reason {
    TERMINAL_REASON_LEFT = 1,
    TERMINAL_REASON_ASKED = 2,
    TERMINAL_REASON_SIGNAL = 3
} terminal_reason;

typedef enum terminal_align {
    TERMINAL_ALIGN_START = 0,
    TERMINAL_ALIGN_END = 1
} terminal_align;

typedef enum terminal_cut {
    TERMINAL_CUT_END = 0,
    TERMINAL_CUT_START = 1
} terminal_cut;

typedef enum terminal_kind {
    TERMINAL_KIND_TEXT = 0,
    TERMINAL_KIND_SECRET = 1,
    TERMINAL_KIND_NUMBER = 2,
    TERMINAL_KIND_SWITCH = 3,
    TERMINAL_KIND_CHOICE = 4
} terminal_kind;

typedef struct terminal_colour {
    /** A terminal_role. */
    uint32_t role;
    /** A terminal_scheme. */
    uint32_t scheme;
    uint32_t colour;
    uint32_t sixteen;
} terminal_colour;

/** First shape ends at `colour_count`. */
typedef struct terminal_options {
    uint32_t size;
    const char *name;
    const char *page;
    /** A terminal_scheme. */
    uint32_t scheme;
    const terminal_colour *colours;
    size_t colour_count;
} terminal_options;

/** First shape ends at `signal`. */
typedef struct terminal_ending {
    uint32_t size;
    /** A terminal_reason. */
    uint32_t reason;
    uint32_t code;
    uint32_t signal;
} terminal_ending;

/** First shape ends at `draw`. */
typedef struct terminal_program {
    uint32_t size;
    void *context;
    spisor_status (*tell)(void *context, const char *page);
    spisor_status (*chosen)(void *context, const char *page, const char *row, const char *key);
    spisor_status (*filled)(void *context, const char *page, const char *field, const char *value);
    spisor_status (*left)(void *context, const char *page);
    spisor_status (*draw)(void *context, const char *page, const char *area, uint32_t columns, uint32_t lines);
} terminal_program;

/** First shape ends at `rank`. */
typedef struct terminal_column {
    uint32_t size;
    const char *label;
    /** A terminal_align. */
    uint32_t align;
    /** A terminal_cut. */
    uint32_t cut;
    uint32_t rank;
} terminal_column;

typedef struct terminal_cell {
    const char *text;
    /** A terminal_role. */
    uint32_t role;
} terminal_cell;

typedef struct terminal_key {
    const char *key;
    const char *label;
} terminal_key;

/** First shape ends at `key_count`. */
typedef struct terminal_row {
    uint32_t size;
    const char *id;
    const char *label;
    const terminal_cell *cells;
    size_t cell_count;
    const char *about;
    const terminal_key *keys;
    size_t key_count;
} terminal_row;

/** First shape ends at `detail`. */
typedef struct terminal_bar {
    uint32_t size;
    const char *label;
    uint32_t is_known;
    uint32_t thousandths;
    /** A terminal_role. */
    uint32_t role;
    const char *detail;
} terminal_bar;

typedef struct terminal_choice {
    const char *value;
    const char *label;
} terminal_choice;

/** First shape ends at `problem`. */
typedef struct terminal_field {
    uint32_t size;
    const char *id;
    const char *label;
    /** A terminal_kind. */
    uint32_t kind;
    const char *value;
    uint32_t is_held;
    const terminal_choice *choices;
    size_t choice_count;
    const char *help;
    const char *problem;
} terminal_field;

/** First shape ends at `lines`. */
typedef struct terminal_area {
    uint32_t size;
    const char *id;
    uint32_t lines;
} terminal_area;

/** First shape ends at `is_bold`. */
typedef struct terminal_put {
    uint32_t size;
    uint32_t column;
    uint32_t line;
    const char *text;
    /** A terminal_role. */
    uint32_t role;
    /** A terminal_role. */
    uint32_t background;
    uint32_t is_bold;
} terminal_put;

/**
 * What a page is made with, bound to the terminal it was opened with. `changed` may be called from any thread, the
 * others only while the program is being called. After `close` each of them answers SPISOR_REFUSED and does nothing.
 * First shape ends at `stand`.
 */
typedef struct terminal_writer {
    uint32_t size;
    void *context;
    spisor_status (*changed)(void *context);
    spisor_status (*go)(void *context, const char *page);
    spisor_status (*back)(void *context);
    spisor_status (*hand_over)(void *context);
    spisor_status (*await_key)(void *context, const char *words);
    spisor_status (*title)(void *context, const char *title, const char *beside);
    /**
     * @param role a terminal_role.
     */
    spisor_status (*text)(void *context, const char *text, uint32_t role);
    spisor_status (*heading)(void *context, const char *heading);
    spisor_status (*column)(void *context, const terminal_column *column);
    spisor_status (*row)(void *context, const terminal_row *row);
    spisor_status (*bar)(void *context, const terminal_bar *bar);
    spisor_status (*field)(void *context, const terminal_field *field);
    spisor_status (*area)(void *context, const terminal_area *area);
    spisor_status (*put)(void *context, const terminal_put *put);
    spisor_status (*tab)(void *context, const char *id, const char *label, uint32_t is_shown);
    spisor_status (*search)(void *context, const char *label);
    /**
     * @param role a terminal_role.
     */
    spisor_status (*status)(void *context, const char *status, uint32_t role);
    spisor_status (*key)(void *context, const char *key, const char *label);
    spisor_status (*stand)(void *context, const char *id);
} terminal_writer;

/** The contract `terminal.pages.0`. First shape ends at `release_refusal`. @revision 1 */
typedef struct terminal_pages {
    uint32_t size;
    void *context;
    spisor_status (*open)(void *context, const terminal_options *options, const terminal_program *program,
                          terminal_opened **terminal, const terminal_writer **writer, spisor_refusal *refusal);
    /**
     * @blocking until it answers.
     */
    spisor_status (*run)(void *context, terminal_opened *terminal, terminal_ending *ending, spisor_refusal *refusal);
    spisor_status (*leave)(void *context, terminal_opened *terminal, uint32_t code);
    void (*close)(void *context, terminal_opened *terminal);
    void (*release_refusal)(void *context, spisor_refusal *refusal);
} terminal_pages;

#ifdef __cplusplus
}
#endif

#endif
