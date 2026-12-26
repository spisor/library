#ifndef RUNTIME_PAGES_PAGES_H
#define RUNTIME_PAGES_PAGES_H

#include "cJSON.h"
#include "config.h"
#include "pages/action_form.h"
#include "pages/action_run.h"
#include "pages/settings_form.h"
#include "runtime/pages.h"
#include "spisor/status.h"

/**
 * @file
 * What the files of the pages share. Everything here but a run's own thread happens inside a call of the program's table,
 * so on one thread.
 */

/** Which page a name below the prefix stands for. */
typedef enum runtime_pages_kind {
    RUNTIME_PAGES_NONE = 0,
    RUNTIME_PAGES_PLUGINS,
    RUNTIME_PAGES_PLUGIN,
    /** Asks whether the plugin is to be switched off. */
    RUNTIME_PAGES_SWITCH,
    /** Asks whether the plugin may be on, with what it wants to access. */
    RUNTIME_PAGES_TAKE,
    RUNTIME_PAGES_ACTION,
    /** Asks whether the action may do what it says. */
    RUNTIME_PAGES_AGREE
} runtime_pages_kind;

/** What an action's page is doing. */
typedef enum runtime_pages_stage {
    RUNTIME_PAGES_FILLING = 0,
    /** The question of the page above it is open. */
    RUNTIME_PAGES_ASKING,
    RUNTIME_PAGES_RUNNING,
    RUNTIME_PAGES_DONE
} runtime_pages_stage;

/** How far a plugin that is off or only on offer is on its way to be on. */
typedef enum runtime_pages_taking {
    RUNTIME_PAGES_TAKING_NOTHING = 0,
    /** It is fetched, to tell what it wants to access. */
    RUNTIME_PAGES_TAKING_LOOK,
    /** The question of the page above it is open. */
    RUNTIME_PAGES_TAKING_ASK,
    RUNTIME_PAGES_TAKING_INSTALL
} runtime_pages_taking;

/**
 * One action the user is at, from the moment they chose it until they left its page. `reach` is what the run would change of
 * what the plugin may reach, `approved` what of it the user agreed to; `is_agreed` that they answered the action's own
 * question. `description` is a copy the form borrows from.
 */
typedef struct runtime_pages_action {
    cJSON *description;
    runtime_pages_form form;
    runtime_pages_stage stage;
    cJSON *reach;
    char *approved;
    cJSON *result;
    int is_agreed;
    /** The user said no to the last question. */
    int is_refused;
    int is_stopping;
} runtime_pages_action;

/** One open page, with what it keeps between two calls and what it says of the last thing the user did. */
typedef struct runtime_pages_page {
    struct runtime_pages_page *next;
    runtime_pages_kind kind;
    char *plugin;
    char *action_id;
    runtime_pages_settings *settings;
    runtime_pages_action *action;
    runtime_pages_taking taking;
    /** What the user is asked about before the plugin is on, offer.h's, and whether it is installed first. */
    cJSON *offer;
    int is_to_install;
    /** What it waits for on the way to be on was asked to stop. */
    int is_stopping;
    /** What the page waits for, NULL for nothing. */
    runtime_pages_run *run;
    /** The user said yes on it, so that its leaving is no no. */
    int is_answered;
    char *said;
    /** A terminal_role. */
    uint32_t said_role;
} runtime_pages_page;

/**
 * A run whose page was left, waited for once it is over. `taking` says what it does for `plugin` to be on, NOTHING for an
 * action's.
 */
typedef struct runtime_pages_left_run {
    struct runtime_pages_left_run *next;
    char *plugin;
    runtime_pages_taking taking;
    runtime_pages_run *run;
} runtime_pages_left_run;

struct runtime_pages_handle {
    terminal_writer writer;
    terminal_program program;
    char *prefix;
    char *host_id;
    cJSON *environment;
    cJSON *places;
    runtime_pages_run_place place;
    /** What ui's session answers, NULL while it is not read or cannot be; `unread` then says why. */
    cJSON *session;
    char *unread;
    /** Why the settings that say what is switched on cannot be told for sure, NULL when they can. */
    char *doubt;
    runtime_pages_page *pages;
    runtime_pages_left_run *left_runs;
    /** What came of an install whose page was left, for the next page that is seen; NULL for nothing. */
    char *news;
    uint32_t news_role;
};

/** The words of a refusal and what to do, freed; NULL when memory runs out. */
char *runtime_pages_words_of(const cJSON *refusal);

/** Sets what page says beneath it, taking said over; 0 when said is NULL, as memory running out leaves it. */
int runtime_pages_say(runtime_pages_page *page, char *said, uint32_t role);

/** Sets that page says why something was refused, NULL for memory or threads that ran out. */
spisor_status runtime_pages_say_refusal(runtime_pages_page *page, const cJSON *refusal);

/** Reads the session anew; OK, also when it cannot be read, which is then said; OUT_OF_MEMORY. */
spisor_status runtime_pages_read_session(runtime_pages_handle *pages);

/** The page's whole name, `<prefix><kind>/<plugin>[/<action>]`, freed; NULL when memory runs out. */
char *runtime_pages_name_of(const runtime_pages_handle *pages, runtime_pages_kind kind, const char *plugin,
                            const char *action);

/** Opens the page of the kind over the one seen; OUT_OF_MEMORY when its name could not be made. */
spisor_status runtime_pages_go(const runtime_pages_handle *pages, runtime_pages_kind kind, const char *plugin,
                               const char *action);

/** The open page of the kind for plugin and action, begun when it is not open yet; NULL when memory runs out. */
runtime_pages_page *runtime_pages_page_of(runtime_pages_handle *pages, runtime_pages_kind kind, const char *plugin,
                                          const char *action);

/** The open page of the kind, NULL when it is not open. */
runtime_pages_page *runtime_pages_open_page(const runtime_pages_handle *pages, runtime_pages_kind kind,
                                            const char *plugin, const char *action);

/**
 * The description of plugin, which the catalog may list under another name than its own, in the session; NULL when it is not
 * on or cannot be drawn.
 */
const cJSON *runtime_pages_description(const runtime_pages_handle *pages, const char *plugin);

/** The member of the session's list `rows` with the id, NULL for none. */
const cJSON *runtime_pages_row_of(const runtime_pages_handle *pages, const char *rows, const char *id);

/** The first of the session's problems with plugin, NULL for none. */
const cJSON *runtime_pages_problem_of(const runtime_pages_handle *pages, const char *plugin);

/** What people call the plugin: its display name, else its id. */
const char *runtime_pages_plugin_name(const runtime_pages_handle *pages, const char *plugin);

/** The page of all plugins. */
spisor_status runtime_pages_tell_plugins(runtime_pages_handle *pages);
spisor_status runtime_pages_chosen_on_plugins(runtime_pages_handle *pages, const char *row, const char *key);

/** The page of one plugin, and the question before it is switched off. */
spisor_status runtime_pages_tell_plugin(runtime_pages_handle *pages, runtime_pages_page *page);
spisor_status runtime_pages_chosen_on_plugin(runtime_pages_handle *pages, runtime_pages_page *page, const char *row);
spisor_status runtime_pages_filled_on_plugin(runtime_pages_page *page, const char *field, const char *value);
spisor_status runtime_pages_tell_switch(runtime_pages_handle *pages, const runtime_pages_page *page);
spisor_status runtime_pages_chosen_on_switch(runtime_pages_handle *pages, const runtime_pages_page *page, const char *row);

/** Switches the plugin of page on or off for this host if condition, NULL for none, holds, and says what came of it. */
spisor_status runtime_pages_switch_plugin(runtime_pages_handle *pages, runtime_pages_page *page, int is_on,
                                          const runtime_config_condition *condition);

/** The way of a plugin that is off or only on offer to be on: what it wants to access is asked first. */
spisor_status runtime_pages_take(runtime_pages_handle *pages, runtime_pages_page *page);
/** Whether what a left page started for plugin to be on still runs. */
int runtime_pages_is_still_taking(const runtime_pages_handle *pages, const char *plugin);
/** Takes in what page waited for, once it is over. */
spisor_status runtime_pages_settle_taking(runtime_pages_handle *pages, runtime_pages_page *page);
/** Takes in what left waited for, once it is over, as the handle's news. */
spisor_status runtime_pages_settle_left(runtime_pages_handle *pages, const runtime_pages_left_run *left,
                                        runtime_pages_ended *ended);
spisor_status runtime_pages_tell_take(runtime_pages_handle *pages, const runtime_pages_page *page);
spisor_status runtime_pages_chosen_on_take(runtime_pages_handle *pages, const runtime_pages_page *page, const char *row);
/** The question was left: without a yes the plugin stays as it is. */
void runtime_pages_left_take(const runtime_pages_handle *pages, const runtime_pages_page *page);

/** The page of one action, and the question before it runs. */
spisor_status runtime_pages_choose_action(runtime_pages_handle *pages, const char *plugin, const char *action);
spisor_status runtime_pages_tell_action(runtime_pages_handle *pages, runtime_pages_page *page);
spisor_status runtime_pages_chosen_on_action(runtime_pages_handle *pages, runtime_pages_page *page, const char *row);
spisor_status runtime_pages_filled_on_action(runtime_pages_page *page, const char *field, const char *value);
spisor_status runtime_pages_tell_agree(runtime_pages_handle *pages, const runtime_pages_page *page);
spisor_status runtime_pages_chosen_on_agree(runtime_pages_handle *pages, runtime_pages_page *page, const char *row);
/** The question was left: without a yes the action waits to be filled in again. */
void runtime_pages_left_agree(const runtime_pages_handle *pages, const runtime_pages_page *page);
/** Takes in what the action's run came to, once it is over. */
spisor_status runtime_pages_settle_action(runtime_pages_page *page);
/** Frees the action. */
void runtime_pages_free_action(runtime_pages_action *action);

#endif
