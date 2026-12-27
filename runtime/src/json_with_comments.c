#include "json_with_comments.h"

#include <stdint.h>
#include <string.h>

#include "allocation.h"
#include "json_span.h"
#include "naula/json.h"
#include "spisor/javascript.h"

/** The last two characters of a text that are no blank and in no comment; a string counts as its closing quote. */
typedef struct last_tokens {
    size_t at;
    char last;
    char before;
} last_tokens;

static void blank(char *text, size_t start, size_t end) {
    memset(text + start, ' ', end - start);
}

static size_t past_string(const char *text, size_t length, size_t at) {
    size_t index = at + 1;
    while (index < length && text[index] != '"') {
        index += text[index] == '\\' ? 2 : 1;
    }
    return index < length ? index + 1 : length;
}

/** @implNote The value before it is asked for since blanking the comma of `[,]` would make JSON of what is none. */
static int is_trailing_comma(const last_tokens *tokens, char closing) {
    return (closing == '}' || closing == ']') && tokens->last == ',' && strchr("{[,:", tokens->before) == NULL;
}

static json_text_state fault_of_comment(const char *text, size_t length, size_t at) {
    char kind = at + 1 < length ? text[at + 1] : ' ';
    return kind == '*' ? JSON_TEXT_COMMENT_IS_OPEN : kind == '/' ? JSON_TEXT_COMMENT_IS_UNCLEAR : JSON_TEXT_MALFORMED;
}

/** Writes blanks over what strict JSON has not: the BOM, the comments and each comma behind a last member or element. */
static json_text_state make_strict(char *text, size_t length) {
    last_tokens tokens = {0, '{', '{'};
    size_t index = 0;
    if (length >= 3 && memcmp(text, "\xEF\xBB\xBF", 3) == 0) {
        blank(text, 0, 3);
    }
    while (index < length) {
        size_t past = json_span_skip_comment(text, length, index);
        if (past > index) {
            blank(text, index, past);
            index = past;
            continue;
        }
        char character = text[index];
        if (character == '/') {
            return fault_of_comment(text, length, index);
        }
        if (is_trailing_comma(&tokens, character)) {
            blank(text, tokens.at, tokens.at + 1);
        }
        if (character != '\0' && strchr(" \t\r\n", character) == NULL) {
            tokens = (last_tokens){index, character, tokens.last};
        }
        index = character == '"' ? past_string(text, length, index) : index + 1;
    }
    return JSON_TEXT_READ;
}

cJSON *json_read_with_comments(const char *text, size_t length, json_text_state *state) {
    size_t strict_length = 0;
    char *strict = (char *)spisor_decode_utf8_lossy((const uint8_t *)text, length, &strict_length);
    if (strict == NULL) {
        *state = JSON_TEXT_OUT_OF_MEMORY;
        return NULL;
    }
    cJSON *root = NULL;
    const char *reason = NULL;
    *state = make_strict(strict, strict_length);
    if (*state == JSON_TEXT_READ) {
        naula_status read =
            naula_json_parse_keeping_last_value((const uint8_t *)strict, strict_length, &root, &reason);
        *state = read == NAULA_OK              ? JSON_TEXT_READ
                 : read == NAULA_OUT_OF_MEMORY ? JSON_TEXT_OUT_OF_MEMORY
                                               : JSON_TEXT_MALFORMED;
    }
    spisor_memory_release(strict);
    return root;
}
