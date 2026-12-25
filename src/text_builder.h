#ifndef SPISOR_TEXT_BUILDER_H
#define SPISOR_TEXT_BUILDER_H

#include <stddef.h>

#include "text_copy.h"

/**
 * A growing NUL-terminated string. Every append answers 0 once memory has run out and keeps answering
 * 0, so a caller checks the last one, or failed, rather than every one.
 */
typedef struct spisor_text {
    char *bytes;
    size_t length;
    size_t capacity;
    int failed;
} spisor_text;

void spisor_text_start(spisor_text *text);

int spisor_text_add_bytes(spisor_text *text, const char *bytes, size_t length);

int spisor_text_add(spisor_text *text, const char *string);

int spisor_text_add_character(spisor_text *text, char character);

/** Appends the byte as %XX with uppercase hex. */
int spisor_text_add_escaped_byte(spisor_text *text, unsigned char byte);

void spisor_text_cut(spisor_text *text, size_t length);

/** Hands over the string, or NULL when memory ran out; the text is empty again afterwards. */
char *spisor_text_finish(spisor_text *text);

void spisor_text_discard(spisor_text *text);

/** The parts written one after another, freed; NULL when memory runs out. */
char *spisor_joined_text(const char *const *parts, size_t count);

/** A copy of length bytes of bytes, NUL-terminated, freed. */
char *spisor_copy_bytes(const char *bytes, size_t length);

#endif
