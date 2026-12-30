#include "pages/pages.h"

#include <string.h>

#include "json_members.h"
#include "json_service.h"
#include "pages/paint.h"
#include "runtime/ui.h"
#include "spisor/allocation.h"
#include "text_append.h"
#include "text_builder.h"
#include "text_copy.h"
#include "ui_session.h"

#define FIELD_ID "setting/"
#define TAKE_OUT_ID "take-out/"
#define ACTION_ID "action/"
#define SAVE_ID "save"
#define SWITCH_OFF_ID "switch-off"
#define SWITCH_ON_ID "switch-on"
#define INSTALL_ID "install"
#define STOP_ID "stop"
#define NOT_SAVED "Not saved yet: choose Save."
#define SECRET_UNKNOWN_HELP "Whether it is saved could not be read. Left empty, it stays as it is."
#define SECRET_STORED_HELP "Saved. Left empty, it stays as it is."
#define SECRET_ABSENT_HELP "Not set."
#define SECRET_TYPED_HELP "It is saved when you save."
#define SECRET_LEAVES_HELP "It is taken out when you save."

static const char *secret_help(const runtime_pages_field *field) {
    if (field->takes_out) {
        return SECRET_LEAVES_HELP;
    }
    if (field->is_edited) {
        return SECRET_TYPED_HELP;
    }
    switch (field->secret) {
    case RUNTIME_PAGES_SECRET_STORED:
        return SECRET_STORED_HELP;
    case RUNTIME_PAGES_SECRET_ABSENT:
        return SECRET_ABSENT_HELP;
    default:
        return SECRET_UNKNOWN_HELP;
    }
}

/** The row that takes the field's stored secret out, or takes that choice back; 0 when memory runs out. */
static int paint_take_out(const terminal_writer *writer, const runtime_pages_field *field) {
    const char *parts[] = {field->takes_out ? "Keep the stored " : "Take the stored ", field->label,
                           field->takes_out ? "" : " out"};
    char *id = runtime_pages_id(TAKE_OUT_ID, field->key);
    char *label = spisor_joined_text(parts, 3);
    if (id != NULL && label != NULL) {
        runtime_pages_paint_choice(writer, id, label, field->takes_out ? "keep it" : "take it out");
    }
    int is_painted = id != NULL && label != NULL;
    spisor_memory_release(label);
    spisor_memory_release(id);
    return is_painted;
}

static int paint_setting(const terminal_writer *writer, const runtime_pages_field *field) {
    int is_secret = field->kind == RUNTIME_UI_FIELD_SECRET;
    return runtime_pages_paint_field(writer, FIELD_ID, field, NULL, 0, is_secret ? secret_help(field) : NULL) &&
           (!is_secret || field->secret == RUNTIME_PAGES_SECRET_ABSENT || paint_take_out(writer, field));
}

static int paint_settings(const terminal_writer *writer, const runtime_pages_settings *settings) {
    if (settings->field_count == 0) {
        return 1;
    }
    writer->heading(writer->context, "Settings");
    runtime_pages_paint_text(writer, settings->unread, TERMINAL_ROLE_DANGER_TEXT);
    if (settings->unread != NULL) {
        return 1;
    }
    runtime_pages_paint_text(writer, settings->secrets_unread, TERMINAL_ROLE_WARNING_TEXT);
    for (size_t index = 0; index < settings->field_count; index++) {
        const runtime_pages_field *field = &settings->fields[index];
        if (index > 0 && field->is_advanced && !settings->fields[index - 1].is_advanced) {
            writer->heading(writer->context, "Rarely needed");
        }
        if (!paint_setting(writer, field)) {
            return 0;
        }
    }
    runtime_pages_paint_choice(writer, SAVE_ID, "Save", "save");
    runtime_pages_paint_text(writer, settings->told, TERMINAL_ROLE_WARNING_TEXT);
    return 1;
}

static int paint_actions(const terminal_writer *writer, const cJSON *description) {
    const cJSON *actions = cJSON_GetObjectItemCaseSensitive(description, "actions");
    const cJSON *action;
    if (cJSON_GetArraySize(actions) > 0) {
        writer->heading(writer->context, "Actions");
    }
    cJSON_ArrayForEach(action, actions) {
        char *id = runtime_pages_id(ACTION_ID, action->string);
        runtime_pages_row row = {id, runtime_pages_action_label(action), NULL, TERMINAL_ROLE_TEXT,
                                 runtime_json_nonempty_text(action, "note"), "open"};
        if (id == NULL) {
            return 0;
        }
        runtime_pages_paint_row(writer, &row);
        spisor_memory_release(id);
    }
    return 1;
}

/** Says each problem the session has with the plugin; 0 when memory runs out. */
static int tell_problems(const runtime_pages_handle *pages, const char *plugin, uint32_t role) {
    const cJSON *problem;
    cJSON_ArrayForEach(problem, cJSON_GetObjectItemCaseSensitive(pages->session, "problems")) {
        const char *parts[] = {runtime_json_text(problem, "detail"), "; ", runtime_json_text(problem, "fix")};
        if (runtime_ui_is_catalog_problem(problem) || strcmp(runtime_json_text(problem, "id"), plugin) != 0) {
            continue;
        }
        char *words = spisor_joined_text(parts, 3);
        if (words == NULL) {
            return 0;
        }
        runtime_pages_paint_text(&pages->writer, words, role);
        spisor_memory_release(words);
    }
    return 1;
}

/** Tells a plugin that is on and can be drawn. */
static spisor_status tell_drawn(runtime_pages_handle *pages, runtime_pages_page *page, const cJSON *description) {
    const terminal_writer *writer = &pages->writer;
    if (page->settings == NULL) {
        page->settings = runtime_pages_settings_read(pages->session, description);
    }
    if (page->settings == NULL || !tell_problems(pages, page->plugin, TERMINAL_ROLE_WARNING_TEXT)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    if (page->said == NULL && runtime_pages_settings_are_edited(page->settings)) {
        writer->status(writer->context, NOT_SAVED, TERMINAL_ROLE_WARNING_TEXT);
    }
    if (!paint_settings(writer, page->settings) || !paint_actions(writer, description)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    writer->heading(writer->context, "");
    runtime_pages_paint_choice(writer, SWITCH_OFF_ID, "Switch off", "switch off");
    return SPISOR_OK;
}

static spisor_status tell_undrawn(runtime_pages_handle *pages, const runtime_pages_page *page) {
    const terminal_writer *writer = &pages->writer;
    if (runtime_pages_row_of(pages, "detected", page->plugin) != NULL) {
        writer->text(writer->context, "It is not on.", TERMINAL_ROLE_TEXT);
        runtime_pages_paint_choice(writer, SWITCH_ON_ID, "Switch on", "switch on");
        return SPISOR_OK;
    }
    const cJSON *problem = runtime_pages_problem_of(pages, page->plugin);
    if (problem != NULL) {
        uint32_t role = runtime_ui_is_left_out_problem(problem) ? TERMINAL_ROLE_TEXT : TERMINAL_ROLE_DANGER_TEXT;
        if (!tell_problems(pages, page->plugin, role)) {
            return SPISOR_OUT_OF_MEMORY;
        }
        if (runtime_ui_is_uninstalled_problem(problem)) {
            runtime_pages_paint_choice(writer, INSTALL_ID, "Install", "install");
        }
        runtime_pages_paint_choice(writer, SWITCH_OFF_ID, "Switch off", "switch off");
        return SPISOR_OK;
    }
    if (runtime_pages_row_of(pages, "available", page->plugin) != NULL) {
        writer->text(writer->context, "It is not installed.", TERMINAL_ROLE_TEXT);
        runtime_pages_paint_choice(writer, INSTALL_ID, "Install and switch on", "install");
        return SPISOR_OK;
    }
    runtime_pages_go_back(pages);
    return SPISOR_OK;
}

/** Whether page has settings that no run is at. */
static int has_free_settings(const runtime_pages_page *page) {
    return page->settings != NULL && page->taking != RUNTIME_PAGES_TAKING_SAVE;
}

static const char *doing(runtime_pages_taking taking) {
    switch (taking) {
    case RUNTIME_PAGES_TAKING_INSTALL:
        return "Installing...";
    case RUNTIME_PAGES_TAKING_SWITCH_ON:
        return "Switching it on...";
    case RUNTIME_PAGES_TAKING_SWITCH_OFF:
        return "Switching it off...";
    case RUNTIME_PAGES_TAKING_SAVE:
        return "Saving...";
    default:
        return "Fetching it to see what it wants to access...";
    }
}

static void tell_loading(runtime_pages_handle *pages, const runtime_pages_page *page) {
    const terminal_writer *writer = &pages->writer;
    const char *leaving = runtime_pages_is_written(page->taking)
                              ? "Another program is writing the settings. Leaving this page does not stop it."
                          : page->taking == RUNTIME_PAGES_TAKING_INSTALL
                              ? "Leaving this page stops it, unless it is all but done."
                              : "Leaving this page stops it.";
    runtime_pages_say_waiting(pages, page->is_stopping ? "Stopping..." : doing(page->taking));
    runtime_pages_paint_text(writer, leaving, TERMINAL_ROLE_TEXT_MUTED);
    runtime_pages_paint_choice(writer, STOP_ID, "Stop", "stop");
}

/** Tells a plugin that something is done with; 0 for one that is only shown. */
static int tell_taking(runtime_pages_handle *pages, const runtime_pages_page *page) {
    if (page->taking == RUNTIME_PAGES_TAKING_NOTHING && runtime_pages_is_still_taking(pages, page->plugin)) {
        runtime_pages_say_waiting(pages, "What was begun before is coming to its end...");
        return 1;
    }
    if (page->run != NULL) {
        tell_loading(pages, page);
    }
    return page->taking != RUNTIME_PAGES_TAKING_NOTHING;
}

spisor_status runtime_pages_tell_plugin(runtime_pages_handle *pages, runtime_pages_page *page) {
    const terminal_writer *writer = &pages->writer;
    const cJSON *description = runtime_pages_description(pages, page->plugin);
    const char *version = runtime_json_text(runtime_pages_row_of(pages, "plugins", page->plugin), "version");
    writer->title(writer->context, runtime_pages_plugin_name(pages, page->plugin), version == NULL ? "" : version);
    if (pages->session == NULL) {
        runtime_pages_paint_text(writer, pages->unread, TERMINAL_ROLE_DANGER_TEXT);
        return SPISOR_OK;
    }
    if (tell_taking(pages, page)) {
        return SPISOR_OK;
    }
    return description != NULL ? tell_drawn(pages, page, description) : tell_undrawn(pages, page);
}

/** Names every field the save refused; 0 when memory runs out. */
static int add_refused_names(char **said, const runtime_pages_settings *settings) {
    const char *between = "Not saved: ";
    for (size_t index = 0; index < settings->field_count; index++) {
        if (settings->fields[index].problem != NULL) {
            if (!runtime_append_text(said, "%s%s", between, settings->fields[index].label)) {
                return 0;
            }
            between = ", ";
        }
    }
    return runtime_append_text(said, "%s", ". Everything else is saved.");
}

/** What a save came to, freed, *role with it; NULL when memory runs out. */
static char *words_of_save(const runtime_pages_settings *settings, const runtime_pages_saved *saved, uint32_t *role) {
    char *said = NULL;
    *role = saved->refused == 0 ? TERMINAL_ROLE_SUCCESS_TEXT : TERMINAL_ROLE_DANGER_TEXT;
    if (saved->refused == 0) {
        return spisor_copy_text(saved->saved == 0 ? "Nothing was changed." : "Saved.");
    }
    if (!add_refused_names(&said, settings)) {
        spisor_memory_release(said);
        return NULL;
    }
    return said;
}

static spisor_status say_saved(runtime_pages_page *page, const runtime_pages_saved *saved) {
    uint32_t role = 0;
    char *said = words_of_save(page->settings, saved, &role);
    return runtime_pages_say(page, said, role) ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
}

static spisor_status save(runtime_pages_handle *pages, runtime_pages_page *page) {
    runtime_pages_saved saved;
    int was_held = 0;
    spisor_status status = runtime_pages_settings_save(page->settings, &was_held, &saved);
    if (status == SPISOR_OK && was_held) {
        return runtime_pages_wait_for(pages, page, runtime_pages_save_run(&pages->place, page->settings),
                                      RUNTIME_PAGES_TAKING_SAVE);
    }
    return status == SPISOR_OK ? say_saved(page, &saved) : status;
}

static size_t count_in(const cJSON *answer, const char *name) {
    return (size_t)cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(answer, name));
}

static runtime_pages_saved saved_of(const cJSON *answer) {
    runtime_pages_saved saved = {count_in(answer, "saved"), count_in(answer, "refused")};
    return saved;
}

spisor_status runtime_pages_settle_save(runtime_pages_page *page, const runtime_pages_ended *ended) {
    if (ended->answer == NULL) {
        return runtime_pages_say_refusal(page, NULL);
    }
    const runtime_pages_saved saved = saved_of(ended->answer);
    return say_saved(page, &saved);
}

char *runtime_pages_news_of_save(const char *name, const runtime_pages_settings *settings,
                                 const runtime_pages_ended *ended, uint32_t *role) {
    const char *whole[] = {"The settings of ", name, " are saved."};
    *role = TERMINAL_ROLE_DANGER_TEXT;
    if (ended->answer == NULL) {
        const char *failed[] = {"The settings of ", name, " are not all saved: " RUNTIME_PAGES_NO_ROOM};
        return spisor_joined_text(failed, 3);
    }
    const runtime_pages_saved saved = saved_of(ended->answer);
    char *words = words_of_save(settings, &saved, role);
    const char *parts[] = {"The settings of ", name, ": ", words};
    char *news = words == NULL ? NULL : saved.refused == 0 ? spisor_joined_text(whole, 3) : spisor_joined_text(parts, 4);
    spisor_memory_release(words);
    return news;
}

/** Says that the plugin of page is on or off now, for which it reads its settings anew. */
static spisor_status say_switched(runtime_pages_page *page, int is_on) {
    runtime_pages_settings_free(page->settings);
    page->settings = NULL;
    return runtime_pages_say(page, spisor_copy_text(is_on ? "It is on." : "It is off."), TERMINAL_ROLE_SUCCESS_TEXT)
               ? SPISOR_OK
               : SPISOR_OUT_OF_MEMORY;
}

spisor_status runtime_pages_switch_plugin(runtime_pages_handle *pages, runtime_pages_page *page, int is_on,
                                          const cJSON *agreed) {
    const runtime_pages_switching switching = {runtime_json_text(pages->session, "home"), page->plugin, is_on, agreed};
    int was_held = 0;
    const runtime_lock_wait at_once = runtime_wait_for_no_lock(&was_held);
    cJSON *refusal = NULL;
    spisor_status status;
    if (runtime_pages_switch_over(&pages->place, &switching, &at_once, &refusal)) {
        status = say_switched(page, is_on);
        return status == SPISOR_OK ? runtime_pages_read_session(pages) : status;
    }
    if (was_held) {
        status = runtime_pages_wait_for(pages, page, runtime_pages_switch_run(&pages->place, &switching),
                                        is_on ? RUNTIME_PAGES_TAKING_SWITCH_ON : RUNTIME_PAGES_TAKING_SWITCH_OFF);
    } else {
        status = refusal == NULL ? SPISOR_OUT_OF_MEMORY : runtime_pages_say_refusal(page, refusal);
    }
    cJSON_Delete(refusal);
    return status;
}

static int was_stopped(const runtime_pages_ended *ended) {
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(ended->answer, "cancelled"));
}

spisor_status runtime_pages_settle_switch(runtime_pages_page *page, runtime_pages_taking taking,
                                          const runtime_pages_ended *ended) {
    if (ended->answer == NULL) {
        return runtime_pages_say_refusal(page, ended->refusal);
    }
    if (!was_stopped(ended)) {
        return say_switched(page, taking == RUNTIME_PAGES_TAKING_SWITCH_ON);
    }
    return runtime_pages_say(page, spisor_copy_text("Stopped. It stays as it was."), TERMINAL_ROLE_WARNING_TEXT)
               ? SPISOR_OK
               : SPISOR_OUT_OF_MEMORY;
}

char *runtime_pages_news_of_switch(const char *name, runtime_pages_taking taking, const runtime_pages_ended *ended,
                                   uint32_t *role) {
    const char *state = taking == RUNTIME_PAGES_TAKING_SWITCH_ON ? "on" : "off";
    const char *switched[] = {name, " is ", state, "."};
    const char *stopped[] = {name, " was not switched ", state, ": it was stopped."};
    if (ended->answer != NULL) {
        *role = was_stopped(ended) ? TERMINAL_ROLE_WARNING_TEXT : TERMINAL_ROLE_SUCCESS_TEXT;
        return spisor_joined_text(was_stopped(ended) ? stopped : switched, 4);
    }
    char *reason = ended->refusal == NULL ? spisor_copy_text(RUNTIME_PAGES_NO_ROOM) : runtime_pages_words_of(ended->refusal);
    const char *failed[] = {name, " could not be switched ", state, ": ", reason};
    char *news = reason == NULL ? NULL : spisor_joined_text(failed, 5);
    *role = TERMINAL_ROLE_DANGER_TEXT;
    spisor_memory_release(reason);
    return news;
}

spisor_status runtime_pages_chosen_on_plugin(runtime_pages_handle *pages, runtime_pages_page *page, const char *row) {
    const char *key = runtime_pages_id_after(row, TAKE_OUT_ID);
    const char *action = runtime_pages_id_after(row, ACTION_ID);
    if (page->run != NULL && strcmp(row, STOP_ID) == 0) {
        page->is_stopping = 1;
        runtime_pages_run_stop(page->run);
    }
    if (pages->session == NULL || page->taking != RUNTIME_PAGES_TAKING_NOTHING) {
        return SPISOR_OK;
    }
    if (strcmp(row, SAVE_ID) == 0 && page->settings != NULL) {
        return save(pages, page);
    }
    if (key != NULL && page->settings != NULL) {
        runtime_pages_field *field = runtime_pages_settings_field(page->settings, key);
        return field == NULL || runtime_pages_settings_take_out(field) ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
    }
    if (action != NULL) {
        return runtime_pages_choose_action(pages, page->plugin, action);
    }
    if (strcmp(row, SWITCH_OFF_ID) == 0) {
        return runtime_pages_go(pages, RUNTIME_PAGES_SWITCH, page->plugin, NULL);
    }
    return strcmp(row, SWITCH_ON_ID) == 0 || strcmp(row, INSTALL_ID) == 0 ? runtime_pages_take(pages, page) : SPISOR_OK;
}

spisor_status runtime_pages_filled_on_plugin(runtime_pages_page *page, const char *field, const char *value) {
    const char *key = runtime_pages_id_after(field, FIELD_ID);
    runtime_pages_field *filled =
        key == NULL || !has_free_settings(page) ? NULL : runtime_pages_settings_field(page->settings, key);
    spisor_memory_release(page->said);
    page->said = NULL;
    return filled == NULL || runtime_pages_settings_type(filled, value) ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
}

spisor_status runtime_pages_tell_switch(runtime_pages_handle *pages, const runtime_pages_page *page) {
    const terminal_writer *writer = &pages->writer;
    const char *parts[] = {"Switch ", runtime_pages_plugin_name(pages, page->plugin), " off?"};
    const runtime_pages_note notes[] = {
        {(uint32_t)sizeof *notes, "What is set stays, for when you switch it on again.", TERMINAL_ROLE_TEXT_MUTED},
        {(uint32_t)sizeof *notes, "What you typed and did not save is lost.", TERMINAL_ROLE_WARNING_TEXT},
    };
    const runtime_pages_page *below = runtime_pages_open_page(pages, RUNTIME_PAGES_PLUGIN, page->plugin, NULL);
    int loses_edits = below != NULL && has_free_settings(below) && runtime_pages_settings_are_edited(below->settings);
    char *text = spisor_joined_text(parts, 3);
    if (text == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    runtime_pages_question question = SPISOR_INIT(runtime_pages_question);
    question.title = "Switch off";
    question.question = text;
    question.notes = notes;
    question.note_count = loses_edits ? 2 : 1;
    runtime_pages_paint_question(writer, &question);
    spisor_memory_release(text);
    return runtime_pages_paint_answers(writer, "leave it on", "switch it off") ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
}

spisor_status runtime_pages_chosen_on_switch(runtime_pages_handle *pages, const runtime_pages_page *page, const char *row) {
    const terminal_writer *writer = &pages->writer;
    runtime_pages_answer answer = runtime_pages_answer_of(row);
    if (answer == RUNTIME_PAGES_ANSWER_NONE) {
        return SPISOR_OK;
    }
    writer->back(writer->context);
    if (answer == RUNTIME_PAGES_ANSWER_NO || pages->session == NULL) {
        return SPISOR_OK;
    }
    runtime_pages_page *below = runtime_pages_page_of(pages, RUNTIME_PAGES_PLUGIN, page->plugin, NULL);
    if (below == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    return below->run != NULL || runtime_pages_is_still_taking(pages, page->plugin)
               ? SPISOR_OK
               : runtime_pages_switch_plugin(pages, below, 0, NULL);
}
