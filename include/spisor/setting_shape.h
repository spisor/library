#ifndef SPISOR_SETTING_SHAPE_H
#define SPISOR_SETTING_SHAPE_H

#include <stddef.h>

#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file
 * The shape a setting may declare for its value, a closed vocabulary that grows only by appending:
 * `"text"`, `"non-empty-text"`, `"number"` and `"toggle"` are one JSON value of that kind and `"on"` a toggle that is
 * true; `{"any": [S]}` is a value that has one of the shapes listed, at least one; `{"list": S}` is a list whose
 * every element has S; `{"record": S}` is a record of any keys whose every value has S; and
 * `{"fields": {name: S}, "required": [name]}` is a record whose named members have their shapes and whose required
 * names are present, `required` optional and naming only declared fields, other members allowed and not read. Nothing
 * else is a shape.
 */

/**
 * Where a value or a shape departs from what is read. `path` is the caller's buffer of `path_bytes`, at least 1, filled
 * with the place inside it, such as `prime[0].model`, empty for the whole and cut short when it does not fit;
 * `expected` is what was expected there and `found` what stood there, each static text. A value none of the shapes of an
 * `any` fits departs where it does from the last of them, so the usual one is listed last.
 */
typedef struct spisor_shape_fault {
    char *path;
    size_t path_bytes;
    const char *expected;
    const char *found;
} spisor_shape_fault;

/** Whether shape is a shape; 0 with fault naming the first place inside it that is none. */
int spisor_shape_is_readable(const cJSON *shape, spisor_shape_fault *fault);

/** Whether value has shape; 0 with fault naming the first place inside value that does not. No unreadable shape holds. */
int spisor_shape_holds(const cJSON *shape, const cJSON *value, spisor_shape_fault *fault);

/** What value is, as a fault's `found` names it: `nothing` for NULL, `null`, `a toggle`, `a number`, and so on. */
const char *spisor_shape_found(const cJSON *value);

#ifdef __cplusplus
}
#endif

#endif
