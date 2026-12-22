#include "text_append.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "allocation.h"

int runtime_append_text(char **text, const char *format, ...) {
    size_t length = *text == NULL ? 0 : strlen(*text);
    va_list arguments;
    va_start(arguments, format);
    int added = vsnprintf(NULL, 0, format, arguments);
    va_end(arguments);
    char *longer = added < 0 ? NULL : spisor_memory_allocate(length + (size_t)added + 1);
    if (longer == NULL) {
        return 0;
    }
    if (length > 0) {
        memcpy(longer, *text, length);
    }
    va_start(arguments, format);
    vsnprintf(longer + length, (size_t)added + 1, format, arguments);
    va_end(arguments);
    spisor_memory_release(*text);
    *text = longer;
    return 1;
}
