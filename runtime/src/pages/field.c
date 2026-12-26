#include "pages/field.h"

#include <math.h>
#include <string.h>

#include "config_conversion.h"
#include "json_members.h"
#include "json_service.h"
#include "naula/json.h"
#include "runtime/ui.h"
#include "spisor/allocation.h"
#include "spisor/definition.h"
#include "spisor/json_write.h"
#include "text_builder.h"
#include "text_copy.h"

#define ON "on"
#define OFF "off"

static const char *label_of(const cJSON *declaration) {
    const char *label = runtime_json_nonempty_text(declaration, "label");
    return label == NULL ? declaration->string : label;
}

int runtime_pages_field_start(runtime_pages_field *field, const cJSON *declaration) {
    const char *type = runtime_json_text(declaration, "type");
    memset(field, 0, sizeof *field);
    field->key = declaration->string;
    field->label = label_of(declaration);
    field->help = runtime_json_nonempty_text(declaration, "help");
    field->choices = cJSON_GetObjectItemCaseSensitive(declaration, "choices");
    field->kind = type == NULL ? RUNTIME_UI_FIELD_TEXT : runtime_field_kind_named(type);
    field->is_optional = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(declaration, "optional"));
    field->is_advanced = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(declaration, "advanced"));
    field->text = spisor_copy_text("");
    return field->text != NULL;
}

static void drop_text(runtime_pages_field *field) {
    if (field->text != NULL) {
        spisor_overwrite(field->text, strlen(field->text));
        spisor_memory_release(field->text);
        field->text = NULL;
    }
}

void runtime_pages_field_free(runtime_pages_field *field) {
    drop_text(field);
    spisor_memory_release(field->problem);
    field->problem = NULL;
}

int runtime_pages_field_hold(runtime_pages_field *field, const char *text) {
    char *copy = spisor_copy_text(text);
    if (copy == NULL) {
        return 0;
    }
    drop_text(field);
    field->text = copy;
    spisor_memory_release(field->problem);
    field->problem = NULL;
    return 1;
}

int runtime_pages_field_refuse(runtime_pages_field *field, const char *problem, const char *fix) {
    const char *parts[] = {problem, "; ", fix};
    char *whole = spisor_joined_text(parts, fix == NULL ? 1 : 3);
    if (whole == NULL) {
        return 0;
    }
    spisor_memory_release(field->problem);
    field->problem = whole;
    return 1;
}

static int is_blank(char character) {
    return character == ' ' || character == '\t';
}

/** Whether text stands between commas as itself: not empty, without a comma, and with no blank at either end. */
static int stands_between_commas(const char *text) {
    size_t length = strlen(text);
    return length > 0 && strchr(text, ',') == NULL && !is_blank(text[0]) && !is_blank(text[length - 1]);
}

static int is_plain_list(const cJSON *list) {
    const cJSON *item;
    cJSON_ArrayForEach(item, list) {
        if (!cJSON_IsString(item) || !stands_between_commas(item->valuestring)) {
            return 0;
        }
    }
    return cJSON_IsArray(list) && (list->child == NULL || list->child->valuestring[0] != '[');
}

static int is_plain_record(const cJSON *record) {
    const cJSON *member;
    cJSON_ArrayForEach(member, record) {
        const char *value = cJSON_GetStringValue(member);
        if (value == NULL || (value[0] != '\0' && !stands_between_commas(value)) ||
            !stands_between_commas(member->string) || strchr(member->string, '=') != NULL ||
            is_blank(member->string[strlen(member->string) - 1])) {
            return 0;
        }
    }
    return cJSON_IsObject(record) && (record->child == NULL || record->child->string[0] != '{');
}

static char *with_commas(const cJSON *items) {
    spisor_text text;
    const cJSON *item;
    spisor_text_start(&text);
    cJSON_ArrayForEach(item, items) {
        spisor_text_add(&text, item == items->child ? "" : ", ");
        if (item->string != NULL) {
            spisor_text_add(&text, item->string);
            spisor_text_add(&text, "=");
        }
        spisor_text_add(&text, item->valuestring);
    }
    return spisor_text_finish(&text);
}

char *runtime_pages_text_of(uint32_t kind, const cJSON *value) {
    int is_list = kind == RUNTIME_UI_FIELD_LIST || kind == RUNTIME_UI_FIELD_MULTI_CHOICE;
    if (value == NULL || cJSON_IsNull(value)) {
        return spisor_copy_text("");
    }
    if (cJSON_IsBool(value) && kind == RUNTIME_UI_FIELD_TOGGLE) {
        return spisor_copy_text(cJSON_IsTrue(value) ? ON : OFF);
    }
    if (cJSON_IsString(value) && kind != RUNTIME_UI_FIELD_STRUCTURED) {
        return spisor_copy_text(value->valuestring);
    }
    if ((is_list && is_plain_list(value)) || (kind == RUNTIME_UI_FIELD_KEY_VALUE && is_plain_record(value))) {
        return with_commas(value);
    }
    return spisor_json_stringify(value);
}

static spisor_status refuse_text(const char *detail, const char *fix, spisor_refusal *refusal) {
    return spisor_refuse_as(refusal, SPISOR_REFUSED, detail, fix);
}

static spisor_status answer(cJSON *made, cJSON **value) {
    *value = made;
    return made == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
}

static spisor_status json_of(const char *text, cJSON **value, spisor_refusal *refusal) {
    const char *stopped = NULL;
    naula_status status = naula_json_parse_keeping_last_value((const uint8_t *)text, strlen(text), value, &stopped);
    if (status == NAULA_OUT_OF_MEMORY) {
        return SPISOR_OUT_OF_MEMORY;
    }
    return *value != NULL ? SPISOR_OK
                          : refuse_text("this is no JSON", "write it as JSON, with quotation marks around each text",
                                        refusal);
}

static spisor_status number_of(const char *text, cJSON **value, spisor_refusal *refusal) {
    cJSON *read = NULL;
    spisor_status status = json_of(text, &read, refusal);
    if (status == SPISOR_OUT_OF_MEMORY) {
        return status;
    }
    if (!cJSON_IsNumber(read) || !isfinite(read->valuedouble)) {
        cJSON_Delete(read);
        spisor_refusal_release(refusal);
        return refuse_text("this is not a number", "write it with digits, and with a point where it has a fraction",
                           refusal);
    }
    *value = read;
    return SPISOR_OK;
}

/** The next part of *rest before a comma, without the blanks around it, as a new text; NULL when memory runs out. */
static char *next_part(const char **rest) {
    const char *start = *rest;
    size_t length = strcspn(start, ",");
    *rest = start[length] == ',' ? start + length + 1 : start + length;
    while (length > 0 && is_blank(start[0])) {
        start++;
        length--;
    }
    while (length > 0 && is_blank(start[length - 1])) {
        length--;
    }
    return spisor_copy_bytes(start, length);
}

static spisor_status add_item(cJSON *list, char *part, spisor_refusal *refusal) {
    cJSON *item = cJSON_CreateString(part);
    (void)refusal;
    if (item == NULL || !cJSON_AddItemToArray(list, item)) {
        cJSON_Delete(item);
        return SPISOR_OUT_OF_MEMORY;
    }
    return SPISOR_OK;
}

static void cut_blanks_before(char *start, char *end) {
    while (end > start && is_blank(end[-1])) {
        end--;
    }
    *end = '\0';
}

static spisor_status add_member(cJSON *record, char *part, spisor_refusal *refusal) {
    char *equals = strchr(part, '=');
    char *value = equals == NULL ? NULL : equals + 1;
    if (equals == NULL || equals == part) {
        return refuse_text("one of these is not name=value", "write each as name=value, with commas between them", refusal);
    }
    cut_blanks_before(part, equals);
    while (is_blank(*value)) {
        value++;
    }
    cJSON_DeleteItemFromObjectCaseSensitive(record, part);
    return cJSON_AddStringToObject(record, part, value) == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
}

typedef spisor_status (*part_adder)(cJSON *into, char *part, spisor_refusal *refusal);

static spisor_status add_parts(cJSON *into, const char *text, part_adder add, spisor_refusal *refusal) {
    spisor_status status = into == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
    while (status == SPISOR_OK && *text != '\0') {
        char *part = next_part(&text);
        status = part == NULL ? SPISOR_OUT_OF_MEMORY : *part == '\0' ? SPISOR_OK : add(into, part, refusal);
        spisor_memory_release(part);
    }
    return status;
}

static spisor_status parts_of(cJSON *made, const char *text, part_adder add, cJSON **value, spisor_refusal *refusal) {
    spisor_status status = add_parts(made, text, add, refusal);
    if (status != SPISOR_OK) {
        cJSON_Delete(made);
        return status;
    }
    *value = made;
    return SPISOR_OK;
}

spisor_status runtime_pages_value_of(uint32_t kind, const char *text, cJSON **value, spisor_refusal *refusal) {
    const char *start = text + strspn(text, " \t");
    *value = NULL;
    switch (kind) {
    case RUNTIME_UI_FIELD_TOGGLE:
        return answer(cJSON_CreateBool(strcmp(text, ON) == 0), value);
    case RUNTIME_UI_FIELD_NUMBER:
        return *start == '\0' ? answer(cJSON_CreateNull(), value) : number_of(start, value, refusal);
    case RUNTIME_UI_FIELD_CHOICE:
        return answer(*text == '\0' ? cJSON_CreateNull() : cJSON_CreateString(text), value);
    case RUNTIME_UI_FIELD_STRUCTURED:
        return *start == '\0' ? answer(cJSON_CreateNull(), value) : json_of(start, value, refusal);
    case RUNTIME_UI_FIELD_LIST:
    case RUNTIME_UI_FIELD_MULTI_CHOICE:
        return *start == '[' ? json_of(start, value, refusal)
                             : parts_of(cJSON_CreateArray(), text, add_item, value, refusal);
    case RUNTIME_UI_FIELD_KEY_VALUE:
        return *start == '{' ? json_of(start, value, refusal)
                             : parts_of(cJSON_CreateObject(), text, add_member, value, refusal);
    default:
        return answer(cJSON_CreateString(text), value);
    }
}
