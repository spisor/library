#ifndef RUNTIME_PAGES_PAINT_H
#define RUNTIME_PAGES_PAINT_H

#include "pages/field.h"
#include "runtime/pages.h"
#include "spisor/definition.h"

#define RUNTIME_PAGES_ENTER "enter"

/**
 * One row that can be chosen, `enter` saying what Enter does there, or that only tells for an id of NULL, with one cell;
 * about NULL for nothing.
 */
typedef struct runtime_pages_row {
    const char *id;
    const char *label;
    const char *cell;
    /** A terminal_role. */
    uint32_t role;
    const char *about;
    const char *enter;
} runtime_pages_row;

void runtime_pages_paint_row(const terminal_writer *writer, const runtime_pages_row *row);

/** A row to choose that needs no more than its label and what Enter does there. */
void runtime_pages_paint_choice(const terminal_writer *writer, const char *id, const char *label, const char *enter);

/** The note at index, found by the size the notes state, which may be a later version's. */
const runtime_pages_note *runtime_pages_note_at(const runtime_pages_question *question, size_t index);

/** Tells what a question says, its title first. */
void runtime_pages_paint_question(const terminal_writer *writer, const runtime_pages_question *question);

/** The two rows that answer, as `offer_answers` tells them; 0 with nothing told when memory runs out. */
int runtime_pages_paint_answers(const terminal_writer *writer, const char *no, const char *yes);

/** What Enter on the row answers. */
runtime_pages_answer runtime_pages_answer_of(const char *row);

/** A paragraph, nothing for a text of NULL. */
void runtime_pages_paint_text(const terminal_writer *writer, const char *text, uint32_t role);

/** One column with nothing in its cells' way, begun after a heading. */
void runtime_pages_paint_column(const terminal_writer *writer, const char *label, uint32_t rank);

/** kind and key as one id, freed; NULL when memory runs out. */
char *runtime_pages_id(const char *kind, const char *key);

/** What of id stands behind kind, NULL for an id of another kind. */
const char *runtime_pages_id_after(const char *id, const char *kind);

/** The field under the id of kind and its key, `choices` its choices, NULL for the field's own; 0 when memory runs out. */
int runtime_pages_paint_field(const terminal_writer *writer, const char *kind, const runtime_pages_field *field,
                              const terminal_choice *choices, size_t choice_count, const char *help);

#endif
