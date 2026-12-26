#include "pages/pages.h"

#include <string.h>

#include "json_members.h"
#include "pages/offer.h"
#include "pages/paint.h"
#include "spisor/allocation.h"
#include "text_builder.h"
#include "text_copy.h"

#define NO_ID "no"
#define YES_ID "yes"
#define SETTING_TARGET "setting:"
#define ANY_TARGET "any"

static int is_installed(const runtime_pages_handle *pages, const char *plugin) {
    return runtime_pages_row_of(pages, "detected", plugin) != NULL;
}

static spisor_status ask(const runtime_pages_handle *pages, runtime_pages_page *page, cJSON *access) {
    cJSON_Delete(page->access);
    page->access = access;
    page->taking = RUNTIME_PAGES_TAKING_ASK;
    return runtime_pages_go(pages, RUNTIME_PAGES_TAKE, page->plugin, NULL);
}

static cJSON *installed_access(const runtime_pages_handle *pages, const char *plugin, cJSON **refusal) {
    const char *version = runtime_json_text(runtime_pages_row_of(pages, "detected", plugin), "version");
    return runtime_pages_access_of(pages->places, plugin, version, refusal);
}

static spisor_status ask_for_installed(const runtime_pages_handle *pages, runtime_pages_page *page) {
    cJSON *refusal = NULL;
    cJSON *access = installed_access(pages, page->plugin, &refusal);
    if (access != NULL) {
        return ask(pages, page, access);
    }
    spisor_status status = runtime_pages_say_refusal(page, refusal);
    cJSON_Delete(refusal);
    return status;
}

/** Switches the plugin of asked on, unless it by now wants to access something else than was agreed to. */
static spisor_status switch_agreed_on(runtime_pages_handle *pages, runtime_pages_page *asked) {
    cJSON *refusal = NULL;
    cJSON *access = installed_access(pages, asked->plugin, &refusal);
    int is_agreed = access != NULL && runtime_pages_is_agreed(access, asked->access, asked->plugin, &refusal);
    spisor_status status = is_agreed ? runtime_pages_switch_plugin(pages, asked, 1)
                                     : runtime_pages_say_refusal(asked, refusal);
    cJSON_Delete(access);
    cJSON_Delete(refusal);
    return status;
}

/** Has page wait for run, or say that it could not be started. */
static spisor_status wait_for(runtime_pages_page *page, runtime_pages_run *run, runtime_pages_taking taking) {
    if (run == NULL) {
        page->taking = RUNTIME_PAGES_TAKING_NOTHING;
        return runtime_pages_say_refusal(page, NULL);
    }
    page->run = run;
    page->taking = taking;
    return SPISOR_OK;
}

spisor_status runtime_pages_take(runtime_pages_handle *pages, runtime_pages_page *page) {
    if (page->taking != RUNTIME_PAGES_TAKING_NOTHING) {
        return SPISOR_OK;
    }
    if (is_installed(pages, page->plugin)) {
        return ask_for_installed(pages, page);
    }
    return wait_for(page, runtime_pages_look_run(&pages->place, page->plugin), RUNTIME_PAGES_TAKING_LOOK);
}

/** Says that the plugin is on, or the first reason why something of it could not be installed. */
static spisor_status say_installed(runtime_pages_page *page, const cJSON *report) {
    const cJSON *missing = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(report, "unavailable"), 0);
    char *said = missing == NULL ? spisor_copy_text("It is installed and on.") : runtime_pages_words_of(missing);
    uint32_t role = missing == NULL ? TERMINAL_ROLE_SUCCESS_TEXT : TERMINAL_ROLE_DANGER_TEXT;
    return runtime_pages_say(page, said, role) ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
}

spisor_status runtime_pages_settle_taking(runtime_pages_handle *pages, runtime_pages_page *page) {
    runtime_pages_taking taking = page->taking;
    runtime_pages_ended ended;
    spisor_status status;
    runtime_pages_run_end(page->run, &ended);
    page->run = NULL;
    page->taking = RUNTIME_PAGES_TAKING_NOTHING;
    if (ended.answer == NULL) {
        status = runtime_pages_say_refusal(page, ended.refusal);
        cJSON_Delete(ended.refusal);
        return status;
    }
    if (taking == RUNTIME_PAGES_TAKING_LOOK) {
        return ask(pages, page, ended.answer);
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
    int installs = !is_installed(pages, page->plugin);
    const char *parts[] = {installs ? "Install " : "Switch ", runtime_pages_plugin_name(pages, page->plugin),
                           installs ? " and switch it on?" : " on?"};
    char *question = spisor_joined_text(parts, 3);
    if (question == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    writer->title(writer->context, "Are you sure?", "");
    writer->text(writer->context, question, TERMINAL_ROLE_TEXT);
    spisor_memory_release(question);
    if (asked == NULL) {
        writer->back(writer->context);
        return SPISOR_OK;
    }
    if (!paint_all_access(writer, asked->access)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    writer->heading(writer->context, "");
    runtime_pages_paint_choice(writer, NO_ID, "No, leave it");
    runtime_pages_paint_choice(writer, YES_ID, installs ? "Yes, install it" : "Yes, switch it on");
    return SPISOR_OK;
}

spisor_status runtime_pages_chosen_on_take(runtime_pages_handle *pages, const runtime_pages_page *page, const char *row) {
    runtime_pages_page *asked = asked_page(pages, page);
    if (asked == NULL || (strcmp(row, NO_ID) != 0 && strcmp(row, YES_ID) != 0)) {
        return SPISOR_OK;
    }
    pages->writer.back(pages->writer.context);
    asked->taking = RUNTIME_PAGES_TAKING_NOTHING;
    if (strcmp(row, NO_ID) == 0) {
        return SPISOR_OK;
    }
    if (is_installed(pages, page->plugin)) {
        return switch_agreed_on(pages, asked);
    }
    return wait_for(asked, runtime_pages_install_run(&pages->place, page->plugin, asked->access), RUNTIME_PAGES_TAKING_INSTALL);
}

void runtime_pages_left_take(const runtime_pages_handle *pages, const runtime_pages_page *page) {
    runtime_pages_page *asked = asked_page(pages, page);
    if (asked != NULL) {
        asked->taking = RUNTIME_PAGES_TAKING_NOTHING;
    }
}
