#include "pages/pages.h"

#include <string.h>

#include "json_members.h"
#include "pages/paint.h"
#include "spisor/allocation.h"
#include "text_builder.h"
#include "ui_session.h"

#define PLUGIN_ID "plugin/"
/** @implNote Three keys, though a row has one of them at a time: pressed twice, one never undoes what it just did. */
#define SWITCH_ON_KEY "o"
#define SWITCH_OFF_KEY "f"
#define INSTALL_KEY "i"
/** How many rows are read at one glance, above which they can be searched. */
#define FEW_ROWS 12

typedef struct plugin_row {
    const char *id;
    const char *version;
    const char *state;
    uint32_t role;
    char *about;
} plugin_row;

static void paint_columns(const terminal_writer *writer) {
    runtime_pages_paint_column(writer, "Plugin", 0);
    runtime_pages_paint_column(writer, "Version", 1);
    runtime_pages_paint_column(writer, "State", 0);
}

static int is_on(const runtime_pages_handle *pages, const char *plugin) {
    return runtime_pages_row_of(pages, "plugins", plugin) != NULL || runtime_pages_problem_of(pages, plugin) != NULL;
}

/** What can be done with the plugin right from its row, each after a question. */
static terminal_key key_of(const runtime_pages_handle *pages, const char *plugin) {
    if (is_on(pages, plugin)) {
        return (terminal_key){SWITCH_OFF_KEY, "switch off"};
    }
    return runtime_pages_row_of(pages, "detected", plugin) != NULL ? (terminal_key){SWITCH_ON_KEY, "switch on"}
                                                                   : (terminal_key){INSTALL_KEY, "install"};
}

/** Paints the plugin, what `about` holds freed; 0 when memory runs out. */
static int paint_plugin(const runtime_pages_handle *pages, const plugin_row *plugin) {
    const terminal_writer *writer = &pages->writer;
    char *id = runtime_pages_id(PLUGIN_ID, plugin->id);
    terminal_cell cells[2] = {{plugin->version == NULL ? "" : plugin->version, TERMINAL_ROLE_TEXT_MUTED},
                              {plugin->state, plugin->role}};
    const terminal_key keys[] = {{RUNTIME_PAGES_ENTER, "open"}, key_of(pages, plugin->id)};
    terminal_row row = SPISOR_INIT(terminal_row);
    row.id = id;
    row.label = runtime_pages_plugin_name(pages, plugin->id);
    row.cells = cells;
    row.cell_count = 2;
    row.about = plugin->about;
    row.keys = keys;
    row.key_count = 2;
    if (id != NULL) {
        writer->row(writer->context, &row);
    }
    spisor_memory_release(plugin->about);
    spisor_memory_release(id);
    return id != NULL;
}

static char *words_of_problem(const cJSON *problem) {
    const char *parts[] = {runtime_json_text(problem, "detail"), "; ", runtime_json_text(problem, "fix")};
    return spisor_joined_text(parts, 3);
}

static int paint_plugin_that_is_on(const runtime_pages_handle *pages, const cJSON *plugin) {
    const char *id = runtime_json_text(plugin, "id");
    const cJSON *problem = runtime_pages_problem_of(pages, id);
    plugin_row row = {id, runtime_json_text(plugin, "version"), "on", TERMINAL_ROLE_SUCCESS_TEXT, NULL};
    if (problem != NULL) {
        row.state = "on, with a problem";
        row.role = TERMINAL_ROLE_WARNING_TEXT;
        row.about = words_of_problem(problem);
    }
    return (problem == NULL || row.about != NULL) && paint_plugin(pages, &row);
}

static int keeps_from_running(const runtime_pages_handle *pages, const cJSON *problem) {
    return !runtime_ui_is_catalog_problem(problem) &&
           runtime_pages_row_of(pages, "plugins", runtime_json_text(problem, "id")) == NULL;
}

/** Paints each plugin that is on and does not run here once, however much is wrong with it; 0 when memory runs out. */
static int paint_not_running(const runtime_pages_handle *pages) {
    const cJSON *problem;
    cJSON_ArrayForEach(problem, cJSON_GetObjectItemCaseSensitive(pages->session, "problems")) {
        const char *id = runtime_json_text(problem, "id");
        plugin_row row = {id, runtime_json_text(problem, "version"), "damaged", TERMINAL_ROLE_DANGER_TEXT, NULL};
        if (!keeps_from_running(pages, problem) || runtime_pages_problem_of(pages, id) != problem) {
            continue;
        }
        if (runtime_ui_is_uninstalled_problem(problem)) {
            row.state = "not installed";
        } else if (runtime_ui_is_left_out_problem(problem)) {
            row.state = "for another application";
            row.role = TERMINAL_ROLE_TEXT_MUTED;
        }
        row.about = words_of_problem(problem);
        if (row.about == NULL || !paint_plugin(pages, &row)) {
            return 0;
        }
    }
    return 1;
}

static int is_switched_off(const cJSON *row) {
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(row, "switchedOff"));
}

static int paint_switched_off(const runtime_pages_handle *pages) {
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, cJSON_GetObjectItemCaseSensitive(pages->session, "detected")) {
        plugin_row row = {runtime_json_text(plugin, "id"), runtime_json_text(plugin, "version"), "off",
                          TERMINAL_ROLE_TEXT_MUTED, NULL};
        if (is_switched_off(plugin) && !paint_plugin(pages, &row)) {
            return 0;
        }
    }
    return 1;
}

static int paint_there(const runtime_pages_handle *pages) {
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, cJSON_GetObjectItemCaseSensitive(pages->session, "plugins")) {
        if (!paint_plugin_that_is_on(pages, plugin)) {
            return 0;
        }
    }
    return paint_not_running(pages) && paint_switched_off(pages);
}

/** Paints what the session's list holds and nobody chose yet; 0 when memory runs out. */
static int paint_on_offer(const runtime_pages_handle *pages, const char *rows, const char *state) {
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, cJSON_GetObjectItemCaseSensitive(pages->session, rows)) {
        plugin_row row = {runtime_json_text(plugin, "id"), runtime_json_text(plugin, "version"), state,
                          TERMINAL_ROLE_TEXT_MUTED, NULL};
        if (!is_switched_off(plugin) && !paint_plugin(pages, &row)) {
            return 0;
        }
    }
    return 1;
}

typedef struct row_counts {
    int there;
    int on_offer;
} row_counts;

static row_counts count_rows(const runtime_pages_handle *pages) {
    const cJSON *row;
    row_counts counts = {cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(pages->session, "plugins")),
                         cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(pages->session, "available"))};
    cJSON_ArrayForEach(row, cJSON_GetObjectItemCaseSensitive(pages->session, "problems")) {
        counts.there += keeps_from_running(pages, row);
    }
    cJSON_ArrayForEach(row, cJSON_GetObjectItemCaseSensitive(pages->session, "detected")) {
        counts.there += is_switched_off(row);
        counts.on_offer += !is_switched_off(row);
    }
    return counts;
}

static const cJSON *catalog_problem(const runtime_pages_handle *pages) {
    const cJSON *problem;
    cJSON_ArrayForEach(problem, cJSON_GetObjectItemCaseSensitive(pages->session, "problems")) {
        if (runtime_ui_is_catalog_problem(problem)) {
            return problem;
        }
    }
    return NULL;
}

/** Says what keeps the list from being whole; 0 when memory runs out. */
static int tell_doubts(const runtime_pages_handle *pages) {
    const terminal_writer *writer = &pages->writer;
    const cJSON *problem = catalog_problem(pages);
    char *words = problem == NULL ? NULL : words_of_problem(problem);
    if (pages->doubt != NULL) {
        writer->text(writer->context, pages->doubt, TERMINAL_ROLE_DANGER_TEXT);
    }
    if (words != NULL) {
        writer->text(writer->context, words, TERMINAL_ROLE_WARNING_TEXT);
    }
    int is_said = problem == NULL || words != NULL;
    spisor_memory_release(words);
    return is_said;
}

static int paint_rows(const runtime_pages_handle *pages, row_counts counts) {
    const terminal_writer *writer = &pages->writer;
    if (counts.there + counts.on_offer > FEW_ROWS) {
        writer->search(writer->context, "plugins");
    }
    if (counts.there > 0) {
        paint_columns(writer);
    }
    if (!paint_there(pages)) {
        return 0;
    }
    if (counts.on_offer == 0) {
        return 1;
    }
    writer->heading(writer->context, "On offer");
    paint_columns(writer);
    return paint_on_offer(pages, "detected", "installed, not on") &&
           paint_on_offer(pages, "available", "not installed");
}

spisor_status runtime_pages_tell_plugins(runtime_pages_handle *pages) {
    const terminal_writer *writer = &pages->writer;
    writer->title(writer->context, "Plugins", "");
    if (pages->session == NULL) {
        writer->text(writer->context, pages->unread, TERMINAL_ROLE_DANGER_TEXT);
        return SPISOR_OK;
    }
    row_counts counts = count_rows(pages);
    if (!tell_doubts(pages)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    if (counts.there == 0 && pages->doubt == NULL) {
        writer->text(writer->context, "No plugin is on.", TERMINAL_ROLE_TEXT);
    }
    return paint_rows(pages, counts) ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
}

/** Opens the plugin's page and there the question whether to switch it off or on, or what has to be fetched before it. */
static spisor_status ask_on_its_page(runtime_pages_handle *pages, const char *plugin, int switches_off) {
    runtime_pages_page *page = runtime_pages_page_of(pages, RUNTIME_PAGES_PLUGIN, plugin, NULL);
    spisor_status status = page == NULL ? SPISOR_OUT_OF_MEMORY
                                        : runtime_pages_go(pages, RUNTIME_PAGES_PLUGIN, plugin, NULL);
    if (status != SPISOR_OK) {
        return status;
    }
    return switches_off ? runtime_pages_go(pages, RUNTIME_PAGES_SWITCH, plugin, NULL) : runtime_pages_take(pages, page);
}

spisor_status runtime_pages_chosen_on_plugins(runtime_pages_handle *pages, const char *row, const char *key) {
    const char *plugin = runtime_pages_id_after(row, PLUGIN_ID);
    if (plugin == NULL) {
        return SPISOR_OK;
    }
    if (strcmp(key, RUNTIME_PAGES_ENTER) == 0) {
        return runtime_pages_go(pages, RUNTIME_PAGES_PLUGIN, plugin, NULL);
    }
    return strcmp(key, key_of(pages, plugin).key) == 0 ? ask_on_its_page(pages, plugin, is_on(pages, plugin))
                                                       : SPISOR_OK;
}
