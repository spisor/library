#ifndef RUNTIME_SETTING_VALUE_H
#define RUNTIME_SETTING_VALUE_H

#include "cJSON.h"
#include "spisor/setting_shape.h"
#include "spisor/status.h"

/** What a declaration's `shape` is to runtime. */
typedef enum runtime_declared_shape {
    RUNTIME_SHAPE_ABSENT,
    RUNTIME_SHAPE_NARROWS,
    RUNTIME_SHAPE_UNREADABLE,
    RUNTIME_SHAPE_ON_A_KIND_IT_CANNOT_NARROW
} runtime_declared_shape;

/**
 * The `shape` of a declaration whose type runtime knows, checked: absent; readable and narrowing its type; unreadable,
 * with fault naming where; or on a type it cannot narrow. A shape narrows `list` only as a list of text or of
 * non-empty text, `key-value` only as a record of either, and `structured` as any shape; no other type takes one.
 */
runtime_declared_shape runtime_check_declared_shape(const cJSON *declaration, spisor_shape_fault *fault);

/** Whether the declaration's type, absent for text, is one runtime knows. */
int runtime_setting_type_is_known(const cJSON *declaration);

/** Whether the declaration is a choice or multi-choice without a non-empty list of `choices`. */
int runtime_setting_lacks_choices(const cJSON *declaration);

/**
 * Whether value, NULL or null always, has the declaration's type's JSON shape, one of its choices where its type takes
 * them, and its `shape` when it declares one; 0 with fault naming the place inside value. A secret is checked as text.
 */
int runtime_setting_value_holds(const cJSON *declaration, const cJSON *value, spisor_shape_fault *fault);

/**
 * Whether value may be stored for the declaration, a member of a manifest's `settings` named by its key: null always,
 * else a value of its type's JSON shape and of its `shape` when it declares one. A secret declaration and a NULL value
 * are not checked here.
 *
 * @return OK; REFUSED naming `written`, the key the set writes, the declaration, its type, the place inside the value
 * and what was expected there and found.
 */
spisor_status runtime_check_setting_value(const char *written, const cJSON *declaration, const cJSON *value,
                                          spisor_refusal *refusal);

#endif
