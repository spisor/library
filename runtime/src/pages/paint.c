#include "pages/paint.h"

#include <string.h>

#include "runtime/ui.h"
#include "spisor/allocation.h"
#include "text_builder.h"

#define NO_ID "no"
#define YES_ID "yes"
#define ARE_YOU_SURE "Are you sure?"
#define NOT_SET_LABEL "not set"
#define OPTIONAL_ENDING " (may stay empty)"

void runtime_pages_paint_row(const terminal_writer *writer, const runtime_pages_row *row) {
    terminal_cell cell = {row->cell, row->role};
    terminal_key key = {RUNTIME_PAGES_ENTER, row->enter};
    terminal_row painted = SPISOR_INIT(terminal_row);
    painted.id = row->id;
    painted.label = row->label;
    painted.cells = row->cell == NULL ? NULL : &cell;
    painted.cell_count = row->cell == NULL ? 0 : 1;
    painted.about = row->about;
    painted.keys = row->id == NULL ? NULL : &key;
    painted.key_count = row->id == NULL ? 0 : 1;
    writer->row(writer->context, &painted);
}

void runtime_pages_paint_choice(const terminal_writer *writer, const char *id, const char *label, const char *enter) {
    runtime_pages_row row = {id, label, NULL, TERMINAL_ROLE_TEXT, NULL, enter};
    runtime_pages_paint_row(writer, &row);
}

const runtime_pages_note *runtime_pages_note_at(const runtime_pages_question *question, size_t index) {
    return (const runtime_pages_note *)(const void *)((const char *)question->notes + index * question->notes->size);
}

void runtime_pages_paint_question(const terminal_writer *writer, const runtime_pages_question *question) {
    writer->title(writer->context, question->title == NULL ? ARE_YOU_SURE : question->title, "");
    writer->text(writer->context, question->question, question->role);
    for (size_t index = 0; index < question->note_count; index++) {
        const runtime_pages_note *note = runtime_pages_note_at(question, index);
        writer->text(writer->context, note->text, note->role);
    }
}

int runtime_pages_paint_answers(const terminal_writer *writer, const char *no, const char *yes) {
    const char *no_parts[] = {"No, ", no};
    const char *yes_parts[] = {"Yes, ", yes};
    char *no_label = spisor_joined_text(no_parts, 2);
    char *yes_label = spisor_joined_text(yes_parts, 2);
    int is_made = no_label != NULL && yes_label != NULL;
    if (is_made) {
        writer->heading(writer->context, "");
        runtime_pages_paint_choice(writer, NO_ID, no_label, no);
        runtime_pages_paint_choice(writer, YES_ID, yes_label, yes);
    }
    spisor_memory_release(yes_label);
    spisor_memory_release(no_label);
    return is_made;
}

runtime_pages_answer runtime_pages_answer_of(const char *row) {
    if (strcmp(row, YES_ID) == 0) {
        return RUNTIME_PAGES_ANSWER_YES;
    }
    return strcmp(row, NO_ID) == 0 ? RUNTIME_PAGES_ANSWER_NO : RUNTIME_PAGES_ANSWER_NONE;
}

void runtime_pages_paint_text(const terminal_writer *writer, const char *text, uint32_t role) {
    if (text != NULL) {
        writer->text(writer->context, text, role);
    }
}

void runtime_pages_paint_column(const terminal_writer *writer, const char *label, uint32_t rank) {
    terminal_column column = SPISOR_INIT(terminal_column);
    column.label = label;
    column.rank = rank;
    writer->column(writer->context, &column);
}

char *runtime_pages_id(const char *kind, const char *key) {
    const char *parts[] = {kind, key};
    return spisor_joined_text(parts, 2);
}

const char *runtime_pages_id_after(const char *id, const char *kind) {
    size_t length = strlen(kind);
    return strncmp(id, kind, length) == 0 ? id + length : NULL;
}

static uint32_t kind_of(uint32_t kind) {
    switch (kind) {
    case RUNTIME_UI_FIELD_SECRET:
        return TERMINAL_KIND_SECRET;
    case RUNTIME_UI_FIELD_NUMBER:
        return TERMINAL_KIND_NUMBER;
    case RUNTIME_UI_FIELD_TOGGLE:
        return TERMINAL_KIND_SWITCH;
    case RUNTIME_UI_FIELD_CHOICE:
        return TERMINAL_KIND_CHOICE;
    default:
        return TERMINAL_KIND_TEXT;
    }
}

static int is_offered(const cJSON *choices, const char *value) {
    const cJSON *choice;
    cJSON_ArrayForEach(choice, choices) {
        if (strcmp(choice->valuestring, value) == 0) {
            return 1;
        }
    }
    return 0;
}

/**
 * The choices of a manifest, before them the one for nothing and what the field holds when they do not have it, so that
 * the field shows what is stored; NULL when memory runs out.
 */
static terminal_choice *choices_of(const runtime_pages_field *field, size_t *count) {
    terminal_choice *made = spisor_memory_allocate_zeroed((size_t)cJSON_GetArraySize(field->choices) + 2, sizeof *made);
    const cJSON *choice;
    *count = 0;
    if (made == NULL) {
        return NULL;
    }
    made[(*count)++] = (terminal_choice){"", NOT_SET_LABEL};
    if (field->text[0] != '\0' && !is_offered(field->choices, field->text)) {
        made[(*count)++] = (terminal_choice){field->text, field->text};
    }
    cJSON_ArrayForEach(choice, field->choices) {
        made[(*count)++] = (terminal_choice){choice->valuestring, choice->valuestring};
    }
    return made;
}

static void paint(const terminal_writer *writer, const char *id, const char *label, const runtime_pages_field *field,
                  const terminal_choice *choices, size_t count, const char *help) {
    terminal_field painted = SPISOR_INIT(terminal_field);
    int is_secret = field->kind == RUNTIME_UI_FIELD_SECRET;
    painted.id = id;
    painted.label = label;
    painted.kind = choices != NULL ? (uint32_t)TERMINAL_KIND_CHOICE : kind_of(field->kind);
    painted.value = is_secret ? NULL : field->text;
    painted.is_held = is_secret && (field->text[0] != '\0' || field->secret == RUNTIME_PAGES_SECRET_STORED);
    painted.choices = choices;
    painted.choice_count = count;
    painted.help = help;
    painted.problem = field->problem;
    writer->field(writer->context, &painted);
}

int runtime_pages_paint_field(const terminal_writer *writer, const char *kind, const runtime_pages_field *field,
                              const terminal_choice *choices, size_t choice_count, const char *help) {
    int takes_own = choices == NULL && field->kind == RUNTIME_UI_FIELD_CHOICE;
    const char *label_parts[] = {field->label, OPTIONAL_ENDING};
    terminal_choice *own = takes_own ? choices_of(field, &choice_count) : NULL;
    char *id = runtime_pages_id(kind, field->key);
    char *label = spisor_joined_text(label_parts, field->is_optional ? 2 : 1);
    int is_made = id != NULL && label != NULL && (!takes_own || own != NULL);
    if (is_made) {
        paint(writer, id, label, field, takes_own ? own : choices, choice_count, help == NULL ? field->help : help);
    }
    spisor_memory_release(label);
    spisor_memory_release(id);
    spisor_memory_release(own);
    return is_made;
}
