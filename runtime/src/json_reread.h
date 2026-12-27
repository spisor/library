#ifndef RUNTIME_JSON_REREAD_H
#define RUNTIME_JSON_REREAD_H

#include "cJSON.h"
#include "json_edit.h"

/**
 * @file
 * What an edit made, read again before it is written: it has to say what the text said before and what was asked for, and
 * nothing else, so a mistake of an edit costs the change and never the file.
 */

typedef enum json_reread_answer { JSON_REREAD_AS_ASKED, JSON_REREAD_DIFFERENT, JSON_REREAD_OUT_OF_MEMORY } json_reread_answer;

/** Whether edited says what before does, with value at key (an array of strings) and an object for each one missing before it. */
json_reread_answer json_reread_set(const cJSON *before, const cJSON *key, const cJSON *value, const json_edit_text *edited);

/**
 * Whether edited says what before does without the member at key. An object left empty from key's depth created_from on may
 * be gone too or, for a comment in it, still be there.
 */
json_reread_answer json_reread_removal(const cJSON *before, const cJSON *key, int created_from,
                                       const json_edit_text *edited);

#endif
