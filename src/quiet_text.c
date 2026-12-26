#include "quiet_text.h"

#include <string.h>

#include "allocation.h"

#define FIRST_CAPACITY 1024

/** Has bytes hold length of them and a NUL, length being no more than most_bytes. */
static int make_room(spisor_quiet_text *text, size_t length) {
    if (text->bytes != NULL && length <= text->capacity) {
        return 1;
    }
    size_t capacity = text->capacity < FIRST_CAPACITY ? FIRST_CAPACITY : text->capacity * 2;
    capacity = capacity < length ? length : capacity;
    capacity = capacity > text->most_bytes ? text->most_bytes : capacity;
    char *grown = spisor_memory_reallocate(text->bytes, capacity + 1);
    if (grown == NULL) {
        text->is_out_of_memory = 1;
        return 0;
    }
    text->bytes = grown;
    text->capacity = capacity;
    return 1;
}

static void append(spisor_quiet_text *text, const char *bytes, size_t length) {
    if (make_room(text, text->length + length)) {
        memcpy(text->bytes + text->length, bytes, length);
        text->length += length;
    }
}

static void take_last(spisor_quiet_text *text, const char *bytes, size_t length) {
    size_t kept = length < text->most_bytes ? length : text->most_bytes;
    size_t room = text->most_bytes - text->length;
    size_t dropped = kept > room ? kept - room : 0;
    if (dropped > 0) {
        memmove(text->bytes, text->bytes + dropped, text->length - dropped);
        text->length -= dropped;
    }
    text->is_cut = text->is_cut || dropped > 0 || kept < length;
    append(text, bytes + length - kept, kept);
}

void spisor_quiet_text_take(spisor_quiet_text *text, const char *bytes, size_t length) {
    if (text->is_out_of_memory) {
        return;
    }
    if (text->keeps_last) {
        take_last(text, bytes, length);
        return;
    }
    size_t room = text->most_bytes - text->length;
    text->is_cut = text->is_cut || length > room;
    append(text, bytes, length < room ? length : room);
}

int spisor_quiet_text_end(spisor_quiet_text *text) {
    if (text == NULL) {
        return 1;
    }
    if (text->is_out_of_memory || !make_room(text, text->length)) {
        spisor_memory_release(text->bytes);
        text->bytes = NULL;
        return 0;
    }
    text->bytes[text->length] = 0;
    return 1;
}
