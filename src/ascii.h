#ifndef SPISOR_ASCII_H
#define SPISOR_ASCII_H

#include <string.h>

/**
 * @file
 * ASCII character classes, by byte value alone: unlike ctype.h they never read the locale, so a byte above 0x7F is
 * never a digit or a letter.
 */

static inline int spisor_is_ascii_digit(char character) {
    return character >= '0' && character <= '9';
}

static inline int spisor_is_ascii_letter(char character) {
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z');
}

/** The value of a hexadecimal digit of either case; -1 for any other character. */
static inline int spisor_hex_value(char character) {
    if (spisor_is_ascii_digit(character)) {
        return character - '0';
    }
    if (character >= 'a' && character <= 'f') {
        return character - 'a' + 10;
    }
    if (character >= 'A' && character <= 'F') {
        return character - 'A' + 10;
    }
    return -1;
}

/** Whether text holds nothing but spaces, tabs and line ends. */
static inline int spisor_is_blank(const char *text) {
    return text[strspn(text, " \t\r\n")] == 0;
}

#endif
