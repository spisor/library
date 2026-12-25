#include "cli/text_width.h"

typedef struct character_range {
    unsigned long first;
    unsigned long last;
} character_range;

/** The blocks of characters that stand over or join another. */
static const character_range WITHOUT_WIDTH[] = {
    {0x0300, 0x036F}, {0x0483, 0x0489}, {0x0591, 0x05BD}, {0x0610, 0x061A}, {0x064B, 0x065F}, {0x0900, 0x0902},
    {0x0E34, 0x0E3A}, {0x0E47, 0x0E4E}, {0x1AB0, 0x1AFF}, {0x1DC0, 0x1DFF}, {0x200B, 0x200D}, {0x20D0, 0x20FF},
    {0xFE00, 0xFE0F}, {0xFE20, 0xFE2F}, {0xE0100, 0xE01EF},
};

/** The blocks a terminal draws two columns wide: East Asian scripts and the pictures. */
static const character_range WIDE[] = {
    {0x1100, 0x115F},   {0x2E80, 0x303E},   {0x3041, 0x33FF},   {0x3400, 0x4DBF},   {0x4E00, 0x9FFF},
    {0xA000, 0xA4CF},   {0xA960, 0xA97F},   {0xAC00, 0xD7A3},   {0xF900, 0xFAFF},   {0xFE30, 0xFE6F},
    {0xFF00, 0xFF60},   {0xFFE0, 0xFFE6},   {0x1F300, 0x1F64F}, {0x1F680, 0x1F6FF}, {0x1F900, 0x1F9FF},
    {0x1FA70, 0x1FAFF}, {0x20000, 0x3FFFD},
};

static int is_in(const character_range *ranges, size_t count, unsigned long character) {
    for (size_t index = 0; index < count; index++) {
        if (character >= ranges[index].first && character <= ranges[index].last) {
            return 1;
        }
    }
    return 0;
}

/** The character text begins with and its bytes in *length; a byte that begins none stands for itself. */
static unsigned long character_at(const char *text, size_t *length) {
    const unsigned char *bytes = (const unsigned char *)text;
    size_t size = bytes[0] >= 0xF0 ? 4 : bytes[0] >= 0xE0 ? 3 : bytes[0] >= 0xC0 ? 2 : 1;
    unsigned long character = size == 1 ? bytes[0] : bytes[0] & (0xFFu >> (size + 1));
    for (size_t index = 1; index < size; index++) {
        if ((bytes[index] & 0xC0) != 0x80) {
            *length = 1;
            return bytes[0];
        }
        character = character << 6 | (bytes[index] & 0x3Fu);
    }
    *length = size;
    return character;
}

static size_t width_of(unsigned long character) {
    return is_in(WITHOUT_WIDTH, sizeof WITHOUT_WIDTH / sizeof *WITHOUT_WIDTH, character) ? 0
           : is_in(WIDE, sizeof WIDE / sizeof *WIDE, character)                          ? 2
                                                                                         : 1;
}

size_t cli_text_width(const char *text, size_t length) {
    size_t width = 0;
    size_t size = 0;
    for (size_t at = 0; at < length; at += size) {
        width += width_of(character_at(text + at, &size));
    }
    return width;
}

size_t cli_fitting_length(const char *text, size_t width) {
    size_t length = 0;
    size_t used = 0;
    while (text[length] != 0) {
        size_t size = 0;
        size_t more = width_of(character_at(text + length, &size));
        if (used + more > width) {
            break;
        }
        used += more;
        length += size;
    }
    return length;
}
