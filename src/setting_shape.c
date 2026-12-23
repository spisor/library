#include "spisor/setting_shape.h"

#include <stdio.h>
#include <string.h>

#define SHAPE_COUNT 5
#define A_SHAPE "a shape: text, non-empty-text, number, toggle, on, or a record of any, list, record or fields"

static const char *const SHAPE_NAMES[SHAPE_COUNT] = {"text", "non-empty-text", "number", "toggle", "on"};
static const char *const SHAPE_EXPECTED[SHAPE_COUNT] = {"text", "non-empty text", "a number", "a toggle",
                                                          "a toggle that is on"};

typedef struct shape_walk {
    spisor_shape_fault *fault;
    size_t length;
} shape_walk;

static size_t append_path(shape_walk *walk, const char *format, const char *name, int index) {
    size_t before = walk->length;
    size_t room = walk->fault->path_bytes - before;
    int written = name != NULL ? snprintf(walk->fault->path + before, room, format, name)
                               : snprintf(walk->fault->path + before, room, format, index);
    if (written < 0) {
        walk->fault->path[before] = '\0';
    } else {
        walk->length = (size_t)written >= room ? walk->fault->path_bytes - 1 : before + (size_t)written;
    }
    return before;
}

static size_t enter_member(shape_walk *walk, const char *name) {
    return append_path(walk, walk->length == 0 ? "%s" : ".%s", name, 0);
}

static size_t enter_index(shape_walk *walk, int index) {
    return append_path(walk, "[%d]", NULL, index);
}

static void leave(shape_walk *walk, size_t before) {
    walk->length = before;
    walk->fault->path[before] = '\0';
}

static int fail(shape_walk *walk, const char *expected, const char *found) {
    walk->fault->expected = expected;
    walk->fault->found = found;
    return 0;
}

static shape_walk start_walk(spisor_shape_fault *fault) {
    shape_walk walk = {fault, 0};
    fault->path[0] = '\0';
    fault->expected = NULL;
    fault->found = NULL;
    return walk;
}

const char *spisor_shape_found(const cJSON *value) {
    if (value == NULL) {
        return "nothing";
    }
    if (cJSON_IsNull(value)) {
        return "null";
    }
    if (cJSON_IsBool(value)) {
        return "a toggle";
    }
    if (cJSON_IsNumber(value)) {
        return "a number";
    }
    if (cJSON_IsString(value)) {
        return value->valuestring[0] == '\0' ? "empty text" : "text";
    }
    return cJSON_IsArray(value) ? "a list" : cJSON_IsObject(value) ? "a record" : "an unknown value";
}

/** The index of the shape name, or -1 when shape names none. */
static int named_shape(const cJSON *shape) {
    for (int index = 0; cJSON_IsString(shape) && index < SHAPE_COUNT; index++) {
        if (strcmp(shape->valuestring, SHAPE_NAMES[index]) == 0) {
            return index;
        }
    }
    return -1;
}

/** The member a one-member record holds under name, NULL when shape is no record of that one member. */
static const cJSON *only_member(const cJSON *shape, const char *name) {
    return cJSON_IsObject(shape) && cJSON_GetArraySize(shape) == 1 ? cJSON_GetObjectItemCaseSensitive(shape, name)
                                                                  : NULL;
}

/** The `fields` of a fields shape, NULL when shape has none or a member that is neither `fields` nor `required`. */
static const cJSON *fields_of(const cJSON *shape) {
    const cJSON *fields = cJSON_GetObjectItemCaseSensitive(shape, "fields");
    int members = cJSON_GetObjectItemCaseSensitive(shape, "required") != NULL ? 2 : 1;
    return fields != NULL && cJSON_GetArraySize(shape) == members ? fields : NULL;
}

static int names_field(const cJSON *required, const char *name) {
    const cJSON *entry;
    cJSON_ArrayForEach(entry, required) {
        if (cJSON_IsString(entry) && strcmp(entry->valuestring, name) == 0) {
            return 1;
        }
    }
    return 0;
}

static int is_readable(const cJSON *shape, shape_walk *walk);

static int is_readable_inside(const cJSON *inner, const char *member, shape_walk *walk) {
    size_t before = enter_member(walk, member);
    int readable = is_readable(inner, walk);
    if (readable) {
        leave(walk, before);
    }
    return readable;
}

static int are_readable_required(const cJSON *required, const cJSON *fields, shape_walk *walk) {
    const cJSON *entry;
    int index = 0;
    if (required == NULL) {
        return 1;
    }
    if (!cJSON_IsArray(required)) {
        enter_member(walk, "required");
        return fail(walk, "a list of the names fields declares", spisor_shape_found(required));
    }
    cJSON_ArrayForEach(entry, required) {
        if (!cJSON_IsString(entry) || cJSON_GetObjectItemCaseSensitive(fields, entry->valuestring) == NULL) {
            enter_member(walk, "required");
            enter_index(walk, index);
            return fail(walk, "the name of a field fields declares",
                        cJSON_IsString(entry) ? "a name fields does not declare" : spisor_shape_found(entry));
        }
        index++;
    }
    return 1;
}

static int are_readable_fields(const cJSON *shape, const cJSON *fields, shape_walk *walk) {
    const cJSON *field;
    size_t before;
    if (!cJSON_IsObject(fields)) {
        enter_member(walk, "fields");
        return fail(walk, "a record of each field's name to its shape", spisor_shape_found(fields));
    }
    before = enter_member(walk, "fields");
    cJSON_ArrayForEach(field, fields) {
        if (!is_readable_inside(field, field->string, walk)) {
            return 0;
        }
    }
    leave(walk, before);
    return are_readable_required(cJSON_GetObjectItemCaseSensitive(shape, "required"), fields, walk);
}

static int are_readable_choices(const cJSON *choices, shape_walk *walk) {
    size_t before = enter_member(walk, "any");
    const cJSON *choice;
    int index = 0;
    if (!cJSON_IsArray(choices) || choices->child == NULL) {
        return fail(walk, "a list of shapes", cJSON_IsArray(choices) ? "an empty list" : spisor_shape_found(choices));
    }
    cJSON_ArrayForEach(choice, choices) {
        size_t inside = enter_index(walk, index++);
        if (!is_readable(choice, walk)) {
            return 0;
        }
        leave(walk, inside);
    }
    leave(walk, before);
    return 1;
}

static int is_readable(const cJSON *shape, shape_walk *walk) {
    const cJSON *inner;
    if (named_shape(shape) >= 0) {
        return 1;
    }
    if ((inner = only_member(shape, "any")) != NULL) {
        return are_readable_choices(inner, walk);
    }
    if ((inner = only_member(shape, "list")) != NULL) {
        return is_readable_inside(inner, "list", walk);
    }
    if ((inner = only_member(shape, "record")) != NULL) {
        return is_readable_inside(inner, "record", walk);
    }
    if ((inner = fields_of(shape)) != NULL) {
        return are_readable_fields(shape, inner, walk);
    }
    return fail(walk, A_SHAPE, cJSON_IsString(shape) ? "a name that is no shape" : spisor_shape_found(shape));
}

int spisor_shape_is_readable(const cJSON *shape, spisor_shape_fault *fault) {
    shape_walk walk = start_walk(fault);
    return is_readable(shape, &walk);
}

/** The last shape an `any` lists, NULL when shape is none. */
static const cJSON *last_choice(const cJSON *shape) {
    const cJSON *choices = only_member(shape, "any");
    return cJSON_GetArrayItem(choices, cJSON_GetArraySize(choices) - 1);
}

/** What a value of shape is, as a fault's `expected` names it. */
static const char *expected_of(const cJSON *shape) {
    while (last_choice(shape) != NULL) {
        shape = last_choice(shape);
    }
    int named = named_shape(shape);
    if (named >= 0) {
        return SHAPE_EXPECTED[named];
    }
    return only_member(shape, "list") != NULL ? "a list" : "a record";
}

static int holds_named(int named, const cJSON *value, shape_walk *walk) {
    int held = named == 0   ? cJSON_IsString(value)
               : named == 1 ? cJSON_IsString(value) && value->valuestring[0] != '\0'
               : named == 2 ? cJSON_IsNumber(value)
               : named == 3 ? cJSON_IsBool(value)
                            : cJSON_IsTrue(value);
    return held || fail(walk, SHAPE_EXPECTED[named], spisor_shape_found(value));
}

static int holds(const cJSON *shape, const cJSON *value, shape_walk *walk);

static int holds_inside(const cJSON *shape, const cJSON *value, size_t before, shape_walk *walk) {
    int held = holds(shape, value, walk);
    if (held) {
        leave(walk, before);
    }
    return held;
}

static int holds_any(const cJSON *choices, const cJSON *value, shape_walk *walk) {
    size_t before = walk->length;
    const cJSON *choice;
    cJSON_ArrayForEach(choice, choices) {
        leave(walk, before);
        if (holds(choice, value, walk)) {
            return 1;
        }
    }
    return 0;
}

static int holds_list(const cJSON *element, const cJSON *value, shape_walk *walk) {
    const cJSON *item;
    int index = 0;
    if (!cJSON_IsArray(value)) {
        return fail(walk, "a list", spisor_shape_found(value));
    }
    cJSON_ArrayForEach(item, value) {
        if (!holds_inside(element, item, enter_index(walk, index++), walk)) {
            return 0;
        }
    }
    return 1;
}

static int holds_record(const cJSON *member_shape, const cJSON *value, shape_walk *walk) {
    const cJSON *member;
    if (!cJSON_IsObject(value)) {
        return fail(walk, "a record", spisor_shape_found(value));
    }
    cJSON_ArrayForEach(member, value) {
        if (!holds_inside(member_shape, member, enter_member(walk, member->string), walk)) {
            return 0;
        }
    }
    return 1;
}

static int holds_fields(const cJSON *shape, const cJSON *fields, const cJSON *value, shape_walk *walk) {
    const cJSON *required = cJSON_GetObjectItemCaseSensitive(shape, "required");
    const cJSON *field;
    if (!cJSON_IsObject(value)) {
        return fail(walk, "a record", spisor_shape_found(value));
    }
    cJSON_ArrayForEach(field, fields) {
        const cJSON *member = cJSON_GetObjectItemCaseSensitive(value, field->string);
        size_t before = enter_member(walk, field->string);
        if (member == NULL && names_field(required, field->string)) {
            return fail(walk, expected_of(field), "nothing");
        }
        if (member != NULL && !holds_inside(field, member, before, walk)) {
            return 0;
        }
        leave(walk, before);
    }
    return 1;
}

static int holds(const cJSON *shape, const cJSON *value, shape_walk *walk) {
    int named = named_shape(shape);
    const cJSON *inner;
    if (named >= 0) {
        return holds_named(named, value, walk);
    }
    if ((inner = only_member(shape, "any")) != NULL && inner->child != NULL) {
        return holds_any(inner, value, walk);
    }
    if ((inner = only_member(shape, "list")) != NULL) {
        return holds_list(inner, value, walk);
    }
    if ((inner = only_member(shape, "record")) != NULL) {
        return holds_record(inner, value, walk);
    }
    if ((inner = fields_of(shape)) != NULL && cJSON_IsObject(inner)) {
        return holds_fields(shape, inner, value, walk);
    }
    return fail(walk, "a readable shape", spisor_shape_found(value));
}

int spisor_shape_holds(const cJSON *shape, const cJSON *value, spisor_shape_fault *fault) {
    shape_walk walk = start_walk(fault);
    return holds(shape, value, &walk);
}
