#include "pages/pages.h"

#include <string.h>

#include "json_members.h"
#include "pages/paint.h"
#include "spisor/allocation.h"
#include "text_builder.h"
#include "ui_session.h"

#define PLUGIN_ID "plugin/"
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

/** Paints the plugin, what `about` holds freed; 0 when memory runs out. */
static int paint_plugin(const runtime_pages_handle *pages, const plugin_row *plugin) {
    const terminal_writer *writer = &pages->writer;
    char *id = runtime_pages_id(PLUGIN_ID, plugin->id);
    terminal_cell cells[2] = {{plugin->version == NULL ? "" : plugin->version, TERMINAL_ROLE_TEXT_MUTED},
                              {plugin->state, plugin->role}};
    terminal_row row = SPISOR_INIT(terminal_row);
    row.id = id;
    row.label = runtime_pages_plugin_name(pages, plugin->id);
    row.cells = cells;
    row.cell_count = 2;
    row.about = plugin->about;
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

static int is_damaged(const runtime_pages_handle *pages, const cJSON *problem) {
    return !runtime_ui_is_catalog_problem(problem) &&
           runtime_pages_row_of(pages, "plugins", runtime_json_text(problem, "id")) == NULL;
}

/** Paints each plugin that is on and cannot run once, however much is wrong with it; 0 when memory runs out. */
static int paint_damaged(const runtime_pages_handle *pages) {
    const cJSON *problem;
    cJSON_ArrayForEach(problem, cJSON_GetObjectItemCaseSensitive(pages->session, "problems")) {
        const char *id = runtime_json_text(problem, "id");
        plugin_row row = {id, runtime_json_text(problem, "version"), "damaged", TERMINAL_ROLE_DANGER_TEXT, NULL};
        if (!is_damaged(pages, problem) || runtime_pages_problem_of(pages, id) != problem) {
            continue;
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
    return paint_damaged(pages) && paint_switched_off(pages);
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
        counts.there += is_damaged(pages, row);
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

spisor_status runtime_pages_chosen_on_plugins(runtime_pages_handle *pages, const char *row) {
    const char *plugin = runtime_pages_id_after(row, PLUGIN_ID);
    return plugin == NULL ? SPISOR_OK : runtime_pages_go(pages, RUNTIME_PAGES_PLUGIN, plugin, NULL);
}
