#include "catalog_patterns.h"

#include <stddef.h>
#include <string.h>

#include "identity.h"
#include "import_name.h"
#include "ascii.h"

int runtime_catalog_is_item_name(const char *key) {
    return runtime_is_import_name_grammar(key);
}

int runtime_catalog_is_item_id(const char *key) {
    if (runtime_catalog_is_item_name(key)) {
        return 1;
    }
    runtime_identity_kind kind = runtime_identity_kind_of(key);
    return kind == RUNTIME_IDENTITY_OUT_OF_MEMORY ? -1 : kind != RUNTIME_IDENTITY_NOT_AN_ID;
}

static const char *after_digits(const char *at) {
    if (!spisor_is_ascii_digit(*at)) {
        return NULL;
    }
    while (spisor_is_ascii_digit(*at)) {
        at++;
    }
    return at;
}

static int is_identifier_character(char character) {
    return spisor_is_ascii_letter(character) || spisor_is_ascii_digit(character) || character == '.' ||
           character == '-';
}

/** A run of [0-9A-Za-z.-] that does not end in a dot, stopping before stop or the end. */
static const char *after_identifiers(const char *at, char stop) {
    const char *start = at;
    while (*at != 0 && *at != stop) {
        if (!is_identifier_character(*at)) {
            return NULL;
        }
        at++;
    }
    return at == start || at[-1] == '.' ? NULL : at;
}

int runtime_catalog_is_version(const char *key) {
    if (strstr(key, "..") != NULL) {
        return 0;
    }
    const char *at = key;
    for (int part = 0; part < 3; part++) {
        at = after_digits(at);
        if (at == NULL || (part < 2 && *at++ != '.')) {
            return 0;
        }
    }
    if (*at == '-') {
        at = after_identifiers(at + 1, '+');
        if (at == NULL) {
            return 0;
        }
    }
    if (*at == '+') {
        at = after_identifiers(at + 1, 0);
        if (at == NULL) {
            return 0;
        }
    }
    return *at == 0;
}

static int is_file_key_segment(const char *start, const char *end) {
    if (end == start || end[-1] == '.' || end[-1] == ' ') {
        return 0;
    }
    for (const char *at = start; at < end; at++) {
        if (*at == '\\' || *at == ':') {
            return 0;
        }
    }
    return 1;
}

int runtime_catalog_is_file_key(const char *key) {
    const char *start = key;
    for (;;) {
        const char *end = strchr(start, '/');
        if (end == NULL) {
            return is_file_key_segment(start, start + strlen(start));
        }
        if (!is_file_key_segment(start, end)) {
            return 0;
        }
        start = end + 1;
    }
}

int runtime_catalog_is_sha256(const char *text) {
    size_t length = 0;
    for (const char *at = text; *at != 0; at++, length++) {
        if (!(spisor_is_ascii_digit(*at) || (*at >= 'a' && *at <= 'f'))) {
            return 0;
        }
    }
    return length == 64;
}

int runtime_catalog_is_name(const char *text) {
    if (!(spisor_is_ascii_letter(text[0]) || spisor_is_ascii_digit(text[0]))) {
        return 0;
    }
    size_t length = 1;
    for (const char *at = text + 1; *at != 0; at++, length++) {
        if (!(spisor_is_ascii_letter(*at) || spisor_is_ascii_digit(*at) || *at == '.' || *at == '_' || *at == '-')) {
            return 0;
        }
    }
    return length <= 64;
}

int runtime_catalog_is_candidate(const char *text) {
    if ((text[0] == '~' && text[1] == '/') || text[0] == '/') {
        return 1;
    }
    return spisor_is_ascii_letter(text[0]) && text[1] == ':' && text[2] == '/';
}

static int is_lowercase_letter(char character) {
    return character >= 'a' && character <= 'z';
}

int runtime_catalog_is_language(const char *text) {
    if (text == NULL || !is_lowercase_letter(text[0]) || strcmp(text, "spisor") == 0) {
        return 0;
    }
    for (const char *at = text + 1; *at != 0; at++) {
        int word = is_lowercase_letter(*at) || spisor_is_ascii_digit(*at);
        int joins = *at == '-' && (is_lowercase_letter(at[1]) || spisor_is_ascii_digit(at[1]));
        if (!word && !joins) {
            return 0;
        }
    }
    return 1;
}
