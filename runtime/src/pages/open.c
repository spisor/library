#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "runtime/pages.h"

#include <string.h>

#include "config.h"
#include "definition_support.h"
#include "json_members.h"
#include "json_service.h"
#include "pages/pages.h"
#include "pages/offer.h"
#include "pages/paint.h"
#include "pages/untold.h"
#include "pause.h"
#include "places.h"
#include "spisor/allocation.h"
#include "spisor/definition.h"
#include "text_builder.h"
#include "text_copy.h"
#include "ui_session.h"

#define HEADER "include/runtime/pages.h"
#define ARGUMENT_SHAPE SPISOR_SHAPE_THROUGH(runtime_pages_open_argument, host_id)
#define WRITER_SHAPE SPISOR_SHAPE_THROUGH(terminal_writer, stand)
#define QUESTION_SHAPE SPISOR_SHAPE_THROUGH(runtime_pages_question, note_count)
#define NOTE_SHAPE SPISOR_SHAPE_THROUGH(runtime_pages_note, role)
#define PLUGINS_NAME "plugins"
#define SLASH_CODE "%2F"
#define PERCENT_CODE "%25"
#define CODE_LENGTH 3
#define CLOSING_PAUSE_MILLISECONDS 20
#define NO_ROOM "It could not be started or its answer read: memory or threads ran out. Close other programs and try again."

/** What a page's name begins with below the prefix, by its runtime_pages_kind; the page of all plugins is the word alone. */
static const char *const KIND_NAMES[] = {NULL, PLUGINS_NAME, "plugin/", "switch/", "take/", "action/", "agree/"};

char *runtime_pages_words_of(const cJSON *refusal) {
    const char *parts[] = {runtime_json_text(refusal, "message"), "; ", runtime_json_text(refusal, "fix")};
    return refusal == NULL ? NULL : spisor_joined_text(parts, 3);
}

int runtime_pages_say(runtime_pages_page *page, char *said, uint32_t role) {
    spisor_memory_release(page->said);
    page->said = said;
    page->said_role = role;
    return said != NULL;
}

spisor_status runtime_pages_say_refusal(runtime_pages_page *page, const cJSON *refusal) {
    char *said = refusal == NULL ? spisor_copy_text(NO_ROOM) : runtime_pages_words_of(refusal);
    return runtime_pages_say(page, said, TERMINAL_ROLE_DANGER_TEXT) ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
}

void runtime_pages_go_back(runtime_pages_handle *pages) {
    pages->hides_news = 1;
    pages->writer.back(pages->writer.context);
}

void runtime_pages_say_waiting(runtime_pages_handle *pages, const char *waits_for) {
    pages->hides_news = 1;
    pages->writer.status(pages->writer.context, waits_for, TERMINAL_ROLE_ACCENT_TEXT);
}

/* The session. */

/** Sets why the settings of the session's home cannot be told for sure; 0 when memory runs out. */
static int read_doubt(runtime_pages_handle *pages) {
    cJSON *refusal = NULL;
    cJSON *settings = runtime_sure_ecosystem_settings(runtime_json_text(pages->session, "home"),
                                                      runtime_json_text(pages->places, "portable"), &refusal);
    int is_sure = settings != NULL;
    cJSON_Delete(settings);
    pages->doubt = is_sure ? NULL : runtime_pages_words_of(refusal);
    cJSON_Delete(refusal);
    return is_sure || pages->doubt != NULL;
}

static void forget_session(runtime_pages_handle *pages) {
    cJSON_Delete(pages->session);
    spisor_memory_release(pages->unread);
    spisor_memory_release(pages->doubt);
    pages->session = NULL;
    pages->unread = NULL;
    pages->doubt = NULL;
}

spisor_status runtime_pages_read_session(runtime_pages_handle *pages) {
    cJSON *refusal = NULL;
    forget_session(pages);
    pages->session = runtime_ui_session(pages->places, pages->host_id, &refusal);
    if (pages->session != NULL) {
        return read_doubt(pages) ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
    }
    pages->unread = runtime_pages_words_of(refusal);
    cJSON_Delete(refusal);
    return pages->unread == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
}

const cJSON *runtime_pages_row_of(const runtime_pages_handle *pages, const char *rows, const char *id) {
    const cJSON *row;
    cJSON_ArrayForEach(row, cJSON_GetObjectItemCaseSensitive(pages->session, rows)) {
        const char *row_id = runtime_json_text(row, "id");
        if (row_id != NULL && strcmp(row_id, id) == 0) {
            return row;
        }
    }
    return NULL;
}

/** @implNote Found by its place, since a description says the plugin's own id and only `plugins` what the catalog calls it. */
const cJSON *runtime_pages_description(const runtime_pages_handle *pages, const char *plugin) {
    const cJSON *description = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(pages->session, "descriptions"), 0);
    const cJSON *row;
    cJSON_ArrayForEach(row, cJSON_GetObjectItemCaseSensitive(pages->session, "plugins")) {
        if (strcmp(runtime_json_text(row, "id"), plugin) == 0) {
            return description;
        }
        description = description == NULL ? NULL : description->next;
    }
    return NULL;
}

const cJSON *runtime_pages_problem_of(const runtime_pages_handle *pages, const char *plugin) {
    const cJSON *problem;
    cJSON_ArrayForEach(problem, cJSON_GetObjectItemCaseSensitive(pages->session, "problems")) {
        if (!runtime_ui_is_catalog_problem(problem) && strcmp(runtime_json_text(problem, "id"), plugin) == 0) {
            return problem;
        }
    }
    return NULL;
}

const char *runtime_pages_plugin_name(const runtime_pages_handle *pages, const char *plugin) {
    const cJSON *const rows[] = {runtime_pages_description(pages, plugin), runtime_pages_row_of(pages, "detected", plugin),
                                 runtime_pages_row_of(pages, "available", plugin),
                                 runtime_pages_problem_of(pages, plugin)};
    for (size_t index = 0; index < sizeof rows / sizeof *rows; index++) {
        const char *name = runtime_json_nonempty_text(rows[index], "displayName");
        if (name != NULL) {
            return name;
        }
    }
    return plugin;
}

/* Names and open pages. */

/** The plugin with each slash in it told apart from the one before an action, freed; NULL when memory runs out. */
static char *escaped_plugin(const char *plugin) {
    char *escaped = spisor_memory_allocate(3 * strlen(plugin) + 1);
    char *end = escaped;
    if (escaped == NULL) {
        return NULL;
    }
    for (; *plugin != '\0'; plugin++) {
        const char *code = *plugin == '/' ? SLASH_CODE : *plugin == '%' ? PERCENT_CODE : NULL;
        if (code == NULL) {
            *end++ = *plugin;
        } else {
            memcpy(end, code, CODE_LENGTH);
            end += CODE_LENGTH;
        }
    }
    *end = '\0';
    return escaped;
}

/** Takes escaped_plugin's codes back in place. */
static void unescape_plugin(char *plugin) {
    char *end = plugin;
    while (*plugin != '\0') {
        int is_slash = strncmp(plugin, SLASH_CODE, CODE_LENGTH) == 0;
        int is_code = is_slash || strncmp(plugin, PERCENT_CODE, CODE_LENGTH) == 0;
        *end++ = is_slash ? '/' : *plugin;
        plugin += is_code ? CODE_LENGTH : 1;
    }
    *end = '\0';
}

char *runtime_pages_name_of(const runtime_pages_handle *pages, runtime_pages_kind kind, const char *plugin,
                            const char *action) {
    char *escaped = action == NULL ? NULL : escaped_plugin(plugin);
    const char *parts[] = {pages->prefix, KIND_NAMES[kind], escaped != NULL ? escaped : plugin, "/", action};
    char *name = action != NULL && escaped == NULL
                     ? NULL
                     : spisor_joined_text(parts, plugin == NULL ? 2 : action == NULL ? 3 : 5);
    spisor_memory_release(escaped);
    return name;
}

spisor_status runtime_pages_go(const runtime_pages_handle *pages, runtime_pages_kind kind, const char *plugin,
                               const char *action) {
    char *name = runtime_pages_name_of(pages, kind, plugin, action);
    if (name == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    pages->writer.go(pages->writer.context, name);
    spisor_memory_release(name);
    return SPISOR_OK;
}

static int is_same(const char *left, const char *right) {
    return left == NULL || right == NULL ? left == right : strcmp(left, right) == 0;
}

runtime_pages_page *runtime_pages_open_page(const runtime_pages_handle *pages, runtime_pages_kind kind,
                                            const char *plugin, const char *action) {
    runtime_pages_page *page = pages->pages;
    while (page != NULL &&
           !(page->kind == kind && is_same(page->plugin, plugin) && is_same(page->action_id, action))) {
        page = page->next;
    }
    return page;
}

/** Waits for left's run and takes in what it came to. */
static spisor_status settle_left_run(runtime_pages_handle *pages, const runtime_pages_left_run *left) {
    runtime_pages_ended came_to;
    runtime_pages_end_run(pages, left->run, &came_to);
    return runtime_pages_settle_left(pages, left, &came_to);
}

static void free_left_run(runtime_pages_left_run *left) {
    runtime_pages_settings_free(left->settings);
    spisor_memory_release(left->plugin);
    spisor_memory_release(left);
}

int runtime_pages_keep_run(runtime_pages_handle *pages, runtime_pages_run *run, char *plugin, runtime_pages_taking taking,
                           runtime_pages_settings *settings) {
    const runtime_pages_left_run now = {pages->left_runs, plugin, taking, settings, run};
    runtime_pages_left_run *left = spisor_memory_allocate(sizeof *left);
    if (left == NULL) {
        settle_left_run(pages, &now);
        runtime_pages_settings_free(settings);
        spisor_memory_release(plugin);
        return 0;
    }
    *left = now;
    pages->left_runs = left;
    return 1;
}

int runtime_pages_is_written(runtime_pages_taking taking) {
    return taking == RUNTIME_PAGES_TAKING_SWITCH_ON || taking == RUNTIME_PAGES_TAKING_SWITCH_OFF ||
           taking == RUNTIME_PAGES_TAKING_SAVE;
}

/** Has what page waits for go on without it, stopped where that may be; 0 when memory runs out. */
static int leave_run(runtime_pages_handle *pages, runtime_pages_page *page) {
    int is_saving = page->taking == RUNTIME_PAGES_TAKING_SAVE;
    if (page->run == NULL) {
        return 1;
    }
    if (!runtime_pages_is_written(page->taking)) {
        runtime_pages_run_stop(page->run);
    }
    int is_kept = runtime_pages_keep_run(pages, page->run, page->plugin, page->taking, is_saving ? page->settings : NULL);
    page->run = NULL;
    page->plugin = NULL;
    page->settings = is_saving ? NULL : page->settings;
    return is_kept;
}

static void free_page(runtime_pages_handle *pages, runtime_pages_page *page) {
    runtime_pages_free_action(page->action);
    runtime_pages_drop_offer(pages, page->offer);
    runtime_pages_settings_free(page->settings);
    spisor_memory_release(page->plugin);
    spisor_memory_release(page->action_id);
    spisor_memory_release(page->said);
    spisor_memory_release(page);
}

static int copy_part(const char *part, char **copy) {
    *copy = part == NULL ? NULL : spisor_copy_text(part);
    return part == NULL || *copy != NULL;
}

runtime_pages_page *runtime_pages_page_of(runtime_pages_handle *pages, runtime_pages_kind kind, const char *plugin,
                                          const char *action) {
    runtime_pages_page *page = runtime_pages_open_page(pages, kind, plugin, action);
    if (page != NULL) {
        return page;
    }
    page = spisor_memory_allocate_zeroed(1, sizeof *page);
    if (page == NULL) {
        return NULL;
    }
    page->kind = kind;
    if (!copy_part(plugin, &page->plugin) || !copy_part(action, &page->action_id)) {
        free_page(pages, page);
        return NULL;
    }
    page->next = pages->pages;
    pages->pages = page;
    return page;
}

static spisor_status leave_page(runtime_pages_handle *pages, runtime_pages_page *left) {
    runtime_pages_page **link = &pages->pages;
    while (*link != NULL && *link != left) {
        link = &(*link)->next;
    }
    if (*link == NULL) {
        return SPISOR_OK;
    }
    if (left->kind == RUNTIME_PAGES_AGREE) {
        runtime_pages_left_agree(pages, left);
    } else if (left->kind == RUNTIME_PAGES_TAKE) {
        runtime_pages_left_take(pages, left);
    }
    *link = left->next;
    int is_left = leave_run(pages, left);
    free_page(pages, left);
    return is_left ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
}

/* What the terminal tells. */

/** What a name stands for, its `plugin` and `action` in one text of their own, `names`. */
typedef struct named_page {
    runtime_pages_kind kind;
    char *names;
    const char *plugin;
    const char *action;
} named_page;

static int is_of_action(runtime_pages_kind kind) {
    return kind == RUNTIME_PAGES_ACTION || kind == RUNTIME_PAGES_AGREE;
}

/** Splits what stands behind the kind into plugin and action; 0 when memory runs out, a name short of them of no kind. */
static int read_names(named_page *named, const char *names) {
    named->names = spisor_copy_text(names);
    if (named->names == NULL) {
        return 0;
    }
    char *slash = strchr(named->names, '/');
    named->plugin = named->names;
    if (is_of_action(named->kind) && slash != NULL) {
        *slash = '\0';
        named->action = slash + 1;
        unescape_plugin(named->names);
    }
    if (named->plugin[0] == '\0' || (is_of_action(named->kind) && named->action == NULL)) {
        named->kind = RUNTIME_PAGES_NONE;
    }
    return 1;
}

static int read_name(const runtime_pages_handle *pages, const char *name, named_page *named) {
    size_t length = strlen(pages->prefix);
    const char *below = strncmp(name, pages->prefix, length) == 0 ? name + length : "";
    memset(named, 0, sizeof *named);
    if (strcmp(below, PLUGINS_NAME) == 0) {
        named->kind = RUNTIME_PAGES_PLUGINS;
        return 1;
    }
    for (int kind = RUNTIME_PAGES_PLUGIN; kind <= RUNTIME_PAGES_AGREE; kind++) {
        size_t kind_length = strlen(KIND_NAMES[kind]);
        if (strncmp(below, KIND_NAMES[kind], kind_length) == 0) {
            named->kind = (runtime_pages_kind)kind;
            return read_names(named, below + kind_length);
        }
    }
    return 1;
}

/** Waits for every left run and takes in what it came to. */
static void finish_left_runs(runtime_pages_handle *pages) {
    while (pages->left_runs != NULL) {
        runtime_pages_left_run *left = pages->left_runs;
        pages->left_runs = left->next;
        settle_left_run(pages, left);
        free_left_run(left);
    }
}

/** Takes in each left run that is over, *ended set when there was one. */
static spisor_status end_left_runs(runtime_pages_handle *pages, int *ended) {
    runtime_pages_left_run **link = &pages->left_runs;
    spisor_status status = SPISOR_OK;
    while (*link != NULL && status == SPISOR_OK) {
        runtime_pages_left_run *left = *link;
        if (!runtime_pages_run_is_over(left->run)) {
            link = &left->next;
            continue;
        }
        *link = left->next;
        status = settle_left_run(pages, left);
        free_left_run(left);
        *ended = 1;
    }
    return status;
}

/** Has the page read its settings anew, unless that would drop what the user typed or a run is at them. */
static void forget_settings(runtime_pages_page *page) {
    if (page->settings != NULL && page->taking != RUNTIME_PAGES_TAKING_SAVE &&
        !runtime_pages_settings_are_edited(page->settings)) {
        runtime_pages_settings_free(page->settings);
        page->settings = NULL;
    }
}

/** Reads anew what an action that ended may have changed, which is anything. */
static spisor_status read_anew(runtime_pages_handle *pages) {
    for (runtime_pages_page *page = pages->pages; page != NULL; page = page->next) {
        forget_settings(page);
    }
    return runtime_pages_read_session(pages);
}

/**
 * Takes in every run that ended and reads anew where one did.
 *
 * @implNote A save that ended reads nothing anew, as one that did not have to wait: the page still tells what was saved.
 */
static spisor_status settle_runs(runtime_pages_handle *pages) {
    int ended = 0;
    runtime_pages_page *page;
    spisor_status left = end_left_runs(pages, &ended);
    if (left != SPISOR_OK) {
        return left;
    }
    for (page = pages->pages; page != NULL; page = page->next) {
        if (page->run == NULL || !runtime_pages_run_is_over(page->run)) {
            continue;
        }
        int is_save = page->taking == RUNTIME_PAGES_TAKING_SAVE;
        spisor_status status = page->kind == RUNTIME_PAGES_ACTION ? runtime_pages_settle_action(page)
                                                                  : runtime_pages_settle_taking(pages, page);
        if (status != SPISOR_OK) {
            return status;
        }
        ended = ended || !is_save;
    }
    return ended ? read_anew(pages) : SPISOR_OK;
}

static spisor_status tell_page(runtime_pages_handle *pages, runtime_pages_page *page) {
    switch (page->kind) {
    case RUNTIME_PAGES_PLUGINS:
        return runtime_pages_tell_plugins(pages);
    case RUNTIME_PAGES_PLUGIN:
        return runtime_pages_tell_plugin(pages, page);
    case RUNTIME_PAGES_SWITCH:
        return runtime_pages_tell_switch(pages, page);
    case RUNTIME_PAGES_TAKE:
        return runtime_pages_tell_take(pages, page);
    case RUNTIME_PAGES_ACTION:
        return runtime_pages_tell_action(pages, page);
    default:
        return runtime_pages_tell_agree(pages, page);
    }
}

static spisor_status take_untold(runtime_pages_handle *pages) {
    if (pages->is_untold_taken) {
        return SPISOR_OK;
    }
    spisor_status status =
        runtime_pages_take_untold(runtime_json_text(pages->places, "state"), pages->host_id, pages->news);
    pages->is_untold_taken = status == SPISOR_OK;
    return status;
}

/** Has page say, below what it says itself, what came of runs whose page was left, before the pages were opened too. */
static spisor_status hand_news(runtime_pages_handle *pages, runtime_pages_page *page) {
    spisor_status status = take_untold(pages);
    if (status != SPISOR_OK || cJSON_GetArraySize(pages->news) == 0) {
        return status;
    }
    uint32_t role = page->said_role;
    char *said = runtime_pages_words_of_news(pages->news, page->said, &role);
    if (said == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    runtime_pages_say(page, said, role);
    while (cJSON_GetArraySize(pages->news) > 0) {
        cJSON_DeleteItemFromArray(pages->news, 0);
    }
    return SPISOR_OK;
}

/** Tells beneath page what it says itself and the news, which wait while it does not stay or says there what it waits for. */
static spisor_status tell_beneath(runtime_pages_handle *pages, runtime_pages_page *page) {
    spisor_status status = pages->hides_news ? SPISOR_OK : hand_news(pages, page);
    if (status == SPISOR_OK && !pages->hides_news && page->said != NULL) {
        pages->writer.status(pages->writer.context, page->said, page->said_role);
    }
    return status;
}

/** Tells the page, begun now when it is not open yet, for which the session is read anew. */
static spisor_status tell_named(runtime_pages_handle *pages, const named_page *named) {
    int is_new = runtime_pages_open_page(pages, named->kind, named->plugin, named->action) == NULL;
    runtime_pages_page *page = runtime_pages_page_of(pages, named->kind, named->plugin, named->action);
    spisor_status status = page == NULL ? SPISOR_OUT_OF_MEMORY : settle_runs(pages);
    if (status == SPISOR_OK && (is_new || pages->session == NULL)) {
        status = runtime_pages_read_session(pages);
    }
    pages->hides_news = 0;
    if (status == SPISOR_OK) {
        status = tell_page(pages, page);
    }
    return status == SPISOR_OK ? tell_beneath(pages, page) : status;
}

static spisor_status tell(void *context, const char *name) {
    runtime_pages_handle *pages = context;
    named_page named;
    if (!read_name(pages, name, &named)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    spisor_status status = SPISOR_OK;
    if (named.kind == RUNTIME_PAGES_NONE) {
        pages->writer.back(pages->writer.context);
    } else {
        status = tell_named(pages, &named);
    }
    spisor_memory_release(named.names);
    return status;
}

/** The open page of the name in *page, NULL for none. */
static spisor_status find_page(runtime_pages_handle *pages, const char *name, runtime_pages_page **page) {
    named_page named;
    if (!read_name(pages, name, &named)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    *page = runtime_pages_open_page(pages, named.kind, named.plugin, named.action);
    spisor_memory_release(named.names);
    return SPISOR_OK;
}

static spisor_status choose_on(runtime_pages_handle *pages, runtime_pages_page *page, const char *row) {
    switch (page->kind) {
    case RUNTIME_PAGES_PLUGIN:
        return runtime_pages_chosen_on_plugin(pages, page, row);
    case RUNTIME_PAGES_SWITCH:
        return runtime_pages_chosen_on_switch(pages, page, row);
    case RUNTIME_PAGES_TAKE:
        return runtime_pages_chosen_on_take(pages, page, row);
    case RUNTIME_PAGES_ACTION:
        return runtime_pages_chosen_on_action(pages, page, row);
    default:
        return runtime_pages_chosen_on_agree(pages, page, row);
    }
}

static spisor_status chosen(void *context, const char *name, const char *row, const char *key) {
    runtime_pages_handle *pages = context;
    runtime_pages_page *page = NULL;
    spisor_status status = find_page(pages, name, &page);
    if (status != SPISOR_OK || page == NULL) {
        return status;
    }
    if (page->kind != RUNTIME_PAGES_PLUGINS && strcmp(key, RUNTIME_PAGES_ENTER) != 0) {
        return SPISOR_OK;
    }
    spisor_memory_release(page->said);
    page->said = NULL;
    return page->kind == RUNTIME_PAGES_PLUGINS ? runtime_pages_chosen_on_plugins(pages, row, key)
                                               : choose_on(pages, page, row);
}

static spisor_status filled(void *context, const char *name, const char *field, const char *value) {
    runtime_pages_page *page = NULL;
    spisor_status status = find_page(context, name, &page);
    if (status != SPISOR_OK || page == NULL) {
        return status;
    }
    if (page->kind == RUNTIME_PAGES_PLUGIN) {
        return runtime_pages_filled_on_plugin(page, field, value);
    }
    return page->kind == RUNTIME_PAGES_ACTION ? runtime_pages_filled_on_action(page, field, value) : SPISOR_OK;
}

static spisor_status left(void *context, const char *name) {
    runtime_pages_page *page = NULL;
    spisor_status status = find_page(context, name, &page);
    return status != SPISOR_OK || page == NULL ? status : leave_page(context, page);
}

static spisor_status draw(void *context, const char *name, const char *area, uint32_t columns, uint32_t lines) {
    (void)context;
    (void)name;
    (void)area;
    (void)columns;
    (void)lines;
    return SPISOR_OK;
}

/* The definition. */

static int has_whole_writer(const terminal_writer *writer) {
    return writer != NULL && spisor_has_shape(writer->size, WRITER_SHAPE);
}

static spisor_status check_argument(const runtime_pages_open_argument *argument, spisor_refusal *refusal) {
    if (!has_whole_writer(argument->writer)) {
        return runtime_refuse_member(refusal, "writer", HEADER);
    }
    if (argument->prefix == NULL) {
        return runtime_refuse_member(refusal, "prefix", HEADER);
    }
    if (!runtime_is_environment(argument->environment, argument->environment_count)) {
        return runtime_refuse_environment(refusal);
    }
    return runtime_check_host_id(refusal, argument->host_id, HEADER);
}

static int is_writing(const runtime_pages_handle *pages) {
    const runtime_pages_left_run *left = pages->left_runs;
    while (left != NULL && (!runtime_pages_is_written(left->taking) || runtime_pages_run_is_over(left->run))) {
        left = left->next;
    }
    return left != NULL;
}

/** Gives what is written to the settings until closing is over, and stops it then. */
static void finish_writing(runtime_pages_handle *pages) {
    while (is_writing(pages) && runtime_may_wait(pages->closing)) {
        runtime_pause_milliseconds(CLOSING_PAUSE_MILLISECONDS);
    }
    for (runtime_pages_left_run *left = pages->left_runs; left != NULL; left = left->next) {
        runtime_pages_run_stop(left->run);
    }
}

/** @implNote What cannot be written now is lost: the program is about to end, and there is nobody left to tell. */
static void keep_untold(const runtime_pages_handle *pages) {
    if (cJSON_GetArraySize(pages->news) > 0) {
        runtime_pages_keep_untold(runtime_json_text(pages->places, "state"), pages->host_id, pages->news);
    }
}

static void close_pages(void *context, runtime_pages_handle *pages) {
    (void)context;
    if (pages == NULL) {
        return;
    }
    const runtime_lock_wait closing = runtime_wait_for_locks(NULL);
    pages->closing = &closing;
    for (runtime_pages_page *page = pages->pages; page != NULL; page = page->next) {
        if (page->run != NULL && !runtime_pages_is_written(page->taking)) {
            runtime_pages_run_stop(page->run);
        }
    }
    while (pages->pages != NULL) {
        leave_page(pages, pages->pages);
    }
    finish_writing(pages);
    finish_left_runs(pages);
    runtime_pages_take_back_owed(pages);
    keep_untold(pages);
    cJSON_Delete(pages->owed);
    cJSON_Delete(pages->news);
    forget_session(pages);
    cJSON_Delete(pages->environment);
    cJSON_Delete(pages->places);
    spisor_memory_release(pages->prefix);
    spisor_memory_release(pages->host_id);
    spisor_memory_release(pages);
}

static void fill_program(runtime_pages_handle *pages) {
    terminal_program program = {(uint32_t)sizeof program, pages, tell, chosen, filled, left, draw};
    pages->program = program;
}

/** Copies what the pages keep of the argument, and resolves its places. */
static spisor_status take_argument(runtime_pages_handle *pages, const runtime_pages_open_argument *argument,
                                   spisor_refusal *refusal) {
    size_t writer_size = argument->writer->size < sizeof pages->writer ? argument->writer->size : sizeof pages->writer;
    cJSON *refused = NULL;
    memcpy(&pages->writer, argument->writer, writer_size);
    pages->prefix = spisor_copy_text(argument->prefix);
    pages->host_id = spisor_copy_text(argument->host_id);
    pages->owed = cJSON_CreateArray();
    pages->news = cJSON_CreateArray();
    if (pages->prefix == NULL || pages->host_id == NULL || pages->owed == NULL || pages->news == NULL ||
        runtime_environment_json(argument->environment, argument->environment_count, &pages->environment) != SPISOR_OK) {
        return SPISOR_OUT_OF_MEMORY;
    }
    pages->places = runtime_places_of_environment(pages->environment, &refused);
    if (pages->places == NULL) {
        return runtime_refuse_json(refusal, refused);
    }
    pages->place = (runtime_pages_run_place){pages->environment, pages->places, pages->host_id, &pages->writer};
    fill_program(pages);
    return SPISOR_OK;
}

static spisor_status open_pages(void *context, const runtime_pages_open_argument *argument, runtime_pages_handle **pages,
                                const terminal_program **program, spisor_refusal *refusal) {
    (void)context;
    if (argument == NULL || !spisor_has_shape(argument->size, ARGUMENT_SHAPE) || pages == NULL || program == NULL) {
        return spisor_refuse_shape(refusal, "pages' open");
    }
    spisor_status status = check_argument(argument, refusal);
    if (status != SPISOR_OK) {
        return status;
    }
    runtime_pages_handle *opened = spisor_memory_allocate_zeroed(1, sizeof *opened);
    status = opened == NULL ? SPISOR_OUT_OF_MEMORY : take_argument(opened, argument, refusal);
    if (status != SPISOR_OK) {
        close_pages(NULL, opened);
        return status;
    }
    *pages = opened;
    *program = &opened->program;
    return SPISOR_OK;
}

/* A page of the caller's own that asks. */

static spisor_status check_question(const terminal_writer *writer, const runtime_pages_question *question,
                                    spisor_refusal *refusal) {
    if (!has_whole_writer(writer)) {
        return runtime_refuse_member(refusal, "writer", HEADER);
    }
    if (question->question == NULL) {
        return runtime_refuse_member(refusal, "question", HEADER);
    }
    if (question->note_count > 0 && question->notes == NULL) {
        return runtime_refuse_member(refusal, "notes", HEADER);
    }
    for (size_t index = 0; index < question->note_count; index++) {
        const runtime_pages_note *note = runtime_pages_note_at(question, index);
        if (note->size != question->notes->size || !spisor_has_shape(note->size, NOTE_SHAPE)) {
            return spisor_refuse_shape(refusal, "a note of pages' ask");
        }
        if (note->text == NULL) {
            return runtime_refuse_member(refusal, "text", HEADER);
        }
    }
    return SPISOR_OK;
}

static spisor_status ask(void *context, const terminal_writer *writer, const runtime_pages_question *question,
                         spisor_refusal *refusal) {
    (void)context;
    if (question == NULL || !spisor_has_shape(question->size, QUESTION_SHAPE)) {
        return spisor_refuse_shape(refusal, "pages' ask");
    }
    spisor_status status = check_question(writer, question, refusal);
    if (status == SPISOR_OK) {
        runtime_pages_paint_question(writer, question);
    }
    return status;
}

static spisor_status offer_answers(void *context, const terminal_writer *writer, const char *no, const char *yes,
                                   spisor_refusal *refusal) {
    (void)context;
    if (!has_whole_writer(writer)) {
        return runtime_refuse_member(refusal, "writer", HEADER);
    }
    if (no == NULL || yes == NULL) {
        return runtime_refuse_member(refusal, no == NULL ? "no" : "yes", HEADER);
    }
    return runtime_pages_paint_answers(writer, no, yes) ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
}

static spisor_status read_answer(void *context, const char *row, const char *key, uint32_t *answer) {
    (void)context;
    if (row == NULL || key == NULL || answer == NULL) {
        return SPISOR_MALFORMED;
    }
    int is_enter = strcmp(key, RUNTIME_PAGES_ENTER) == 0;
    *answer = (uint32_t)(is_enter ? runtime_pages_answer_of(row) : RUNTIME_PAGES_ANSWER_NONE);
    return SPISOR_OK;
}

static const runtime_pages_definition definition = {
    (uint32_t)sizeof(runtime_pages_definition), NULL, open_pages, close_pages, ask, offer_answers, read_answer,
    spisor_release_refusal,
};

const void *runtime_pages_definition_of(void) {
    return &definition;
}
