#ifndef RUNTIME_SENDABLE_TEXT_H
#define RUNTIME_SENDABLE_TEXT_H

#include <string.h>

static inline int runtime_is_control_or_space(unsigned char character) {
    return character <= ' ' || character == 0x7f;
}

/**
 * Whether the UTF-8 at text begins with a character that is not seen but changes what is: U+0080 to U+009F, which some
 * terminals take for the start of a command, a line or paragraph separator, or a mark that turns the direction of text.
 */
static inline int runtime_begins_with_unseen(const char *text) {
    const unsigned char *at = (const unsigned char *)text;
    if (at[0] == 0xC2) {
        return at[1] >= 0x80 && at[1] <= 0x9F;
    }
    if (at[0] == 0xD8) {
        return at[1] == 0x9C;
    }
    if (at[0] != 0xE2) {
        return 0;
    }
    return (at[1] == 0x80 && (at[2] == 0x8E || at[2] == 0x8F || (at[2] >= 0xA8 && at[2] <= 0xAE))) ||
           (at[1] == 0x81 && at[2] >= 0xA6 && at[2] <= 0xA9);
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
            runtime_begins_with_unseen(text + index)) {
            return 0;
        }
    }
    return 1;
}

#endif
