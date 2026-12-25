#ifndef RUNTIME_TEST_DECLARATION_FILE_H
#define RUNTIME_TEST_DECLARATION_FILE_H

#include <stdio.h>
#include <stdlib.h>

/** The whole of the file at `path`, freed by the caller; NULL with a `length` of 0 when it cannot be read. */
static inline char *read_test_file(const char *path, size_t *length) {
    FILE *file = fopen(path, "rb");
    char *text = NULL;
    long size = -1;
    *length = 0;
    if (file == NULL) {
        fprintf(stderr, "could not open %s\n", path);
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) == 0) {
        size = ftell(file);
    }
    if (size > 0 && fseek(file, 0, SEEK_SET) == 0) {
        text = malloc((size_t)size);
    }
    if (text != NULL && fread(text, 1, (size_t)size, file) == (size_t)size) {
        *length = (size_t)size;
    } else {
        free(text);
        text = NULL;
    }
    fclose(file);
    return text;
}

#endif
