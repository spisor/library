#ifndef SPISOR_UNSEEN_TEXT_H
#define SPISOR_UNSEEN_TEXT_H

/**
 * Whether the UTF-8 at text begins with a character that is not seen but changes what is: U+0080 to U+009F, which some
 * terminals take for the start of a command, a line or paragraph separator, or a mark that turns the direction of text.
 */
static inline int spisor_begins_with_unseen(const char *text) {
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

#endif
