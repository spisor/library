#include "text_builder.h"
#include "allocation.h"

#include <stdlib.h>
#include <string.h>

#define FIRST_CAPACITY 64

void spisor_text_start(spisor_text *text) {
    text->bytes = NULL;
    text->length = 0;
    text->capacity = 0;
    text->failed = 0;
}

static int reserve(spisor_text *text, size_t more) {
    if (text->failed) {
        return 0;
    }
    if (text->length + more + 1 <= text->capacity) {
        return 1;
    }
    size_t capacity = text->capacity == 0 ? FIRST_CAPACITY : text->capacity;
    while (capacity < text->length + more + 1) {
        capacity *= 2;
    }
    char *grown = spisor_memory_reallocate(text->bytes, capacity);
    if (grown == NULL) {
        text->failed = 1;
        return 0;
    }
    text->bytes = grown;
    text->capacity = capacity;
    return 1;
}

int spisor_text_add_bytes(spisor_text *text, const char *bytes, size_t length) {
    if (!reserve(text, length)) {
        return 0;
    }
    if (length > 0) {
        memcpy(text->bytes + text->length, bytes, length);
    }
    text->length += length;
    text->bytes[text->length] = 0;
    return 1;
}

int spisor_text_add(spisor_text *text, const char *string) {
    return spisor_text_add_bytes(text, string, strlen(string));
}

int spisor_text_add_character(spisor_text *text, char character) {
    return spisor_text_add_bytes(text, &character, 1);
}

int spisor_text_add_escaped_byte(spisor_text *text, unsigned char byte) {
    static const char digits[] = "0123456789ABCDEF";
    char escaped[3] = {'%', digits[byte >> 4], digits[byte & 15]};
    return spisor_text_add_bytes(text, escaped, sizeof escaped);
}

void spisor_text_cut(spisor_text *text, size_t length) {
    if (text->bytes != NULL && length < text->length) {
        text->length = length;
        text->bytes[length] = 0;
    }
}

char *spisor_text_finish(spisor_text *text) {
    if (text->failed || !reserve(text, 0)) {
        spisor_text_discard(text);
        return NULL;
    }
    text->bytes[text->length] = 0;
    char *finished = text->bytes;
    spisor_text_start(text);
    return finished;
}

void spisor_text_discard(spisor_text *text) {
    spisor_memory_release(text->bytes);
    spisor_text_start(text);
}

char *spisor_joined_text(const char *const *parts, size_t count) {
    spisor_text text;
    spisor_text_start(&text);
    for (size_t index = 0; index < count; index++) {
        spisor_text_add(&text, parts[index]);
    }
    return spisor_text_finish(&text);
}

char *spisor_copy_bytes(const char *bytes, size_t length) {
    char *copy = spisor_memory_allocate(length + 1);
    if (copy != NULL) {
        memcpy(copy, bytes, length);
        copy[length] = 0;
    }
    return copy;
}
