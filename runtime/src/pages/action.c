#include "pages/pages.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json_members.h"
#include "json_service.h"
#include "pages/paint.h"
#include "runtime/ui.h"
#include "spisor/allocation.h"
#include "spisor/json_write.h"
#include "text_builder.h"
#include "text_copy.h"

#define FIELD_ID "input/"
#define CHOICE_ID "choice/"
#define RUN_ID "run"
#define STOP_ID "stop"
#define NO_ID "no"
#define YES_ID "yes"
#define FEW_CHOICES 12
#define CHOICE_ID_SIZE 32
#define FAILED "It did not work: "
#define UNGIVABLE "It asks for something this page cannot give."

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

/* What an action's page keeps. */

void runtime_pages_free_action(runtime_pages_action *action) {
    if (action == NULL) {
        return;
    }
    runtime_pages_form_end(&action->form);
    cJSON_Delete(action->description);
    cJSON_Delete(action->reach);
    cJSON_Delete(action->result);
    spisor_memory_release(action->approved);
    spisor_memory_release(action);
}

/** The action of description, on nothing given yet; NULL when memory runs out. */
static runtime_pages_action *begin_action(const cJSON *description, const char *id) {
    runtime_pages_action *action = spisor_memory_allocate_zeroed(1, sizeof *action);
    if (action == NULL) {
        return NULL;
    }
    action->description = cJSON_Duplicate(description, 1);
    const cJSON *declared = member(member(action->description, "actions"), id);
    if (action->description == NULL || !runtime_pages_form_start(&action->form, action->description, declared)) {
        runtime_pages_free_action(action);
        return NULL;
    }
    return action;
}

static const cJSON *declared_action(const runtime_pages_handle *pages, const char *plugin, const char *id) {
    return member(member(runtime_pages_description(pages, plugin), "actions"), id);
}

/** Gives page its action when it has none and the plugin still declares it; 0 when memory runs out. */
static int hold_action(const runtime_pages_handle *pages, runtime_pages_page *page) {
    if (page->action == NULL && declared_action(pages, page->plugin, page->action_id) != NULL) {
        page->action = begin_action(runtime_pages_description(pages, page->plugin), page->action_id);
        return page->action != NULL;
    }
    return 1;
}

static const char *question_of(const runtime_pages_action *action) {
    return runtime_json_nonempty_text(action->form.action, "confirm");
}

static const char *reach_of(const runtime_pages_action *action) {
    return runtime_json_nonempty_text(action->reach, "reach");
}

/** Whether something of what the run would do still waits for the user's yes. */
static int waits_for_a_yes(const runtime_pages_action *action) {
    const char *reach = reach_of(action);
    return (question_of(action) != NULL && !action->is_agreed) ||
           (reach != NULL && (action->approved == NULL || strcmp(reach, action->approved) != 0));
}

/** Forgets what the user said yes to, which was for that run and the questions it asks on the way alone. */
static void forget_yes(runtime_pages_action *action) {
    spisor_memory_release(action->approved);
    action->approved = NULL;
    action->is_agreed = 0;
}

/* Running it. */

/** Reads what the run would change of what the plugin may reach; 0 with the page saying why it cannot be read. */
static int read_reach(const runtime_pages_handle *pages, runtime_pages_page *page, const cJSON *input,
                      spisor_status *status) {
    runtime_pages_action *action = page->action;
    cJSON *refusal = NULL;
    cJSON_Delete(action->reach);
    action->reach = NULL;
    *status = SPISOR_OK;
    if (member(action->form.action, "setting") == NULL) {
        return 1;
    }
    action->reach = runtime_pages_reach_of(&pages->place, page->plugin, page->action_id, input, &refusal);
    if (action->reach == NULL) {
        *status = runtime_pages_say_refusal(page, refusal);
    }
    cJSON_Delete(refusal);
    return action->reach != NULL;
}

static spisor_status start_run(const runtime_pages_handle *pages, runtime_pages_page *page, const cJSON *input) {
    runtime_pages_action *action = page->action;
    const char *approved = reach_of(action) == NULL ? NULL : action->approved;
    page->run = runtime_pages_action_run(&pages->place, page->plugin, page->action_id, input, approved);
    if (page->run == NULL) {
        return runtime_pages_say_refusal(page, NULL);
    }
    cJSON_Delete(action->result);
    action->result = NULL;
    action->is_stopping = 0;
    action->stage = RUNTIME_PAGES_RUNNING;
    return SPISOR_OK;
}

/** Asks for the user's yes where one is needed, and runs the action where none is. */
static spisor_status ask_or_run(const runtime_pages_handle *pages, runtime_pages_page *page, const cJSON *input) {
    spisor_status status = SPISOR_OK;
    if (!read_reach(pages, page, input, &status)) {
        return status;
    }
    if (!waits_for_a_yes(page->action)) {
        return start_run(pages, page, input);
    }
    page->action->stage = RUNTIME_PAGES_ASKING;
    return runtime_pages_go(pages, RUNTIME_PAGES_AGREE, page->plugin, page->action_id);
}

/** Runs the action with all that is given, or has the fields say what is missing. */
static spisor_status submit(const runtime_pages_handle *pages, runtime_pages_page *page) {
    cJSON *input = NULL;
    page->action->stage = RUNTIME_PAGES_FILLING;
    page->action->is_refused = 0;
    spisor_status status = runtime_pages_form_input(&page->action->form, &input);
    if (status == SPISOR_REFUSED) {
        return SPISOR_OK;
    }
    if (status == SPISOR_OK) {
        status = ask_or_run(pages, page, input);
    }
    runtime_pages_drop_secret_json(input);
    return status;
}

spisor_status runtime_pages_choose_action(runtime_pages_handle *pages, const char *plugin, const char *id) {
    if (declared_action(pages, plugin, id) == NULL) {
        return SPISOR_OK;
    }
    runtime_pages_page *page = runtime_pages_page_of(pages, RUNTIME_PAGES_ACTION, plugin, id);
    if (page == NULL || !hold_action(pages, page)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    spisor_status status = runtime_pages_go(pages, RUNTIME_PAGES_ACTION, plugin, id);
    return status == SPISOR_OK && page->action->form.field_count == 0 ? submit(pages, page) : status;
}

/* What it came to. */

static spisor_status say_failure(runtime_pages_page *page, const char *failure) {
    const char *parts[] = {FAILED, failure};
    return runtime_pages_say(page, spisor_joined_text(parts, 2), TERMINAL_ROLE_DANGER_TEXT) ? SPISOR_OK
                                                                                           : SPISOR_OUT_OF_MEMORY;
}

static spisor_status say_done(runtime_pages_page *page) {
    const char *said = runtime_json_nonempty_text(page->action->result, "said");
    const char *parts[] = {"Done.", said == NULL ? "" : " ", said == NULL ? "" : said};
    page->action->stage = RUNTIME_PAGES_DONE;
    runtime_pages_form_end(&page->action->form);
    const cJSON *declared = member(member(page->action->description, "actions"), page->action_id);
    int is_begun = runtime_pages_form_start(&page->action->form, page->action->description, declared);
    return runtime_pages_say(page, spisor_joined_text(parts, 3), TERMINAL_ROLE_SUCCESS_TEXT) && is_begun
               ? SPISOR_OK
               : SPISOR_OUT_OF_MEMORY;
}

/** Shows what the action answered: its next question, *asks_on then set, or that it is done. */
static spisor_status take_answer(runtime_pages_page *page, cJSON *answer, int *asks_on) {
    const cJSON *result = member(answer, "result");
    const cJSON *question = runtime_pages_question_of(result);
    if (question != NULL) {
        spisor_status status = runtime_pages_form_ask(&page->action->form, question);
        *asks_on = status == SPISOR_OK;
        return status == SPISOR_REFUSED ? say_failure(page, UNGIVABLE) : status;
    }
    page->action->result = cJSON_DetachItemFromObjectCaseSensitive(answer, "result");
    return say_done(page);
}

/** Has page say too what of its change the run could not take back, NULL for nothing; 0 when memory runs out. */
static int say_kept(runtime_pages_page *page, const char *kept) {
    size_t length = page->said == NULL ? 0 : strlen(page->said);
    int is_sentence = length > 0 && page->said[length - 1] == '.';
    const char *parts[] = {length == 0 ? "" : page->said, length == 0 ? "" : is_sentence ? " But " : ". But ", kept};
    return kept == NULL || runtime_pages_say(page, spisor_joined_text(parts, 3), TERMINAL_ROLE_DANGER_TEXT);
}

spisor_status runtime_pages_settle_action(runtime_pages_page *page) {
    runtime_pages_action *action = page->action;
    runtime_pages_ended ended;
    spisor_status status;
    int asks_on = 0;
    runtime_pages_run_end(page->run, &ended);
    page->run = NULL;
    action->stage = RUNTIME_PAGES_FILLING;
    if (ended.answer == NULL) {
        status = runtime_pages_say_refusal(page, ended.refusal);
    } else if (cJSON_IsTrue(member(ended.answer, "cancelled"))) {
        char *said = spisor_copy_text("Stopped before it finished.");
        status = runtime_pages_say(page, said, TERMINAL_ROLE_WARNING_TEXT) ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
    } else if (runtime_json_text(ended.answer, "failure") != NULL) {
        status = say_failure(page, runtime_json_text(ended.answer, "failure"));
    } else {
        status = take_answer(page, ended.answer, &asks_on);
    }
    if (status == SPISOR_OK && !say_kept(page, runtime_json_text(ended.answer, "kept"))) {
        status = SPISOR_OUT_OF_MEMORY;
    }
    if (!asks_on) {
        forget_yes(action);
    }
    cJSON_Delete(ended.answer);
    cJSON_Delete(ended.refusal);
    return status;
}

/* Painting it. */

/** The field that picks what is ready, its choices the entries' names; 0 when memory runs out. */
static int paint_pick(const terminal_writer *writer, const runtime_pages_form *form, const runtime_pages_field *field) {
    const cJSON *entries = runtime_pages_form_entries(form);
    terminal_choice *choices = spisor_memory_allocate_zeroed((size_t)cJSON_GetArraySize(entries) + 1, sizeof *choices);
    const cJSON *entry;
    size_t count = 0;
    if (choices == NULL) {
        return 0;
    }
    choices[count++] = (terminal_choice){"", "none of these"};
    cJSON_ArrayForEach(entry, entries) {
        choices[count++] = (terminal_choice){runtime_json_text(entry, "id"), runtime_json_text(entry, "label")};
    }
    int is_painted = runtime_pages_paint_field(writer, FIELD_ID, field, choices, count, NULL);
    spisor_memory_release(choices);
    return is_painted;
}

static int paint_fields(const terminal_writer *writer, const runtime_pages_form *form) {
    for (size_t index = 0; index < form->field_count; index++) {
        const runtime_pages_field *field = &form->fields[index];
        if (runtime_pages_form_is_settled(form, field)) {
            continue;
        }
        if (!(runtime_pages_form_picks(form, field) ? paint_pick(writer, form, field)
                                                    : runtime_pages_paint_field(writer, FIELD_ID, field, NULL, 0, NULL))) {
            return 0;
        }
    }
    return 1;
}

/** Tells what the picked entry has to say before anything is given. */
static void tell_entry(const terminal_writer *writer, const cJSON *entry) {
    const cJSON *note;
    const cJSON *link = member(entry, "link");
    cJSON_ArrayForEach(note, member(entry, "notes")) {
        runtime_pages_paint_text(writer, cJSON_GetStringValue(note), TERMINAL_ROLE_TEXT);
    }
    runtime_pages_paint_text(writer, runtime_json_text(link, "label"), TERMINAL_ROLE_TEXT_MUTED);
    runtime_pages_paint_text(writer, runtime_json_text(link, "url"), TERMINAL_ROLE_ACCENT_TEXT);
}

static const char *choice_label(const cJSON *choice) {
    const char *label = runtime_json_nonempty_text(choice, "label");
    const char *value = runtime_json_text(choice, "value");
    return label != NULL ? label : value != NULL ? value : "";
}

static void paint_choice(const terminal_writer *writer, const runtime_pages_form *form, const cJSON *choice, int index) {
    char id[CHOICE_ID_SIZE];
    const char *said = runtime_json_nonempty_text(choice, "said");
    snprintf(id, sizeof id, CHOICE_ID "%d", index);
    if (!runtime_pages_form_takes_several(form)) {
        runtime_pages_row row = {id, choice_label(choice), said, TERMINAL_ROLE_TEXT_MUTED, NULL, "choose"};
        runtime_pages_paint_row(writer, &row);
        return;
    }
    terminal_field field = SPISOR_INIT(terminal_field);
    field.id = id;
    field.label = choice_label(choice);
    field.kind = TERMINAL_KIND_SWITCH;
    field.value = form->marks[index] ? "on" : "off";
    field.help = said;
    writer->field(writer->context, &field);
}

static void paint_choices(const terminal_writer *writer, const runtime_pages_form *form) {
    const cJSON *choice;
    int index = 0;
    if (!runtime_pages_form_takes_several(form)) {
        if (cJSON_GetArraySize(form->choices) > FEW_CHOICES) {
            writer->search(writer->context, "choices");
        }
        runtime_pages_paint_column(writer, "Choice", 0);
        runtime_pages_paint_column(writer, "", 1);
    }
    cJSON_ArrayForEach(choice, form->choices) {
        paint_choice(writer, form, choice, index++);
    }
}

static void tell_about(const terminal_writer *writer, const runtime_pages_form *form) {
    if (form->asked != NULL) {
        runtime_pages_paint_text(writer, form->say, TERMINAL_ROLE_TEXT);
        runtime_pages_paint_text(writer, form->url, TERMINAL_ROLE_ACCENT_TEXT);
        return;
    }
    runtime_pages_paint_text(writer, runtime_json_nonempty_text(form->action, "note"), TERMINAL_ROLE_TEXT);
    runtime_pages_paint_text(writer, runtime_json_text(member(form->action, "ready"), "problem"), TERMINAL_ROLE_WARNING_TEXT);
    tell_entry(writer, runtime_pages_form_entry(form));
}

static int paint_form(const terminal_writer *writer, const runtime_pages_form *form) {
    int picks_one = form->choices != NULL && !runtime_pages_form_takes_several(form);
    tell_about(writer, form);
    if (form->choices != NULL) {
        paint_choices(writer, form);
    }
    if (picks_one) {
        return 1;
    }
    if (!paint_fields(writer, form)) {
        return 0;
    }
    int is_asked = form->asked != NULL;
    runtime_pages_paint_choice(writer, RUN_ID, is_asked ? "Go on" : runtime_pages_action_label(form->action),
                               is_asked ? "go on" : "do it");
    return 1;
}

/** One member of what the action answered as a row that tells; 0 when memory runs out. */
static int paint_answered(const terminal_writer *writer, const char *name, const cJSON *value) {
    char *text = cJSON_IsString(value) ? spisor_copy_text(value->valuestring) : spisor_json_stringify(value);
    runtime_pages_row row = {NULL, name, text, TERMINAL_ROLE_TEXT, NULL, NULL};
    if (text != NULL) {
        runtime_pages_paint_row(writer, &row);
    }
    spisor_memory_release(text);
    return text != NULL;
}

/** One thing the action listed, its id where an action on it has to be told which. */
static void paint_item(const terminal_writer *writer, const cJSON *item) {
    const char *id = runtime_json_text(item, "id");
    const char *label = runtime_json_nonempty_text(item, "label");
    const char *state = runtime_json_text(item, "state");
    const char *said = runtime_json_text(item, "said");
    terminal_cell cells[] = {{id == NULL ? "" : id, TERMINAL_ROLE_TEXT_MUTED},
                             {state == NULL ? "" : state, TERMINAL_ROLE_TEXT},
                             {said == NULL ? "" : said, TERMINAL_ROLE_TEXT_MUTED}};
    terminal_row row = SPISOR_INIT(terminal_row);
    row.label = label != NULL ? label : id == NULL ? "" : id;
    row.cells = cells;
    row.cell_count = sizeof cells / sizeof *cells;
    writer->row(writer->context, &row);
}

static void paint_items(const terminal_writer *writer, const cJSON *items) {
    const cJSON *item;
    if (cJSON_GetArraySize(items) == 0) {
        runtime_pages_paint_text(writer, "It has nothing yet.", TERMINAL_ROLE_TEXT);
        return;
    }
    runtime_pages_paint_column(writer, "Name", 0);
    runtime_pages_paint_column(writer, "Id", 2);
    runtime_pages_paint_column(writer, "State", 0);
    runtime_pages_paint_column(writer, "", 1);
    cJSON_ArrayForEach(item, items) {
        paint_item(writer, item);
    }
}

static int paint_result(const terminal_writer *writer, const cJSON *result) {
    const cJSON *items = member(result, "items");
    const cJSON *value;
    if (cJSON_IsArray(items)) {
        paint_items(writer, items);
        return 1;
    }
    if (result == NULL || cJSON_IsNull(result)) {
        return 1;
    }
    runtime_pages_paint_column(writer, "Answer", 0);
    runtime_pages_paint_column(writer, "", 0);
    if (!cJSON_IsObject(result)) {
        return paint_answered(writer, "Answer", result);
    }
    cJSON_ArrayForEach(value, result) {
        if (strcmp(value->string, "said") != 0 && !paint_answered(writer, value->string, value)) {
            return 0;
        }
    }
    return 1;
}

/** Tells the action that waits for its user, whose page has nothing to show when it takes nothing and the user said no. */
static int tell_filling(const terminal_writer *writer, const runtime_pages_page *page) {
    if (page->action->form.field_count == 0 && page->action->is_refused) {
        writer->back(writer->context);
        return 1;
    }
    return paint_form(writer, &page->action->form);
}

static int tell_stage(const terminal_writer *writer, const runtime_pages_page *page) {
    const runtime_pages_action *action = page->action;
    switch (action->stage) {
    case RUNTIME_PAGES_RUNNING:
        writer->status(writer->context, action->is_stopping ? "Stopping..." : "Working...", TERMINAL_ROLE_ACCENT_TEXT);
        runtime_pages_paint_text(writer, "Leaving this page stops it.", TERMINAL_ROLE_TEXT_MUTED);
        runtime_pages_paint_choice(writer, STOP_ID, "Stop", "stop");
        return 1;
    case RUNTIME_PAGES_DONE:
        return paint_result(writer, action->result);
    case RUNTIME_PAGES_ASKING:
        return 1;
    default:
        return tell_filling(writer, page);
    }
}

spisor_status runtime_pages_tell_action(runtime_pages_handle *pages, runtime_pages_page *page) {
    const terminal_writer *writer = &pages->writer;
    if (!hold_action(pages, page)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    if (page->action == NULL) {
        writer->title(writer->context, page->action_id, "");
        if (pages->session == NULL) {
            runtime_pages_paint_text(writer, pages->unread, TERMINAL_ROLE_DANGER_TEXT);
        } else {
            writer->back(writer->context);
        }
        return SPISOR_OK;
    }
    writer->title(writer->context, runtime_pages_action_label(page->action->form.action), "");
    return tell_stage(writer, page) ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
}

/* What the user does there. */

/** The place of the choice an id names, -1 for none. */
static int choice_at(const runtime_pages_form *form, const char *id) {
    const char *number = runtime_pages_id_after(id, CHOICE_ID);
    int index = number == NULL ? -1 : atoi(number);
    return index < cJSON_GetArraySize(form->choices) ? index : -1;
}

spisor_status runtime_pages_chosen_on_action(runtime_pages_handle *pages, runtime_pages_page *page, const char *row) {
    runtime_pages_action *action = page->action;
    if (action == NULL) {
        return SPISOR_OK;
    }
    if (action->stage == RUNTIME_PAGES_RUNNING && strcmp(row, STOP_ID) == 0) {
        action->is_stopping = 1;
        runtime_pages_run_stop(page->run);
        return SPISOR_OK;
    }
    if (action->stage != RUNTIME_PAGES_FILLING) {
        return SPISOR_OK;
    }
    int choice = choice_at(&action->form, row);
    if (choice >= 0 && !runtime_pages_form_takes_several(&action->form)) {
        runtime_pages_form_pick(&action->form, choice);
        return submit(pages, page);
    }
    return strcmp(row, RUN_ID) == 0 ? submit(pages, page) : SPISOR_OK;
}

spisor_status runtime_pages_filled_on_action(runtime_pages_page *page, const char *id, const char *value) {
    const char *key = runtime_pages_id_after(id, FIELD_ID);
    if (page->action == NULL || page->action->stage != RUNTIME_PAGES_FILLING) {
        return SPISOR_OK;
    }
    runtime_pages_form *form = &page->action->form;
    int choice = choice_at(form, id);
    if (choice >= 0) {
        form->marks[choice] = strcmp(value, "on") == 0;
        return SPISOR_OK;
    }
    runtime_pages_field *field = key == NULL ? NULL : runtime_pages_form_field(form, key);
    if (form->asked == NULL) {
        forget_yes(page->action);
    }
    return field == NULL || runtime_pages_field_hold(field, value) ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
}

/* The question before it. */

/** The line that says what the plugin may reach after a yes, freed; NULL when memory runs out. */
static char *words_of_reach(const runtime_pages_action *action, const char *name) {
    int adds = cJSON_IsTrue(member(action->reach, "adds"));
    const char *parts[] = {name, adds ? " may then reach " : " may then no longer reach ", reach_of(action),
                           adds ? ", and what you give it for that goes there." : "."};
    return spisor_joined_text(parts, 4);
}

static int paint_question(const runtime_pages_handle *pages, const runtime_pages_page *asked) {
    const terminal_writer *writer = &pages->writer;
    const runtime_pages_action *action = asked->action;
    const char *label = runtime_pages_action_label(action->form.action);
    const char *own_parts[] = {label, "?"};
    const char *yes_parts[] = {"Yes: ", label};
    const char *question = question_of(action);
    char *own = spisor_joined_text(own_parts, 2);
    char *yes = spisor_joined_text(yes_parts, 2);
    char *reach = reach_of(action) == NULL
                      ? NULL
                      : words_of_reach(action, runtime_pages_plugin_name(pages, asked->plugin));
    int is_made = own != NULL && yes != NULL && (reach_of(action) == NULL || reach != NULL);
    if (is_made) {
        const char *tone = runtime_json_text(action->form.action, "tone");
        int is_danger = tone != NULL && strcmp(tone, "danger") == 0;
        runtime_pages_paint_text(writer, question == NULL ? own : question,
                   is_danger ? TERMINAL_ROLE_DANGER_TEXT : TERMINAL_ROLE_TEXT);
        runtime_pages_paint_text(writer, reach, TERMINAL_ROLE_WARNING_TEXT);
        runtime_pages_paint_choice(writer, NO_ID, "No, leave it", "leave it");
        runtime_pages_paint_choice(writer, YES_ID, yes, "do it");
    }
    spisor_memory_release(reach);
    spisor_memory_release(yes);
    spisor_memory_release(own);
    return is_made;
}

/** The page whose action the question is about, NULL where none waits for its answer. */
static runtime_pages_page *asked_page(const runtime_pages_handle *pages, const runtime_pages_page *question) {
    runtime_pages_page *page = runtime_pages_open_page(pages, RUNTIME_PAGES_ACTION, question->plugin, question->action_id);
    return page != NULL && page->action != NULL && page->action->stage == RUNTIME_PAGES_ASKING ? page : NULL;
}

spisor_status runtime_pages_tell_agree(runtime_pages_handle *pages, const runtime_pages_page *page) {
    const terminal_writer *writer = &pages->writer;
    const runtime_pages_page *asked = asked_page(pages, page);
    writer->title(writer->context, "Are you sure?", "");
    if (asked == NULL) {
        writer->back(writer->context);
        return SPISOR_OK;
    }
    return paint_question(pages, asked) ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
}

/** Keeps that the user agreed to all the question said; 0 when memory runs out. */
static int agree(runtime_pages_action *action) {
    const char *reach = reach_of(action);
    spisor_memory_release(action->approved);
    action->approved = reach == NULL ? NULL : spisor_copy_text(reach);
    action->is_agreed = 1;
    return reach == NULL || action->approved != NULL;
}

spisor_status runtime_pages_chosen_on_agree(runtime_pages_handle *pages, runtime_pages_page *page, const char *row) {
    const terminal_writer *writer = &pages->writer;
    runtime_pages_page *asked = asked_page(pages, page);
    if (asked == NULL || (strcmp(row, NO_ID) != 0 && strcmp(row, YES_ID) != 0)) {
        return SPISOR_OK;
    }
    writer->back(writer->context);
    if (strcmp(row, NO_ID) == 0) {
        runtime_pages_left_agree(pages, page);
        return SPISOR_OK;
    }
    page->is_answered = 1;
    if (!agree(asked->action)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    return submit(pages, asked);
}

void runtime_pages_left_agree(const runtime_pages_handle *pages, const runtime_pages_page *page) {
    runtime_pages_page *asked = page->is_answered ? NULL : asked_page(pages, page);
    if (asked != NULL) {
        asked->action->stage = RUNTIME_PAGES_FILLING;
        asked->action->is_refused = 1;
    }
}
