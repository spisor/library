#include "pages/pages.h"

#include <string.h>

#include "json_members.h"
#include "pages/offer.h"
#include "pages/paint.h"
#include "pages/untold.h"
#include "spisor/allocation.h"
#include "text_builder.h"
#include "text_copy.h"
#include "ui_session.h"

#define SETTING_TARGET "setting:"
#define ANY_TARGET "any"
#define RUNS_ANYWAY " is fetched and the settings have it on, so it runs from the next start."

static int is_installed(const runtime_pages_handle *pages, const char *plugin) {
    return runtime_pages_row_of(pages, "detected", plugin) != NULL;
}

/* What was fetched for a question. */

static const char *stored_at(const cJSON *offer) {
    return runtime_json_text(cJSON_GetObjectItemCaseSensitive(offer, "stored"), "directory");
}

static void take_back(runtime_pages_handle *pages, cJSON *offer) {
    int was_held = 0;
    const runtime_lock_wait at_once = runtime_wait_for_no_lock(&was_held);
    int is_closing = pages->closing != NULL;
    if (runtime_pages_take_back(offer, is_closing ? pages->closing : &at_once) || is_closing) {
        runtime_pages_free_offer(offer);
        return;
    }
    char *plugin = spisor_copy_text(runtime_json_text(cJSON_GetObjectItemCaseSensitive(offer, "stored"), "plugin"));
    runtime_pages_run *run = plugin == NULL ? NULL : runtime_pages_take_back_run(&pages->place, offer);
    if (plugin == NULL) {
        runtime_pages_free_offer(offer);
    }
    if (run == NULL) {
        spisor_memory_release(plugin);
        return;
    }
    runtime_pages_keep_run(pages, run, plugin, RUNTIME_PAGES_TAKING_BACK, NULL);
}

void runtime_pages_drop_offer(runtime_pages_handle *pages, cJSON *offer) {
    const char *directory = stored_at(offer);
    for (int index = cJSON_GetArraySize(pages->owed) - 1; directory != NULL && index >= 0; index--) {
        if (strcmp(stored_at(cJSON_GetArrayItem(pages->owed, index)), directory) == 0) {
            take_back(pages, cJSON_DetachItemFromArray(pages->owed, index));
        }
    }
    take_back(pages, offer);
}

void runtime_pages_take_back_owed(runtime_pages_handle *pages) {
    while (cJSON_GetArraySize(pages->owed) > 0) {
        take_back(pages, cJSON_DetachItemFromArray(pages->owed, 0));
    }
}

void runtime_pages_end_run(runtime_pages_handle *pages, runtime_pages_run *run, runtime_pages_ended *ended) {
    runtime_pages_run_end(run, ended);
    cJSON *owed = cJSON_DetachItemFromObjectCaseSensitive(ended->answer != NULL ? ended->answer : ended->refusal, "owed");
    if (owed != NULL && !cJSON_AddItemToArray(pages->owed, owed)) {
        cJSON_Delete(owed);
    }
}

/* The question's page. */

/** Drops what the page asked about, its plugin staying as it is. */
static void drop_question(runtime_pages_handle *pages, runtime_pages_page *page) {
    runtime_pages_drop_offer(pages, page->offer);
    page->offer = NULL;
    page->taking = RUNTIME_PAGES_TAKING_NOTHING;
}

static spisor_status ask(runtime_pages_handle *pages, runtime_pages_page *page, cJSON *offer, int is_to_install) {
    drop_question(pages, page);
    page->offer = offer;
    page->is_to_install = is_to_install;
    page->taking = RUNTIME_PAGES_TAKING_ASK;
    return runtime_pages_go(pages, RUNTIME_PAGES_TAKE, page->plugin, NULL);
}

/** Switches the plugin of asked on, unless by now something else of it would run than was agreed to. */
static spisor_status switch_agreed_on(runtime_pages_handle *pages, runtime_pages_page *asked) {
    cJSON *agreed = asked->offer;
    asked->offer = NULL;
    asked->taking = RUNTIME_PAGES_TAKING_NOTHING;
    spisor_status status = runtime_pages_switch_plugin(pages, asked, 1, agreed);
    runtime_pages_drop_offer(pages, agreed);
    return status;
}

spisor_status runtime_pages_wait_for(runtime_pages_handle *pages, runtime_pages_page *page, runtime_pages_run *run,
                                     runtime_pages_taking taking) {
    if (run == NULL) {
        drop_question(pages, page);
        return runtime_pages_say_refusal(page, NULL);
    }
    page->run = run;
    page->taking = taking;
    page->is_stopping = 0;
    return SPISOR_OK;
}

int runtime_pages_is_still_taking(const runtime_pages_handle *pages, const char *plugin) {
    const runtime_pages_left_run *left = pages->left_runs;
    while (left != NULL && (left->taking == RUNTIME_PAGES_TAKING_NOTHING || strcmp(left->plugin, plugin) != 0)) {
        left = left->next;
    }
    return left != NULL;
}

spisor_status runtime_pages_take(runtime_pages_handle *pages, runtime_pages_page *page) {
    cJSON *offer = NULL;
    cJSON *refusal = NULL;
    if (page->taking != RUNTIME_PAGES_TAKING_NOTHING || runtime_pages_is_still_taking(pages, page->plugin)) {
        return SPISOR_OK;
    }
    if (is_installed(pages, page->plugin) &&
        !runtime_pages_installed_offer(&pages->place, page->plugin, &offer, &refusal)) {
        spisor_status status = runtime_pages_say_refusal(page, refusal);
        cJSON_Delete(refusal);
        return status;
    }
    if (offer != NULL) {
        return ask(pages, page, offer, 0);
    }
    return runtime_pages_wait_for(pages, page, runtime_pages_look_run(&pages->place, page->plugin),
                                  RUNTIME_PAGES_TAKING_LOOK);
}

static const cJSON *first_missing(const cJSON *report) {
    return cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(report, "unavailable"), 0);
}

static int was_stopped(const cJSON *answer) {
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(answer, "cancelled"));
}

/** Says that the plugin is on, or the first reason why something of it could not be installed. */
static spisor_status say_installed(runtime_pages_page *page, const cJSON *report) {
    const cJSON *missing = first_missing(report);
    char *said = missing == NULL ? spisor_copy_text("It is installed and on.") : runtime_pages_words_of(missing);
    uint32_t role = missing == NULL ? TERMINAL_ROLE_SUCCESS_TEXT : TERMINAL_ROLE_DANGER_TEXT;
    return runtime_pages_say(page, said, role) ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
}

/** said, freed, with what a start runs all the same as ended tells, offer.h's `runs`; NULL when it is or memory runs out. */
static char *with_what_runs(char *said, const char *between, const cJSON *ended) {
    const char *runs = runtime_json_text(ended, "runs");
    const char *parts[] = {said, between, runs, RUNS_ANYWAY};
    if (said == NULL || runs == NULL) {
        return said;
    }
    char *joined = spisor_joined_text(parts, 4);
    spisor_memory_release(said);
    return joined;
}

static spisor_status say_stopped(const runtime_pages_handle *pages, runtime_pages_page *page, const cJSON *answer) {
    int was_on = runtime_ui_is_uninstalled_problem(runtime_pages_problem_of(pages, page->plugin));
    const char *said = runtime_json_text(answer, "runs") != NULL ? "Stopped."
                       : was_on                                  ? "Stopped. Nothing was installed."
                                                                 : "Stopped. Nothing was switched on.";
    return runtime_pages_say(page, with_what_runs(spisor_copy_text(said), " But ", answer),
                             TERMINAL_ROLE_WARNING_TEXT)
               ? SPISOR_OK
               : SPISOR_OUT_OF_MEMORY;
}

static char *words_of_failure(const cJSON *refusal) {
    return with_what_runs(runtime_pages_words_of(refusal), ". But ", refusal);
}

static spisor_status say_failed(runtime_pages_page *page, const cJSON *refusal) {
    if (refusal == NULL) {
        return runtime_pages_say_refusal(page, NULL);
    }
    return runtime_pages_say(page, words_of_failure(refusal), TERMINAL_ROLE_DANGER_TEXT) ? SPISOR_OK
                                                                                      : SPISOR_OUT_OF_MEMORY;
}

/** What is told of an install that ended after its page was left, *role with it; NULL for nothing or when memory runs out. */
static char *news_of(const char *name, const runtime_pages_ended *ended, uint32_t *role) {
    const cJSON *missing = ended->answer == NULL ? ended->refusal : first_missing(ended->answer);
    const char *stopped[] = {name, " was stopped."};
    const char *installed[] = {name, " is installed and on."};
    if (was_stopped(ended->answer)) {
        *role = TERMINAL_ROLE_WARNING_TEXT;
        return with_what_runs(spisor_joined_text(stopped, 2), " But ", ended->answer);
    }
    *role = missing == NULL && ended->answer != NULL ? TERMINAL_ROLE_SUCCESS_TEXT : TERMINAL_ROLE_DANGER_TEXT;
    if (missing == NULL && ended->answer != NULL) {
        return spisor_joined_text(installed, 2);
    }
    char *reason = missing == NULL ? spisor_copy_text(RUNTIME_PAGES_NO_ROOM) : words_of_failure(missing);
    const char *failed[] = {name, " could not be installed: ", reason};
    char *news = reason == NULL ? NULL : spisor_joined_text(failed, 3);
    spisor_memory_release(reason);
    return news;
}

/** What of its change an action could not take back, NULL for nothing. */
static const char *kept_of(const runtime_pages_ended *ended) {
    return runtime_json_text(ended->answer != NULL ? ended->answer : ended->refusal, "kept");
}

/**
 * Whether the user hears of what left came to: of what they said yes to, unless they stopped it and nothing came of it, and
 * of an action only what it left behind.
 */
static int is_told(const runtime_pages_left_run *left, const runtime_pages_ended *ended) {
    if (left->taking == RUNTIME_PAGES_TAKING_NOTHING) {
        return kept_of(ended) != NULL;
    }
    return runtime_pages_is_written(left->taking) ||
           (left->taking == RUNTIME_PAGES_TAKING_INSTALL &&
            (!was_stopped(ended->answer) || runtime_json_text(ended->answer, "runs") != NULL));
}

static char *news_of_action(const char *name, const runtime_pages_ended *ended, uint32_t *role) {
    const char *parts[] = {"An action of ", name, " has ended, but ", kept_of(ended)};
    *role = TERMINAL_ROLE_DANGER_TEXT;
    return spisor_joined_text(parts, 4);
}

static char *news_of_left(const runtime_pages_handle *pages, const runtime_pages_left_run *left,
                          const runtime_pages_ended *ended, uint32_t *role) {
    const char *name = runtime_pages_plugin_name(pages, left->plugin);
    if (left->taking == RUNTIME_PAGES_TAKING_NOTHING) {
        return news_of_action(name, ended, role);
    }
    if (left->taking == RUNTIME_PAGES_TAKING_SAVE) {
        return runtime_pages_news_of_save(name, left->settings, ended, role);
    }
    return runtime_pages_is_written(left->taking) ? runtime_pages_news_of_switch(name, left->taking, ended, role)
                                                  : news_of(name, ended, role);
}

spisor_status runtime_pages_settle_left(runtime_pages_handle *pages, const runtime_pages_left_run *left,
                                        runtime_pages_ended *ended) {
    int has_news = is_told(left, ended);
    uint32_t role = 0;
    char *news = has_news ? news_of_left(pages, left, ended, &role) : NULL;
    runtime_pages_drop_offer(pages, ended->answer);
    cJSON_Delete(ended->refusal);
    return !has_news || runtime_pages_add_news(pages->news, news, role) ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
}

spisor_status runtime_pages_settle_taking(runtime_pages_handle *pages, runtime_pages_page *page) {
    runtime_pages_taking taking = page->taking;
    runtime_pages_ended ended;
    spisor_status status;
    runtime_pages_end_run(pages, page->run, &ended);
    page->run = NULL;
    drop_question(pages, page);
    if (runtime_pages_is_written(taking)) {
        status = taking == RUNTIME_PAGES_TAKING_SAVE ? runtime_pages_settle_save(page, &ended)
                                                     : runtime_pages_settle_switch(page, taking, &ended);
        cJSON_Delete(ended.answer);
        cJSON_Delete(ended.refusal);
        return status;
    }
    if (ended.answer == NULL) {
        status = say_failed(page, ended.refusal);
        cJSON_Delete(ended.refusal);
        return status;
    }
    int is_look = taking == RUNTIME_PAGES_TAKING_LOOK;
    if (was_stopped(ended.answer) || (is_look && page->is_stopping)) {
        status = say_stopped(pages, page, ended.answer);
        runtime_pages_drop_offer(pages, ended.answer);
        return status;
    }
    if (is_look) {
        return ask(pages, page, ended.answer, 1);
    }
    status = say_installed(page, ended.answer);
    cJSON_Delete(ended.answer);
    return status;
}

/* The question. */

/** What an access entry names, in words, freed; NULL when memory runs out. */
static char *words_of_target(const cJSON *entry) {
    const char *target = runtime_json_text(entry, "target");
    const char *setting = target == NULL ? NULL : runtime_pages_id_after(target, SETTING_TARGET);
    const char *parts[] = {"what its setting ", setting, " names"};
    if (setting != NULL) {
        return spisor_joined_text(parts, 3);
    }
    return spisor_copy_text(target == NULL ? "" : strcmp(target, ANY_TARGET) == 0 ? "anything" : target);
}

static int paint_access(const terminal_writer *writer, const cJSON *entry) {
    const char *kind = runtime_json_text(entry, "kind");
    const char *mode = runtime_json_text(entry, "mode");
    const char *why = runtime_json_text(entry, "why");
    const char *parts[] = {kind == NULL ? "" : kind, mode == NULL ? "" : ", ", mode == NULL ? "" : mode};
    char *what = spisor_joined_text(parts, 3);
    char *target = words_of_target(entry);
    terminal_cell cells[] = {{target, TERMINAL_ROLE_WARNING_TEXT}, {why == NULL ? "" : why, TERMINAL_ROLE_TEXT_MUTED}};
    terminal_row row = SPISOR_INIT(terminal_row);
    row.label = what;
    row.cells = cells;
    row.cell_count = 2;
    int is_made = what != NULL && target != NULL;
    if (is_made) {
        writer->row(writer->context, &row);
    }
    spisor_memory_release(target);
    spisor_memory_release(what);
    return is_made;
}

static int paint_all_access(const terminal_writer *writer, const cJSON *access) {
    const cJSON *entry;
    if (cJSON_GetArraySize(access) == 0) {
        writer->text(writer->context, "It asks for no access.", TERMINAL_ROLE_TEXT);
        return 1;
    }
    writer->text(writer->context, "It wants to access:", TERMINAL_ROLE_TEXT);
    runtime_pages_paint_column(writer, "What", 0);
    runtime_pages_paint_column(writer, "Where", 0);
    runtime_pages_paint_column(writer, "Why", 1);
    cJSON_ArrayForEach(entry, access) {
        if (!paint_access(writer, entry)) {
            return 0;
        }
    }
    return 1;
}

/** The page whose plugin the question is about, NULL where none waits for its answer. */
static runtime_pages_page *asked_page(const runtime_pages_handle *pages, const runtime_pages_page *question) {
    runtime_pages_page *page = runtime_pages_open_page(pages, RUNTIME_PAGES_PLUGIN, question->plugin, NULL);
    return page != NULL && page->taking == RUNTIME_PAGES_TAKING_ASK ? page : NULL;
}

spisor_status runtime_pages_tell_take(runtime_pages_handle *pages, const runtime_pages_page *page) {
    const terminal_writer *writer = &pages->writer;
    const runtime_pages_page *asked = asked_page(pages, page);
    if (asked == NULL) {
        runtime_pages_go_back(pages);
        return SPISOR_OK;
    }
    int installs = asked->is_to_install;
    const char *parts[] = {installs ? "Install " : "Switch ", runtime_pages_plugin_name(pages, page->plugin), " ",
                           runtime_json_text(asked->offer, "version"), installs ? " and switch it on?" : " on?"};
    char *text = spisor_joined_text(parts, 5);
    if (text == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    runtime_pages_question question = SPISOR_INIT(runtime_pages_question);
    question.question = text;
    runtime_pages_paint_question(writer, &question);
    spisor_memory_release(text);
    if (!paint_all_access(writer, cJSON_GetObjectItemCaseSensitive(asked->offer, "access"))) {
        return SPISOR_OUT_OF_MEMORY;
    }
    int is_told = runtime_pages_paint_answers(writer, "leave it", installs ? "install it" : "switch it on");
    return is_told ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
}

spisor_status runtime_pages_chosen_on_take(runtime_pages_handle *pages, const runtime_pages_page *page, const char *row) {
    runtime_pages_page *asked = asked_page(pages, page);
    runtime_pages_answer answer = runtime_pages_answer_of(row);
    if (asked == NULL || answer == RUNTIME_PAGES_ANSWER_NONE) {
        return SPISOR_OK;
    }
    pages->writer.back(pages->writer.context);
    if (answer == RUNTIME_PAGES_ANSWER_NO) {
        drop_question(pages, asked);
        return SPISOR_OK;
    }
    if (!asked->is_to_install) {
        return switch_agreed_on(pages, asked);
    }
    cJSON *agreed = asked->offer;
    asked->offer = NULL;
    return runtime_pages_wait_for(pages, asked, runtime_pages_install_run(&pages->place, page->plugin, agreed),
                                  RUNTIME_PAGES_TAKING_INSTALL);
}

void runtime_pages_left_take(runtime_pages_handle *pages, const runtime_pages_page *page) {
    runtime_pages_page *asked = asked_page(pages, page);
    if (asked != NULL) {
        drop_question(pages, asked);
    }
}
