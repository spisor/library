#include "program/page_table.h"

#include <stdio.h>
#include <string.h>

#include "allocation_failure.h"
#include "check.h"
#include "spisor/allocation.h"

/** What a maker was called for, as `<maker> <call> <page>`. */
static char called[128];

static spisor_status note(const void *maker, const char *call, const char *page) {
    snprintf(called, sizeof called, "%s %s %s", (const char *)maker, call, page);
    return SPISOR_OK;
}

static spisor_status tell(void *maker, const char *page) {
    return note(maker, "tell", page);
}

static spisor_status chosen(void *maker, const char *page, const char *row, const char *key) {
    CHECK(strcmp(row, "row") == 0 && strcmp(key, "key") == 0);
    return note(maker, "chosen", page);
}

static spisor_status filled(void *maker, const char *page, const char *field, const char *value) {
    CHECK(strcmp(field, "field") == 0 && strcmp(value, "value") == 0);
    return note(maker, "filled", page);
}

static spisor_status left(void *maker, const char *page) {
    return note(maker, "left", page);
}

static spisor_status draw(void *maker, const char *page, const char *area, uint32_t columns, uint32_t lines) {
    CHECK(strcmp(area, "area") == 0 && columns == 80 && lines == 24);
    return note(maker, "draw", page);
}

static terminal_program maker_called(char *name) {
    return (terminal_program){(uint32_t)sizeof(terminal_program), name, tell, chosen, filled, left, draw};
}

static void every_call_goes_to_who_makes_the_page(void) {
    terminal_program orchard = maker_called("orchard");
    terminal_program others = maker_called("others");
    spisor_program_page_table table;
    spisor_program_start_page_table(&table);
    const terminal_program *program = &table.program;
    CHECK(program->tell(program->context, "orchard/tree") == SPISOR_MALFORMED && table.shown == NULL);
    CHECK(spisor_program_add_page_part(&table, (spisor_program_page_part){"orchard/", &orchard}));
    CHECK(program->tell(program->context, "home") == SPISOR_MALFORMED);
    CHECK(spisor_program_add_page_part(&table, (spisor_program_page_part){"", &others}));
    CHECK(program->tell(program->context, "orchard/tree") == SPISOR_OK && table.shown->program == &orchard);
    check_text(called, "orchard tell orchard/tree", "tell");
    CHECK(program->tell(program->context, "orchard") == SPISOR_OK && table.shown->program == &others);
    check_text(called, "others tell orchard", "a name that only begins like it");
    program->chosen(program->context, "orchard/tree", "row", "key");
    check_text(called, "orchard chosen orchard/tree", "chosen");
    program->filled(program->context, "home", "field", "value");
    check_text(called, "others filled home", "filled");
    program->left(program->context, "orchard/tree");
    check_text(called, "orchard left orchard/tree", "left");
    program->draw(program->context, "orchard/tree", "area", 80, 24);
    check_text(called, "orchard draw orchard/tree", "draw");
}

static void a_full_table_takes_no_more(void) {
    terminal_program maker = maker_called("maker");
    spisor_program_page_table table;
    spisor_program_start_page_table(&table);
    for (int index = 0; index < SPISOR_PROGRAM_MOST_PAGE_PARTS; index++) {
        CHECK(spisor_program_add_page_part(&table, (spisor_program_page_part){"maker/", &maker}));
    }
    CHECK(!spisor_program_add_page_part(&table, (spisor_program_page_part){"late/", &maker}));
    CHECK(table.program.tell(table.program.context, "late/page") == SPISOR_MALFORMED);
}

static void pages_are_passed_on_when_no_memory_is_left(void) {
    terminal_program orchard = maker_called("orchard");
    spisor_program_page_table table;
    fail_allocation(FAIL_EVERY_LATER_ALLOCATION, 1);
    spisor_program_start_page_table(&table);
    CHECK(spisor_program_add_page_part(&table, (spisor_program_page_part){"orchard/", &orchard}));
    CHECK(table.program.tell(table.program.context, "orchard/tree") == SPISOR_OK);
    CHECK(table.program.left(table.program.context, "orchard/tree") == SPISOR_OK);
    CHECK(!spisor_memory_failed());
    spisor_memory_fail_at(0);
}

int main(void) {
    every_call_goes_to_who_makes_the_page();
    a_full_table_takes_no_more();
    pages_are_passed_on_when_no_memory_is_left();
    return check_summary("page_table_test");
}
