#ifndef RUNTIME_PAGES_FIELD_H
#define RUNTIME_PAGES_FIELD_H

#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "spisor/status.h"

/** What a page knows of a stored secret. It never reads one, so before it stored or took one out it knows nothing. */
typedef enum runtime_pages_secret {
    RUNTIME_PAGES_SECRET_UNKNOWN = 0,
    RUNTIME_PAGES_SECRET_STORED = 1,
    RUNTIME_PAGES_SECRET_GONE = 2
} runtime_pages_secret;

/**
 * One thing the user fills in, a plugin's setting or an input of its action. `key`, `label`, `help` and `choices` belong to
 * the manifest it was read from. `text` is what the field holds as it is typed, never NULL once the field was started, and
 * for a secret only what was typed since; `problem` is why it was refused, NULL for nothing. Freed with
 * runtime_pages_field_free.
 */
typedef struct runtime_pages_field {
    const char *key;
    const char *label;
    const char *help;
    const cJSON *choices;
    /** A runtime_ui_field_kind. */
    uint32_t kind;
    int is_optional;
    int is_advanced;
    int is_edited;
    /** Whether the user chose to take the stored secret out. */
    int takes_out;
    runtime_pages_secret secret;
    char *text;
    char *problem;
} runtime_pages_field;

/** Fills field from its declaration, a member of a manifest's settings or of an action's inputs; 0 out of memory. */
int runtime_pages_field_start(runtime_pages_field *field, const cJSON *declaration);

/** Frees what the field holds, a secret's text overwritten first. */
void runtime_pages_field_free(runtime_pages_field *field);

/** Replaces the field's text by a copy of text, the old one overwritten, its problem gone; 0 when memory runs out. */
int runtime_pages_field_hold(runtime_pages_field *field, const char *text);

/** Sets why the field was refused, with what to do, fix NULL for nothing; 0 when memory runs out. */
int runtime_pages_field_refuse(runtime_pages_field *field, const char *problem, const char *fix);

/**
 * value, NULL for none, as the one line a field of kind is typed as, freed: a list with commas and a record as name=value
 * with commas, and as JSON where that would not read back as the same value; NULL when memory runs out.
 */
char *runtime_pages_text_of(uint32_t kind, const cJSON *value);

/**
 * The value the text stands for in a field of kind, as a new tree, a JSON null for a number, choice or JSON left empty.
 *
 * @return OK; REFUSED, saying what the text is not; OUT_OF_MEMORY.
 */
spisor_status runtime_pages_value_of(uint32_t kind, const char *text, cJSON **value, spisor_refusal *refusal);

#endif
