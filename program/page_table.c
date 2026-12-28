#include "program/page_table.h"

#include <string.h>

static const spisor_program_page_part *part_of(const spisor_program_page_table *table, const char *page) {
    for (size_t index = 0; index < table->count; index++) {
        const spisor_program_page_part *part = &table->parts[index];
        if (strncmp(page, part->prefix, strlen(part->prefix)) == 0) {
            return part;
        }
    }
    return NULL;
}

static spisor_status tell(void *context, const char *page) {
    spisor_program_page_table *table = context;
    const spisor_program_page_part *part = part_of(table, page);
    if (part == NULL) {
        return SPISOR_MALFORMED;
    }
    spisor_status status = part->program->tell(part->program->context, page);
    table->shown = part;
    return status;
}

static spisor_status chosen(void *context, const char *page, const char *row, const char *key) {
    const spisor_program_page_part *part = part_of(context, page);
    return part == NULL ? SPISOR_MALFORMED : part->program->chosen(part->program->context, page, row, key);
}

static spisor_status filled(void *context, const char *page, const char *field, const char *value) {
    const spisor_program_page_part *part = part_of(context, page);
    return part == NULL ? SPISOR_MALFORMED : part->program->filled(part->program->context, page, field, value);
}

static spisor_status left(void *context, const char *page) {
    const spisor_program_page_part *part = part_of(context, page);
    return part == NULL ? SPISOR_MALFORMED : part->program->left(part->program->context, page);
}

static spisor_status draw(void *context, const char *page, const char *area, uint32_t columns, uint32_t lines) {
    const spisor_program_page_part *part = part_of(context, page);
    return part == NULL ? SPISOR_MALFORMED : part->program->draw(part->program->context, page, area, columns, lines);
}

void spisor_program_start_page_table(spisor_program_page_table *table) {
    memset(table, 0, sizeof *table);
    table->program = (terminal_program){(uint32_t)sizeof table->program, table, tell, chosen, filled, left, draw};
}

int spisor_program_add_page_part(spisor_program_page_table *table, spisor_program_page_part part) {
    if (table->count == SPISOR_PROGRAM_MOST_PAGE_PARTS) {
        return 0;
    }
    table->parts[table->count++] = part;
    return 1;
}
