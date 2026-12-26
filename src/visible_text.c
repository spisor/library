#include "visible_text.h"

#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "unseen_text.h"

char *spisor_visible_text(const char *text) {
    size_t length = strlen(text);
    char *escaped = spisor_memory_allocate(length * 6 + 1);
    size_t used = 0;
    for (size_t index = 0; escaped != NULL && index < length; index++) {
        unsigned char byte = (unsigned char)text[index];
        if (spisor_begins_with_unseen(text + index)) {
            int is_long = byte == 0xE2;
            unsigned second = (unsigned char)text[index + 1] & 0x3Fu;
            unsigned point = is_long ? 0x2000u | second << 6 | ((unsigned char)text[index + 2] & 0x3Fu)
                                     : (byte & 0x1Fu) << 6 | second;
            used += (size_t)snprintf(escaped + used, 7, "\\u%04x", point);
            index += is_long ? 2 : 1;
        } else if (byte < 0x20 || byte == 0x7F) {
            used += (size_t)snprintf(escaped + used, 5, "\\x%02x", (unsigned)byte);
        } else {
            escaped[used++] = (char)byte;
        }
    }
    if (escaped != NULL) {
        escaped[used] = 0;
    }
    return escaped;
}
