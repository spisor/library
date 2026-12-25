#ifndef RUNTIME_SENDABLE_TEXT_H
#define RUNTIME_SENDABLE_TEXT_H

#include <string.h>

#include "unseen_text.h"

static inline int runtime_is_control_or_space(unsigned char character) {
    return character <= ' ' || character == 0x7f;
}

/**
 * Whether text can be handed to an application whole in a variable or a header: not empty, no control or
 * unseen character anywhere and no space at either end.
 *
 * @implNote The proxy matches its placeholder exactly, so a value a header would trim, or one carrying a line break that
 * would start a header of its own, must never be handed out.
 */
static inline int runtime_is_sendable_text(const char *text) {
    size_t length = strlen(text);
    if (length == 0 || runtime_is_control_or_space((unsigned char)text[0]) ||
        runtime_is_control_or_space((unsigned char)text[length - 1])) {
        return 0;
    }
    for (size_t index = 0; index < length; index++) {
        if ((unsigned char)text[index] < ' ' || (unsigned char)text[index] == 0x7f ||
            spisor_begins_with_unseen(text + index)) {
            return 0;
        }
    }
    return 1;
}

#endif
