#ifndef RUNTIME_TEST_PAGE_BOOK_H
#define RUNTIME_TEST_PAGE_BOOK_H

#include <stdio.h>
#include <string.h>

#include "check.h"
#include "pause.h"
#include "spisor/definition.h"
#include "spisor/mutex.h"
#include "terminal/pages.h"

/**
 * @file
 * A stand-in for the terminal: it has a program tell its pages and follows where they go as the contract says, keeps the
 * page seen as text, one part a line, and everything ever told, and refuses what the contract refuses.
 */

#define BOOK_PAGES 8
#define BOOK_NAME_SIZE 256
#define BOOK_SHEET_SIZE 16384
#define BOOK_TOLD_SIZE 400000
#define BOOK_IDS 64
#define BOOK_PATIENCE_STEPS 1500

typedef struct page_book {
    terminal_writer writer;
    const terminal_program *program;
    char open[BOOK_PAGES][BOOK_NAME_SIZE];
    int open_count;
    /** Where the program asked to go, an empty name for back. */
    char asked[BOOK_PAGES][BOOK_NAME_SIZE];
    int asked_count;
    char sheet[BOOK_SHEET_SIZE];
    char told[BOOK_TOLD_SIZE];
    char ids[BOOK_IDS][BOOK_NAME_SIZE];
    int id_count;
    /** The keys each row of the sheet names, a line `<id>: <key> <label>, <key> <label>` for one. */
    char keys[BOOK_SHEET_SIZE];
    size_t column_count;
    /** The terminal_role of the last cell of each row with one, a line `<id>: <role>` for one. */
    char roles[BOOK_SHEET_SIZE];
    /** The terminal_role the page's last text was told in. */
    uint32_t text_role;
    /** The terminal_role the page's status was last told in. */
    uint32_t status_role;
    char left[BOOK_SHEET_SIZE];
    spisor_mutex lock;
    int is_changed;
    /** Whether something changed before the page was last told, so that it shows what a wait would wait for. */
    int is_change_told;
    int is_closed;
} page_book;

static inline void book_add(char *kept, size_t size, const char *text) {
    size_t length = strlen(kept);
    CHECK((size_t)snprintf(kept + length, size - length, "%s", text) < size - length);
}

/** Writes a line of the sheet: what, then each of the texts that is not NULL, between bars. */
static inline void book_line(page_book *book, const char *what, const char *const *texts, size_t count) {
    book_add(book->sheet, sizeof book->sheet, what);
    for (size_t index = 0; index < count; index++) {
        if (texts[index] != NULL) {
            book_add(book->sheet, sizeof book->sheet, index == 0 ? " " : " | ");
            book_add(book->sheet, sizeof book->sheet, texts[index]);
        }
    }
    book_add(book->sheet, sizeof book->sheet, "\n");
}

static inline spisor_status book_changed(void *context) {
    page_book *book = context;
    spisor_mutex_lock(&book->lock);
    spisor_status status = book->is_closed ? SPISOR_REFUSED : SPISOR_OK;
    book->is_changed = 1;
    spisor_mutex_unlock(&book->lock);
    return status;
}

static inline spisor_status book_go(void *context, const char *page) {
    page_book *book = context;
    CHECK(book->asked_count < BOOK_PAGES && page[0] != '\0');
    CHECK((size_t)snprintf(book->asked[book->asked_count++], BOOK_NAME_SIZE, "%s", page) < BOOK_NAME_SIZE);
    return SPISOR_OK;
}

static inline spisor_status book_back(void *context) {
    page_book *book = context;
    CHECK(book->asked_count < BOOK_PAGES);
    book->asked[book->asked_count++][0] = '\0';
    return SPISOR_OK;
}

static inline spisor_status book_title(void *context, const char *title, const char *beside) {
    const char *texts[] = {title, beside[0] == '\0' ? NULL : beside};
    book_line(context, "title", texts, 2);
    return SPISOR_OK;
}

static inline spisor_status book_text(void *context, const char *text, uint32_t role) {
    CHECK(role <= TERMINAL_ROLE_DANGER_TEXT);
    ((page_book *)context)->text_role = role;
    book_line(context, "text", &text, 1);
    return SPISOR_OK;
}

static inline spisor_status book_heading(void *context, const char *heading) {
    ((page_book *)context)->column_count = 0;
    book_line(context, "heading", &heading, 1);
    return SPISOR_OK;
}

static inline spisor_status book_column(void *context, const terminal_column *column) {
    ((page_book *)context)->column_count++;
    CHECK(column->size == sizeof *column && column->label != NULL);
    return SPISOR_OK;
}

static inline void book_take_id(page_book *book, const char *id) {
    for (int index = 0; index < book->id_count; index++) {
        CHECK(strcmp(book->ids[index], id) != 0);
    }
    CHECK(book->id_count < BOOK_IDS);
    CHECK((size_t)snprintf(book->ids[book->id_count++], BOOK_NAME_SIZE, "%s", id) < BOOK_NAME_SIZE);
}

/** @implNote What the terminal refuses is refused here too: a key twice on a row, and any on a row that only tells. */
static inline void book_take_keys(page_book *book, const terminal_row *row) {
    CHECK(row->id != NULL || row->key_count == 0);
    for (size_t index = 0; index < row->key_count; index++) {
        const terminal_key *key = &row->keys[index];
        CHECK(key->key != NULL && key->label != NULL && key->label[0] != '\0');
        for (size_t before = 0; before < index; before++) {
            CHECK(strcmp(row->keys[before].key, key->key) != 0);
        }
        book_add(book->keys, sizeof book->keys, index == 0 ? row->id : ", ");
        book_add(book->keys, sizeof book->keys, index == 0 ? ": " : "");
        book_add(book->keys, sizeof book->keys, key->key);
        book_add(book->keys, sizeof book->keys, " ");
        book_add(book->keys, sizeof book->keys, key->label);
    }
    book_add(book->keys, sizeof book->keys, row->key_count == 0 ? "" : "\n");
    CHECK(row->id == NULL || (row->key_count > 0 && strcmp(row->keys[0].key, "enter") == 0));
}

static inline void book_take_role(page_book *book, const terminal_row *row) {
    char line[BOOK_NAME_SIZE * 2];
    if (row->id != NULL && row->cell_count > 0) {
        snprintf(line, sizeof line, "%s: %u\n", row->id, (unsigned)row->cells[row->cell_count - 1].role);
        book_add(book->roles, sizeof book->roles, line);
    }
}

/** @implNote The terminal tells what a row is about only where the cursor is, which is never on a row that only tells. */
static inline spisor_status book_row(void *context, const terminal_row *row) {
    page_book *book = context;
    const char *texts[8] = {row->label};
    size_t count = 1;
    CHECK(row->size == sizeof *row && row->cell_count < 7);
    CHECK(row->cell_count == 0 || row->cell_count + 1 <= book->column_count);
    if (row->id != NULL) {
        book_take_id(book, row->id);
    }
    book_take_keys(book, row);
    book_take_role(book, row);
    for (size_t index = 0; index < row->cell_count; index++) {
        texts[count++] = row->cells[index].text;
    }
    texts[count++] = row->id == NULL ? NULL : row->about;
    book_line(book, row->id == NULL ? "told" : "row", texts, count);
    return SPISOR_OK;
}

static inline int book_offers(const terminal_field *field) {
    for (size_t index = 0; index < field->choice_count; index++) {
        if (strcmp(field->choices[index].value, field->value) == 0) {
            return 1;
        }
    }
    return 0;
}

static inline void book_check_value(const terminal_field *field) {
    if (field->kind == TERMINAL_KIND_SECRET) {
        CHECK(field->value == NULL);
        return;
    }
    CHECK(field->value != NULL && !field->is_held);
    CHECK(field->kind != TERMINAL_KIND_CHOICE || book_offers(field));
    CHECK(field->kind != TERMINAL_KIND_SWITCH || strcmp(field->value, "on") == 0 || strcmp(field->value, "off") == 0 ||
          field->value[0] == '\0');
}

static inline spisor_status book_field(void *context, const terminal_field *field) {
    const char *texts[] = {field->label, field->kind == TERMINAL_KIND_SECRET ? (field->is_held ? "held" : "") : field->value,
                           field->help, field->problem};
    CHECK(field->size == sizeof *field);
    book_take_id(context, field->id);
    book_check_value(field);
    book_line(context, "field", texts, 4);
    return SPISOR_OK;
}

static inline spisor_status book_search(void *context, const char *label) {
    book_line(context, "search", &label, 1);
    return SPISOR_OK;
}

static inline spisor_status book_status(void *context, const char *status, uint32_t role) {
    CHECK(role <= TERMINAL_ROLE_DANGER_TEXT);
    ((page_book *)context)->status_role = role;
    book_line(context, "status", &status, 1);
    return SPISOR_OK;
}

static inline void book_start(page_book *book) {
    memset(book, 0, sizeof *book);
    book->lock = (spisor_mutex)SPISOR_MUTEX_INIT;
    book->writer.size = (uint32_t)sizeof book->writer;
    book->writer.context = book;
    book->writer.changed = book_changed;
    book->writer.go = book_go;
    book->writer.back = book_back;
    book->writer.title = book_title;
    book->writer.text = book_text;
    book->writer.heading = book_heading;
    book->writer.column = book_column;
    book->writer.row = book_row;
    book->writer.field = book_field;
    book->writer.search = book_search;
    book->writer.status = book_status;
}

static inline const char *book_page(const page_book *book) {
    return book->open_count == 0 ? "" : book->open[book->open_count - 1];
}

/** Leaves the page seen. */
static inline void book_leave(page_book *book) {
    char name[BOOK_NAME_SIZE];
    CHECK((size_t)snprintf(name, sizeof name, "%s", book_page(book)) < sizeof name);
    book->open_count--;
    book_add(book->left, sizeof book->left, name);
    book_add(book->left, sizeof book->left, "\n");
    CHECK(book->program->left(book->program->context, name) == SPISOR_OK);
}

static inline void book_open_page(page_book *book, const char *name) {
    for (int index = 0; index < book->open_count; index++) {
        if (strcmp(book->open[index], name) == 0) {
            while (book->open_count > index + 1) {
                book_leave(book);
            }
            return;
        }
    }
    CHECK(book->open_count < BOOK_PAGES);
    CHECK((size_t)snprintf(book->open[book->open_count++], BOOK_NAME_SIZE, "%s", name) < BOOK_NAME_SIZE);
}

static inline void book_follow(page_book *book) {
    char asked[BOOK_PAGES][BOOK_NAME_SIZE];
    int count = book->asked_count;
    memcpy(asked, book->asked, sizeof asked);
    book->asked_count = 0;
    for (int index = 0; index < count; index++) {
        if (asked[index][0] != '\0') {
            book_open_page(book, asked[index]);
        } else if (book->open_count > 0) {
            book_leave(book);
        }
    }
}

/** Whether something changed since this was last asked. */
static inline int book_take_change(page_book *book) {
    spisor_mutex_lock(&book->lock);
    int is_changed = book->is_changed;
    book->is_changed = 0;
    spisor_mutex_unlock(&book->lock);
    return is_changed;
}

/** Has the page seen told, and every one it goes to, until one stays. */
static inline void book_tell(page_book *book) {
    book->is_change_told = 0;
    for (int turn = 0; turn < BOOK_PAGES; turn++) {
        book_follow(book);
        if (book->open_count == 0) {
            return;
        }
        book->is_change_told |= book_take_change(book);
        book->sheet[0] = '\0';
        book->id_count = 0;
        book->keys[0] = '\0';
        book->roles[0] = '\0';
        book->column_count = 0;
        CHECK(book->program->tell(book->program->context, book_page(book)) == SPISOR_OK);
        book_add(book->told, sizeof book->told, book->sheet);
        if (book->asked_count == 0) {
            return;
        }
    }
    CHECK(!"the pages send one back and forth");
}

static inline void book_open(page_book *book, const char *page) {
    book_open_page(book, page);
    book_tell(book);
}

static inline int book_has_id(const page_book *book, const char *id) {
    for (int index = 0; index < book->id_count; index++) {
        if (strcmp(book->ids[index], id) == 0) {
            return 1;
        }
    }
    return 0;
}

static inline void book_expect_id(const page_book *book, const char *id) {
    if (!book_has_id(book, id)) {
        fprintf(stderr, "nothing on the page is `%s`:\n%s", id, book->sheet);
        check_failures++;
    }
}

/** Presses the key while the cursor is on the row id. */
static inline void book_press(page_book *book, const char *id, const char *key) {
    book_expect_id(book, id);
    book_take_change(book);
    CHECK(book->program->chosen(book->program->context, book_page(book), id, key) == SPISOR_OK);
    book_tell(book);
}

static inline void book_choose(page_book *book, const char *id) {
    book_press(book, id, "enter");
}

/** Expects that the last cell of the row id is told in role. */
static inline void book_expect_role(const page_book *book, const char *id, uint32_t role) {
    char line[BOOK_NAME_SIZE * 2];
    snprintf(line, sizeof line, "%s: %u\n", id, (unsigned)role);
    if (strstr(book->roles, line) == NULL) {
        fprintf(stderr, "no row is `%s`:\n%s", line, book->roles);
        check_failures++;
    }
}

/** Expects that the row id names keys, `<key> <label>` one after another with a comma between. */
static inline void book_expect_keys(const page_book *book, const char *id, const char *keys) {
    char line[BOOK_NAME_SIZE * 2];
    CHECK((size_t)snprintf(line, sizeof line, "%s: %s\n", id, keys) < sizeof line);
    if (strstr(book->keys, line) == NULL) {
        fprintf(stderr, "no row names `%s: %s`:\n%s", id, keys, book->keys);
        check_failures++;
    }
}

static inline void book_fill(page_book *book, const char *id, const char *value) {
    book_expect_id(book, id);
    CHECK(book->program->filled(book->program->context, book_page(book), id, value) == SPISOR_OK);
    book_tell(book);
}

/** Presses Esc. */
static inline void book_escape(page_book *book) {
    book_back(book);
    book_tell(book);
}

/** Leaves every page, the one seen first, as the end of a run does. */
static inline void book_end(page_book *book) {
    while (book->open_count > 0) {
        book_leave(book);
    }
}

/**
 * Waits until the program says that something changed, and has the page told anew. A run may end before the page is told
 * after the key that started it; then the page shows what came of it, and there is nothing to wait for.
 */
static inline void book_wait(page_book *book) {
    if (book->is_change_told) {
        book->is_change_told = 0;
        return;
    }
    int is_changed = book_take_change(book);
    for (int step = 0; step < BOOK_PATIENCE_STEPS && !is_changed; step++) {
        runtime_pause_milliseconds(20);
        is_changed = book_take_change(book);
    }
    CHECK(is_changed);
    book_tell(book);
    book->is_change_told = 0;
}

static inline void book_expect(const page_book *book, const char *text) {
    if (strstr(book->sheet, text) == NULL) {
        fprintf(stderr, "the page does not say `%s`:\n%s", text, book->sheet);
        check_failures++;
    }
}

static inline void book_expect_not(const page_book *book, const char *text) {
    if (strstr(book->sheet, text) != NULL) {
        fprintf(stderr, "the page says `%s`:\n%s", text, book->sheet);
        check_failures++;
    }
}

#endif
