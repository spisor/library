#include "pages/action_form.h"

#include <string.h>

#include "action_inputs.h"
#include "definition_support.h"
#include "json_members.h"
#include "json_service.h"
#include "runtime/ui.h"
#include "spisor/allocation.h"
#include "spisor/definition.h"

void runtime_pages_drop_secret_json(cJSON *tree) {
    runtime_overwrite_json_texts(tree);
    cJSON_Delete(tree);
}

const char *runtime_pages_action_label(const cJSON *action) {
    const char *label = runtime_json_nonempty_text(action, "label");
    return label == NULL ? action->string : label;
}

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static const char *picking_input(const runtime_pages_form *form) {
    return runtime_pages_form_entries(form) == NULL ? NULL : runtime_json_text(member(form->action, "ready"), "input");
}

const cJSON *runtime_pages_form_entries(const runtime_pages_form *form) {
    const cJSON *entries = member(member(form->action, "ready"), "entries");
    return cJSON_GetArraySize(entries) > 0 ? entries : NULL;
}

/** Whether the declared input is asked for before the first run: only an answer asks for an `asked` one. */
static int is_asked_first(const runtime_pages_form *form, const cJSON *input) {
    const char *picking = picking_input(form);
    return !cJSON_IsTrue(member(input, "asked")) || (picking != NULL && strcmp(picking, input->string) == 0);
}

static int start_first_fields(runtime_pages_form *form) {
    const cJSON *inputs = member(form->action, "inputs");
    const cJSON *input;
    form->fields = spisor_memory_allocate_zeroed((size_t)cJSON_GetArraySize(inputs) + 1, sizeof *form->fields);
    if (form->fields == NULL) {
        return 0;
    }
    cJSON_ArrayForEach(input, inputs) {
        if (is_asked_first(form, input) && !runtime_pages_field_start(&form->fields[form->field_count++], input)) {
            return 0;
        }
    }
    return 1;
}

/** @implNote A field of choices shows its first until the user picks another, so it holds that one from the start. */
static int hold_first_choices(runtime_pages_form *form) {
    for (size_t index = 0; index < form->field_count; index++) {
        runtime_pages_field *field = &form->fields[index];
        const char *first = cJSON_GetStringValue(cJSON_GetArrayItem(field->choices, 0));
        if (field->kind == RUNTIME_UI_FIELD_CHOICE && !field->is_optional && first != NULL &&
            !runtime_pages_field_hold(field, first)) {
            return 0;
        }
    }
    return 1;
}

int runtime_pages_form_start(runtime_pages_form *form, const cJSON *description, const cJSON *action) {
    memset(form, 0, sizeof *form);
    form->description = description;
    form->action = action;
    form->given = cJSON_CreateObject();
    return form->given != NULL && start_first_fields(form) && hold_first_choices(form);
}

static void free_fields(runtime_pages_form *form) {
    for (size_t index = 0; index < form->field_count; index++) {
        runtime_pages_field_free(&form->fields[index]);
    }
    spisor_memory_release(form->fields);
    form->fields = NULL;
    form->field_count = 0;
}

static void forget_question(runtime_pages_form *form) {
    cJSON_Delete(form->question);
    spisor_memory_release(form->marks);
    form->question = NULL;
    form->marks = NULL;
    form->say = NULL;
    form->url = NULL;
    form->asked = NULL;
    form->choices = NULL;
}

void runtime_pages_form_end(runtime_pages_form *form) {
    free_fields(form);
    forget_question(form);
    runtime_pages_drop_secret_json(form->given);
    form->given = NULL;
}

runtime_pages_field *runtime_pages_form_field(const runtime_pages_form *form, const char *key) {
    for (size_t index = 0; index < form->field_count; index++) {
        if (strcmp(form->fields[index].key, key) == 0) {
            return &form->fields[index];
        }
    }
    return NULL;
}

int runtime_pages_form_picks(const runtime_pages_form *form, const runtime_pages_field *field) {
    const char *picking = picking_input(form);
    return form->asked == NULL && picking != NULL && strcmp(field->key, picking) == 0;
}

const cJSON *runtime_pages_form_entry(const runtime_pages_form *form) {
    const char *picking = form->asked == NULL ? picking_input(form) : NULL;
    const runtime_pages_field *field = picking == NULL ? NULL : runtime_pages_form_field(form, picking);
    const cJSON *entry;
    if (field == NULL || field->text[0] == '\0') {
        return NULL;
    }
    cJSON_ArrayForEach(entry, runtime_pages_form_entries(form)) {
        const char *id = runtime_json_text(entry, "id");
        if (id != NULL && strcmp(id, field->text) == 0) {
            return entry;
        }
    }
    return NULL;
}

int runtime_pages_form_is_settled(const runtime_pages_form *form, const runtime_pages_field *field) {
    const cJSON *entry = runtime_pages_form_entry(form);
    const cJSON *unused;
    if (entry == NULL || runtime_pages_form_picks(form, field)) {
        return 0;
    }
    cJSON_ArrayForEach(unused, member(entry, "withoutInputs")) {
        if (cJSON_IsString(unused) && strcmp(unused->valuestring, field->key) == 0) {
            return 1;
        }
    }
    return member(member(entry, "input"), field->key) != NULL;
}

int runtime_pages_form_takes_several(const runtime_pages_form *form) {
    return form->choices != NULL && form->fields[0].kind == RUNTIME_UI_FIELD_LIST;
}

static int is_blank_text(const char *text) {
    return text[strspn(text, " \t")] == '\0';
}

/** Whether the field may stay empty: the last question's never may, unless a choice stands for it. */
static int may_stay_empty(const runtime_pages_form *form, const runtime_pages_field *field) {
    return form->asked == NULL && (field->is_optional || runtime_pages_form_picks(form, field));
}

/** Puts value in input in place of what stands there, taking it over; 0 when memory runs out. */
static int put(cJSON *input, const char *key, cJSON *value) {
    cJSON *before = cJSON_DetachItemFromObjectCaseSensitive(input, key);
    runtime_pages_drop_secret_json(before);
    return runtime_add_owned(input, key, value);
}

/** Adds the picked choices to the list typed beside them; 0 when memory runs out. */
static int add_picked(const runtime_pages_form *form, cJSON *list) {
    const cJSON *choice;
    int index = 0;
    cJSON_ArrayForEach(choice, form->choices) {
        cJSON *value = form->marks[index++] ? cJSON_Duplicate(member(choice, "value"), 1) : NULL;
        if (form->marks[index - 1] && (value == NULL || !cJSON_AddItemToArray(list, value))) {
            cJSON_Delete(value);
            return 0;
        }
    }
    return 1;
}

static cJSON *picked_one(const runtime_pages_form *form) {
    for (int index = 0; index < cJSON_GetArraySize(form->choices); index++) {
        if (form->marks[index]) {
            return cJSON_Duplicate(member(cJSON_GetArrayItem(form->choices, index), "value"), 1);
        }
    }
    return NULL;
}

static spisor_status value_given(const runtime_pages_form *form, const runtime_pages_field *field, cJSON **value,
                                 spisor_refusal *refusal) {
    if (form->choices != NULL && !runtime_pages_form_takes_several(form)) {
        *value = picked_one(form);
        return *value == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
    }
    spisor_status status = runtime_pages_value_of(field->kind, field->text, value, refusal);
    if (status == SPISOR_OK && form->choices != NULL && !add_picked(form, *value)) {
        runtime_pages_drop_secret_json(*value);
        *value = NULL;
        return SPISOR_OUT_OF_MEMORY;
    }
    return status;
}

static int is_missing(const runtime_pages_form *form, const runtime_pages_field *field) {
    for (int index = 0; index < cJSON_GetArraySize(form->choices); index++) {
        if (form->marks[index]) {
            return 0;
        }
    }
    return is_blank_text(field->text);
}

/** Adds what field holds to input, or has it say why it cannot; REFUSED for the latter. */
static spisor_status take_field(const runtime_pages_form *form, runtime_pages_field *field, cJSON *input) {
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    cJSON *value = NULL;
    spisor_status status = SPISOR_OK;
    if (runtime_pages_form_is_settled(form, field)) {
        return SPISOR_OK;
    }
    if (is_missing(form, field)) {
        if (may_stay_empty(form, field)) {
            return SPISOR_OK;
        }
        return runtime_pages_field_refuse(field, "this is still empty", NULL) ? SPISOR_REFUSED : SPISOR_OUT_OF_MEMORY;
    }
    status = value_given(form, field, &value, &refusal);
    if (status == SPISOR_OK && !put(input, field->key, value)) {
        status = SPISOR_OUT_OF_MEMORY;
    } else if (status == SPISOR_REFUSED && !runtime_pages_field_refuse(field, refusal.detail, refusal.fix)) {
        status = SPISOR_OUT_OF_MEMORY;
    }
    spisor_refusal_release(&refusal);
    return status;
}

spisor_status runtime_pages_form_input(runtime_pages_form *form, cJSON **input) {
    spisor_status answered = SPISOR_OK;
    *input = cJSON_Duplicate(form->given, 1);
    if (*input == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    for (size_t index = 0; answered != SPISOR_OUT_OF_MEMORY && index < form->field_count; index++) {
        spisor_status status = take_field(form, &form->fields[index], *input);
        answered = status == SPISOR_OK ? answered : status;
    }
    if (answered != SPISOR_OK) {
        runtime_pages_drop_secret_json(*input);
        *input = NULL;
    }
    return answered;
}

void runtime_pages_form_pick(runtime_pages_form *form, int index) {
    memset(form->marks, 0, (size_t)cJSON_GetArraySize(form->choices));
    form->marks[index] = 1;
}

const cJSON *runtime_pages_question_of(const cJSON *answered) {
    const cJSON *ask = member(answered, "ask");
    return cJSON_IsObject(ask) ? ask : NULL;
}

/** The marks `question` begins with, all of which belong to a choice that can be shown; NULL when memory runs out. */
static unsigned char *first_marks(const cJSON *choices) {
    unsigned char *marks = spisor_memory_allocate_zeroed((size_t)cJSON_GetArraySize(choices) + 1, 1);
    const cJSON *choice;
    size_t index = 0;
    if (marks == NULL) {
        return NULL;
    }
    cJSON_ArrayForEach(choice, choices) {
        marks[index++] = cJSON_IsTrue(member(choice, "marked")) ? 1 : 0;
    }
    return marks;
}

/** Keeps what the fields hold as given, but for `asked`, which is asked for anew; 0 when memory runs out. */
static int keep_given(runtime_pages_form *form, const char *asked) {
    for (size_t index = 0; index < form->field_count; index++) {
        spisor_status status = take_field(form, &form->fields[index], form->given);
        if (status == SPISOR_OUT_OF_MEMORY) {
            return 0;
        }
    }
    runtime_pages_drop_secret_json(cJSON_DetachItemFromObjectCaseSensitive(form->given, asked));
    return 1;
}

static int ask_for(runtime_pages_form *form, const cJSON *input, cJSON *question) {
    const cJSON *choices = member(question, "choices");
    runtime_pages_field *fields = spisor_memory_allocate_zeroed(1, sizeof *fields);
    unsigned char *marks = first_marks(choices);
    if (fields == NULL || marks == NULL || !runtime_pages_field_start(fields, input) || !keep_given(form, input->string)) {
        if (fields != NULL) {
            runtime_pages_field_free(fields);
        }
        spisor_memory_release(fields);
        spisor_memory_release(marks);
        cJSON_Delete(question);
        return 0;
    }
    free_fields(form);
    forget_question(form);
    form->fields = fields;
    form->field_count = 1;
    form->question = question;
    form->marks = marks;
    form->say = runtime_json_nonempty_text(question, "say");
    form->url = runtime_json_nonempty_text(question, "url");
    form->asked = input->string;
    form->choices = cJSON_GetArraySize(choices) > 0 ? choices : NULL;
    return hold_first_choices(form);
}

spisor_status runtime_pages_form_ask(runtime_pages_form *form, const cJSON *question) {
    const char *name = runtime_json_text(question, "input");
    const cJSON *input = name == NULL ? NULL : member(member(form->action, "inputs"), name);
    if (input == NULL) {
        return SPISOR_REFUSED;
    }
    cJSON *kept = cJSON_Duplicate(question, 1);
    return kept != NULL && ask_for(form, input, kept) ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
}
