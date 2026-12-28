#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "allocation.h"
#include "allocation_failure.h"
#include "config.h"
#include "directory_tree.h"
#include "page_book.h"
#include "pages/pages.h"
#include "pages/settings_form.h"
#include "pages/untold.h"
#include "pages_home.h"
#include "runtime/pages.h"
#include "spisor/json_allocation.h"
#include "text_copy.h"

#define EDITED "orchard"
#define SWITCHED_OFF "meadow"
#define UNTOLD "what earlier pages had left to tell"
#define NO_ROOM "memory or threads ran out"

static const char *const MANIFESTS[] = {
    "{\"id\": \"" EDITED "\", \"version\": \"1.0.0\", \"entry\": \"index.js\", \"config\": {\"defaults\": {\"depth\": 2}},"
    " \"settings\": {\"depth\": {\"type\": \"number\"}, \"mode\": {\"type\": \"choice\", \"choices\": [\"near\", \"far\"]},"
    " \"token\": {\"type\": \"secret\"}}}",
    "{\"id\": \"" SWITCHED_OFF "\", \"version\": \"1.0.0\", \"entry\": \"index.js\", \"access\": [{\"kind\": \"network\","
    " \"mode\": \"connect\", \"target\": \"https://meadow.test\", \"why\": \"to ask it\"}]}"};

/** What a user did on the pages, up to the first call that ran out of memory. */
typedef struct pages_run {
    page_book book;
    runtime_pages_handle *pages;
    spisor_status status;
} pages_run;

static const runtime_pages_definition *service(void) {
    return (const runtime_pages_definition *)runtime_pages_definition_of();
}

/** Tells page, or when that is NULL the one the run was sent to, and where it was sent nowhere the one it is on. */
static void tell(pages_run *run, const char *page) {
    page_book *book = &run->book;
    char asked[BOOK_NAME_SIZE];
    if (run->status != SPISOR_OK) {
        return;
    }
    const char *next = page != NULL ? page : book->asked_count > 0 ? book->asked[0] : book->open[0];
    CHECK((size_t)snprintf(asked, sizeof asked, "%s", next) < sizeof asked);
    book->asked_count = 0;
    book->id_count = 0;
    book->column_count = 0;
    book->sheet[0] = '\0';
    run->status = book->program->tell(book->program->context, asked);
    if (run->status == SPISOR_OK) {
        book_add(book->told, sizeof book->told, book->sheet);
    }
    CHECK((size_t)snprintf(book->open[0], sizeof book->open[0], "%s", asked) < sizeof book->open[0]);
}

static void fill(pages_run *run, const char *field, const char *value) {
    if (run->status == SPISOR_OK) {
        run->status = run->book.program->filled(run->book.program->context, run->book.open[0], field, value);
    }
}

static void choose(pages_run *run, const char *row) {
    if (run->status == SPISOR_OK) {
        run->status = run->book.program->chosen(run->book.program->context, run->book.open[0], row, "enter");
    }
}

static void leave(pages_run *run, const char *page) {
    if (run->status == SPISOR_OK) {
        run->status = run->book.program->left(run->book.program->context, page);
    }
}

static void use_the_pages(pages_run *run) {
    char question[BOOK_NAME_SIZE];
    tell(run, "plugins");
    tell(run, "plugin/" EDITED);
    fill(run, "setting/depth", "7");
    fill(run, "setting/mode", "elsewhere");
    choose(run, "save");
    tell(run, "plugin/" EDITED);
    choose(run, "switch-off");
    tell(run, NULL);
    CHECK((size_t)snprintf(question, sizeof question, "%s", run->book.open[0]) < sizeof question);
    choose(run, "no");
    leave(run, question);
    leave(run, "plugin/" EDITED);
    tell(run, "plugin/" SWITCHED_OFF);
    choose(run, "switch-on");
    tell(run, NULL);
    CHECK((size_t)snprintf(question, sizeof question, "%s", run->book.open[0]) < sizeof question);
    choose(run, "yes");
    leave(run, question);
    tell(run, "plugin/" SWITCHED_OFF);
}

static void run_once(const pages_home *home, pages_run *run) {
    runtime_pages_open_argument argument = SPISOR_INIT(runtime_pages_open_argument);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    memset(run, 0, sizeof *run);
    book_start(&run->book);
    argument.writer = &run->book.writer;
    argument.prefix = "";
    argument.environment = home->laid.answer.variables;
    argument.environment_count = home->laid.answer.variable_count;
    argument.host_id = PAGES_LOADER;
    run->status = service()->open(NULL, &argument, &run->pages, &run->book.program, &refusal);
    service()->release_refusal(NULL, &refusal);
    if (run->status == SPISOR_OK) {
        use_the_pages(run);
        service()->close(NULL, run->pages);
    }
}

static void switch_one_off(const pages_home *home) {
    cJSON *refusal = NULL;
    cJSON *off = cJSON_CreateFalse();
    CHECK(runtime_set_ecosystem_setting(home->laid.answer.home, runtime_json_text(home->places, "portable"),
                                        "plugins." SWITCHED_OFF ".enabled", off, RUNTIME_SETTINGS_LAYER_APPLICATION,
                                        &refusal));
    cJSON_Delete(off);
    cJSON_Delete(refusal);
}

static const char *state_of(const pages_home *home) {
    return runtime_json_text(home->places, "state");
}

static cJSON *two_news(void) {
    cJSON *news = cJSON_CreateArray();
    CHECK(runtime_pages_add_news(news, spisor_copy_text(UNTOLD), TERMINAL_ROLE_WARNING_TEXT));
    CHECK(runtime_pages_add_news(news, spisor_copy_text("and more"), TERMINAL_ROLE_DANGER_TEXT));
    return news;
}

/** Has earlier pages have left something to tell. */
static void leave_untold(const pages_home *home) {
    cJSON *news = two_news();
    CHECK(runtime_pages_keep_untold(state_of(home), PAGES_LOADER, news) == SPISOR_OK);
    cJSON_Delete(news);
}

static void forget_untold(const pages_home *home) {
    char *folder = runtime_joined(state_of(home), "hosts/" PAGES_LOADER "/untold");
    CHECK(runtime_remove_tree(folder) == SPISOR_OK);
    spisor_memory_release(folder);
}

/** Puts back what a run saved. */
static void forget_what_was_saved(const pages_home *home) {
    switch_one_off(home);
    forget_untold(home);
    runtime_pages_saved saved = {0, 0};
    runtime_pages_settings *form = runtime_pages_settings_read(home->session, pages_home_description(home, EDITED));
    CHECK(form != NULL && runtime_pages_settings_type(runtime_pages_settings_field(form, "depth"), "2"));
    int was_held = 0;
    CHECK(runtime_pages_settings_save(form, &was_held, &saved) == SPISOR_OK && !was_held);
    runtime_pages_settings_free(form);
}

/** Whether a run under failure said that memory ran out, or else showed exactly what the clean run did. */
static int matches_clean(const pages_run *clean, const pages_run *failed, uint64_t attempt) {
    if (failed->status == SPISOR_OUT_OF_MEMORY || strstr(failed->book.told, NO_ROOM) != NULL ||
        (failed->status == clean->status && strcmp(failed->book.told, clean->book.told) == 0)) {
        return 1;
    }
    fprintf(stderr, "failing allocation %llu answered %d and showed:\n%s\n", (unsigned long long)attempt,
            (int)failed->status, failed->book.told);
    return 0;
}

static void check_failure(const pages_home *home, const pages_run *clean, allocation_failure_mode mode, uint64_t attempt,
                          int *ran_whole) {
    static pages_run failed;
    leave_untold(home);
    int64_t baseline = spisor_memory_live_blocks();
    fail_allocation(mode, attempt);
    run_once(home, &failed);
    *ran_whole = !spisor_memory_failed();
    spisor_memory_fail_at(0);
    if (spisor_memory_live_blocks() != baseline) {
        fprintf(stderr, "failing allocation %llu left %lld blocks live\n", (unsigned long long)attempt,
                (long long)(spisor_memory_live_blocks() - baseline));
        check_failures++;
    }
    check_failures += !matches_clean(clean, &failed, attempt);
    forget_what_was_saved(home);
}

static void every_failure(const pages_home *home, allocation_failure_mode mode) {
    static pages_run clean;
    int ran_whole = 0;
    uint64_t attempt = 1;
    leave_untold(home);
    spisor_memory_fail_at(0);
    run_once(home, &clean);
    uint64_t allocations = spisor_memory_attempts();
    forget_what_was_saved(home);
    CHECK(clean.status == SPISOR_OK && strstr(clean.book.told, "https://meadow.test") != NULL);
    CHECK(strstr(clean.book.told, "elsewhere") != NULL);
    CHECK(strstr(clean.book.told, "It is on.") != NULL);
    CHECK(strstr(clean.book.told, "status " UNTOLD "\nand more\n") != NULL);
    for (; check_failures == 0 && !ran_whole; attempt++) {
        check_failure(home, &clean, mode, attempt, &ran_whole);
    }
    printf("the pages%s: %llu allocations, failures 1 to %llu checked\n", allocation_failure_mode_name(mode),
           (unsigned long long)allocations, (unsigned long long)(attempt - 1));
}

/** Expects that what is left to tell are count news. */
static void expect_untold(const pages_home *home, int count) {
    cJSON *news = cJSON_CreateArray();
    CHECK(runtime_pages_take_untold(state_of(home), PAGES_LOADER, news) == SPISOR_OK);
    CHECK(cJSON_GetArraySize(news) == count);
    cJSON_Delete(news);
}

/** What is left to tell is kept whole or not at all. */
static void every_failure_of_keeping(const pages_home *home, allocation_failure_mode mode) {
    cJSON *news = two_news();
    int ran_whole = 0;
    for (uint64_t attempt = 1; check_failures == 0 && !ran_whole; attempt++) {
        int64_t baseline = spisor_memory_live_blocks();
        fail_allocation(mode, attempt);
        spisor_status status = runtime_pages_keep_untold(state_of(home), PAGES_LOADER, news);
        ran_whole = !spisor_memory_failed();
        spisor_memory_fail_at(0);
        CHECK(spisor_memory_live_blocks() == baseline);
        CHECK(status == (ran_whole ? SPISOR_OK : SPISOR_OUT_OF_MEMORY));
        expect_untold(home, status == SPISOR_OK ? 2 : 0);
    }
    cJSON_Delete(news);
}

/** Runs one failure mode, the lasting one when its only argument is `sticky`, so that both can run side by side. */
int main(int count, char **arguments) {
    allocation_failure_mode mode =
        count == 2 && strcmp(arguments[1], "sticky") == 0 ? FAIL_EVERY_LATER_ALLOCATION : FAIL_ONE_ALLOCATION;
    pages_home home;
    spisor_json_use_library_allocator();
    pages_home_open(&home, "pages-memory", MANIFESTS, 2);
    switch_one_off(&home);
    if (check_failures == 0) {
        every_failure_of_keeping(&home, mode);
        every_failure(&home, mode);
    }
    pages_home_close(&home);
    return check_summary("out_of_memory_pages_test");
}
