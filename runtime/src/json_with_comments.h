#ifndef RUNTIME_JSON_WITH_COMMENTS_H
#define RUNTIME_JSON_WITH_COMMENTS_H

#include <stddef.h>

#include "cJSON.h"

/** Why a text was not read. */
typedef enum json_text_state {
    JSON_TEXT_READ,
    JSON_TEXT_MALFORMED,
    JSON_TEXT_COMMENT_IS_OPEN,
    /** A line comment holds a carriage return alone, which ends the comment for some readers and not for others. */
    JSON_TEXT_COMMENT_IS_UNCLEAR,
    JSON_TEXT_OUT_OF_MEMORY
} json_text_state;

/**
 * What text holds, for cJSON_Delete, NULL unless READ. It is JSON that may have line and block comments between its tokens, a
 * comma behind the last member or element, and a UTF-8 BOM; bytes that are not UTF-8 are read as U+FFFD. json_edit.h
 * changes what this reads.
 */
cJSON *json_read_with_comments(const char *text, size_t length, json_text_state *state);

#endif
