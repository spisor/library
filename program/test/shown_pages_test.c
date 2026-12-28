#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdlib.h>
#include <string.h>

#include "allocation_failure.h"
#include "check.h"
#include "program/pages.h"
#include "spisor/allocation.h"
#include "spisor/definition.h"
#include "spisor/json_allocation.h"
#include "state.h"

/**
 * @file
 * Memory that runs out while pages are shown. The library that draws and the pages are invented and take memory at every
 * step; the frame's own search for that library is put in place of the real one, which needs a whole install.
 */

struct terminal_opened {
    char *drawn;
};

typedef struct orchard_pages {
    terminal_program program;
    char *made;
    char *opened;
    int prepared;
    int closed;
} orchard_pages;

static terminal_pages drawing;
static int is_drawing_chosen;
static const char *declined;
/** What was closed, in order: `p` the pages, `t` the terminal. */
static char order[8];

static void note(char closed) {
    size_t length = strlen(order);
    if (length + 1 < sizeof order) {
        order[length] = closed;
    }
}

const cJSON *spisor_program_environment(const spisor_program *program) {
    return program->environment;
}

int program_has_drawing(const spisor_program *program) {
    (void)program;
    return is_drawing_chosen;
}

const void *spisor_program_pages(spisor_program *program, const char *id, uint32_t revision, cJSON **refusal) {
    char *loaded = is_drawing_chosen ? spisor_memory_duplicate_text(id) : NULL;
    int is_loaded = loaded != NULL;
    (void)program;
    *refusal = NULL;
    CHECK(revision == 1);
    spisor_memory_release(loaded);
    return is_loaded ? &drawing : NULL;
}

static spisor_status open_terminal(void *context, const terminal_options *options, const terminal_program *program,
                                   terminal_opened **terminal, const terminal_writer **writer, spisor_refusal *refusal) {
    static const terminal_writer WRITER = SPISOR_INIT(terminal_writer);
    (void)context, (void)refusal;
    CHECK(program != NULL && strcmp(options->name, "orchard") == 0 && strcmp(options->page, "home") == 0);
    terminal_opened *opened = spisor_memory_allocate_zeroed(1, sizeof *opened);
    if (opened == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    *terminal = opened;
    *writer = &WRITER;
    return SPISOR_OK;
}

static spisor_status run_terminal(void *context, terminal_opened *terminal, terminal_ending *ending, spisor_refusal *refusal) {
    (void)context;
    terminal->drawn = spisor_memory_duplicate_text("a tree");
    if (terminal->drawn == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    refusal->detail = declined;
    ending->reason = TERMINAL_REASON_LEFT;
    return declined == NULL ? SPISOR_OK : SPISOR_REFUSED;
}

static void close_terminal(void *context, terminal_opened *terminal) {
    (void)context;
    note('t');
    spisor_memory_release(terminal->drawn);
    spisor_memory_release(terminal);
}

static void release_refusal(void *context, spisor_refusal *refusal) {
    (void)context;
    refusal->detail = NULL;
}

static const terminal_program *prepare(void *context, cJSON **refusal) {
    orchard_pages *pages = context;
    (void)refusal;
    pages->prepared++;
    pages->made = spisor_memory_duplicate_text("made");
    return pages->made == NULL ? NULL : &pages->program;
}

static int open_pages(void *context, const terminal_writer *writer, cJSON **refusal) {
    orchard_pages *pages = context;
    (void)refusal;
    CHECK(writer != NULL);
    pages->opened = spisor_memory_duplicate_text("opened");
    return pages->opened != NULL;
}

static void close_pages(void *context, int is_signalled) {
    orchard_pages *pages = context;
    CHECK(!is_signalled);
    pages->closed++;
    note('p');
    spisor_memory_release(pages->made);
    spisor_memory_release(pages->opened);
}

/** Shows the pages with the allocation of that number failing; whether every allocation was given. */
static int show_failing(allocation_failure_mode mode, uint64_t attempt) {
    spisor_program program = {0};
    orchard_pages pages = {0};
    const spisor_program_shown_pages shown = {"orchard", "home", &pages, prepare, open_pages, close_pages};
    spisor_program_pages_ending ending;
    cJSON *refusal = NULL;
    memset(order, 0, sizeof order);
    fail_allocation(mode, attempt);
    spisor_program_pages_outcome outcome = spisor_program_show_pages(&program, &shown, &ending, &refusal);
    int is_whole = !spisor_memory_failed();
    spisor_memory_fail_at(0);
    CHECK(outcome == (is_whole && declined == NULL ? SPISOR_PROGRAM_PAGES_SHOWN : SPISOR_PROGRAM_PAGES_FAILED));
    CHECK((refusal != NULL) == (is_whole && declined != NULL));
    CHECK(pages.closed == pages.prepared && strcmp(order, "t") != 0 && strcmp(order, "tp") != 0);
    CHECK(program.terminal == NULL && program.drawing == NULL);
    cJSON_Delete(refusal);
    CHECK(spisor_memory_live_blocks() == 0);
    return is_whole;
}

static void memory_that_runs_out_closes_what_was_opened(allocation_failure_mode mode) {
    uint64_t attempt = 1;
    while (attempt < 100 && !show_failing(mode, attempt)) {
        attempt++;
    }
    CHECK(attempt > 5 && attempt < 100);
}

static void force_a_terminal(void) {
#if defined(_WIN32)
    _putenv_s("CLI_TEST_TERMINAL_ATTACHED", "1");
#else
    setenv("CLI_TEST_TERMINAL_ATTACHED", "1", 1);
#endif
}

static void without_a_library_that_draws_nobody_sees_them(void) {
    spisor_program program = {0};
    orchard_pages pages = {0};
    const spisor_program_shown_pages shown = {"orchard", "home", &pages, prepare, open_pages, close_pages};
    spisor_program_pages_ending ending;
    cJSON *refusal = NULL;
    is_drawing_chosen = 0;
    CHECK(spisor_program_show_pages(&program, &shown, &ending, &refusal) == SPISOR_PROGRAM_PAGES_UNSEEN);
    CHECK(refusal == NULL && pages.prepared == 0);
    is_drawing_chosen = 1;
}

int main(void) {
    spisor_json_use_library_allocator();
    force_a_terminal();
    drawing = (terminal_pages){.size = sizeof drawing, .open = open_terminal, .run = run_terminal, .close = close_terminal,
                               .release_refusal = release_refusal};
    without_a_library_that_draws_nobody_sees_them();
    in_every_failure_mode(memory_that_runs_out_closes_what_was_opened);
    declined = "the well is dry";
    in_every_failure_mode(memory_that_runs_out_closes_what_was_opened);
    return check_summary("shown_pages_test");
}
