#ifndef RUNTIME_JSON_SPAN_H
#define RUNTIME_JSON_SPAN_H

#include <stddef.h>

/** Bytes [start, end) of a JSON text. */
typedef struct json_span {
    size_t start;
    size_t end;
} json_span;

typedef struct json_member {
    json_span key;
    json_span value;
} json_member;

/** A walk over the members of one object, in the order the text holds them. */
typedef struct json_members {
    const char *text;
    size_t length;
    size_t cursor;
    size_t object_end;
    int count;
} json_members;

/**
 * @file
 * Where the tokens of a JSON text stand that may hold comments and a comma after the last member or element. It checks how
 * a text is put together, not what its numbers and words are, so a text is read first (json_with_comments.h).
 */

/**
 * Just past the comment that starts at at, a line comment ending before its line break; at itself when none starts there
 * or it is not closed.
 *
 * @implNote A carriage return alone ends a line comment for some readers and not for others, so a comment that holds one is
 * none, and the text is refused rather than read one way.
 */
size_t json_span_skip_comment(const char *text, size_t length, size_t at);

/** Where the next token starts at or after at: past JSON whitespace, a leading UTF-8 BOM, and comments. */
size_t json_span_skip_space(const char *text, size_t length, size_t at);

/** The span of the value starting at or after at, past whitespace; 0 when the text there is malformed. */
int json_span_value(const char *text, size_t length, size_t at, json_span *value);

/** Starts a walk over object, a span json_span_value answered that starts with '{'. */
void json_members_start(json_members *walk, const char *text, size_t length, json_span object);

/** 1 with the next member, 0 past the last one, -1 when the text is malformed. */
int json_members_next(json_members *walk, json_member *member);

#define JSON_SPAN_KEY_UNDECODABLE (-1)
#define JSON_SPAN_KEY_OUT_OF_MEMORY (-2)

/** Whether the key token at key, quotes included, decodes to name, or why it could not be decoded. */
int json_span_key_is(const char *text, json_span key, const char *name);

#endif
