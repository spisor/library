#ifndef RUNTIME_PAGES_PAGES_H
#define RUNTIME_PAGES_PAGES_H

#include "cJSON.h"
#include "config.h"
#include "pages/action_form.h"
#include "pages/action_run.h"
#include "pages/settings_form.h"
#include "pages/settings_run.h"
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

/** What a plugin's page is about: how far a plugin is on its way to be on, or what is written to the settings. */
typedef enum runtime_pages_taking {
    RUNTIME_PAGES_TAKING_NOTHING = 0,
    /** It is fetched, to tell what it wants to access. */
    RUNTIME_PAGES_TAKING_LOOK,
    /** The question of the page above it is open. */
    RUNTIME_PAGES_TAKING_ASK,
    RUNTIME_PAGES_TAKING_INSTALL,
    /** What was fetched for a question answered with no is taken back, which no page waits for. */
    RUNTIME_PAGES_TAKING_BACK,
    RUNTIME_PAGES_TAKING_SWITCH_ON,
    RUNTIME_PAGES_TAKING_SWITCH_OFF,
    /** The settings of the page are saved, and are its run's until that ended. */
    RUNTIME_PAGES_TAKING_SAVE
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
 * A run no page waits for, taken in once it is over. `taking` says what it does for `plugin`, NOTHING for an action's.
 * `settings` are those one of SAVE writes, NULL for any other.
 */
typedef struct runtime_pages_left_run {
    struct runtime_pages_left_run *next;
    char *plugin;
    runtime_pages_taking taking;
    runtime_pages_settings *settings;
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
    /** The offers whose files could not be taken back, since another program held the cache. */
    cJSON *owed;
    /** How long closing the pages may still wait for locks, NULL while they are open. */
    const runtime_lock_wait *closing;
    /** What came of runs whose page was left, untold.h's list, for the next page that is seen. */
    cJSON *news;
    /** The page being told goes back, or says beneath it what it waits for, so news told there now would not be seen. */
    int hides_news;
    /** What earlier pages kept to be told was looked for. */
    int is_untold_taken;
};

#define RUNTIME_PAGES_NO_ROOM "not enough memory was free"

/** The words of a refusal and what to do, freed; NULL when memory runs out. */
char *runtime_pages_words_of(const cJSON *refusal);

/** Sets what page says beneath it, taking said over; 0 when said is NULL, as memory running out leaves it. */
int runtime_pages_say(runtime_pages_page *page, char *said, uint32_t role);

/** Sets that page says why something was refused, NULL for memory or threads that ran out. */
spisor_status runtime_pages_say_refusal(runtime_pages_page *page, const cJSON *refusal);

/** Leaves the page that is being told, which has nothing to show. */
void runtime_pages_go_back(runtime_pages_handle *pages);

/** Says beneath the page that is being told what it waits for. */
void runtime_pages_say_waiting(runtime_pages_handle *pages, const char *waits_for);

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

/**
 * Switches the plugin of page on or off for this host and says what came of it, or has the page wait while another program
 * holds the settings. `agreed` as in runtime_pages_switching.
 */
spisor_status runtime_pages_switch_plugin(runtime_pages_handle *pages, runtime_pages_page *page, int is_on,
                                          const cJSON *agreed);
/** Takes in what a switch or a save of page came to. */
spisor_status runtime_pages_settle_switch(runtime_pages_page *page, runtime_pages_taking taking,
                                          const runtime_pages_ended *ended);
spisor_status runtime_pages_settle_save(runtime_pages_page *page, const runtime_pages_ended *ended);
/** What is told of a switch or a save whose page was left, *role with it; NULL when memory runs out. */
char *runtime_pages_news_of_switch(const char *name, runtime_pages_taking taking, const runtime_pages_ended *ended,
                                   uint32_t *role);
char *runtime_pages_news_of_save(const char *name, const runtime_pages_settings *settings,
                                 const runtime_pages_ended *ended, uint32_t *role);

/* Runs. */

/** Whether what taking names is written to the settings, which goes on when its page is left: the user said to do it. */
int runtime_pages_is_written(runtime_pages_taking taking);

/** Has page wait for run, or say that it could not be started. */
spisor_status runtime_pages_wait_for(runtime_pages_handle *pages, runtime_pages_page *page, runtime_pages_run *run,
                                     runtime_pages_taking taking);

/** Takes over a run no page waits for, with its plugin, freed, and settings; 0, having waited for it and settled it, when
 * memory runs out. */
int runtime_pages_keep_run(runtime_pages_handle *pages, runtime_pages_run *run, char *plugin, runtime_pages_taking taking,
                           runtime_pages_settings *settings);

/** runtime_pages_run_end, keeping what the run could not take back as owed. */
void runtime_pages_end_run(runtime_pages_handle *pages, runtime_pages_run *run, runtime_pages_ended *ended);

/**
 * Frees the offer, or what a run answered instead of one, and takes back what was fetched for it and is not marked, with what
 * is owed of the same version. Where another program holds the cache a run does that, or, when the pages are closed, this
 * waits. NULL does nothing.
 */
void runtime_pages_drop_offer(runtime_pages_handle *pages, cJSON *offer);

/** Takes back what is owed, waiting as closing says; what cannot be taken back is a sweep's. */
void runtime_pages_take_back_owed(runtime_pages_handle *pages);

/** The way of a plugin that is off or only on offer to be on: what it wants to access is asked first. */
spisor_status runtime_pages_take(runtime_pages_handle *pages, runtime_pages_page *page);
/** Whether what a left page started for plugin to be on still runs. */
int runtime_pages_is_still_taking(const runtime_pages_handle *pages, const char *plugin);
/** Takes in what page waited for, once it is over. */
spisor_status runtime_pages_settle_taking(runtime_pages_handle *pages, runtime_pages_page *page);
/** Takes in what left waited for, once it is over, adding what the user is to hear of it to the handle's news. */
spisor_status runtime_pages_settle_left(runtime_pages_handle *pages, const runtime_pages_left_run *left,
                                        runtime_pages_ended *ended);
spisor_status runtime_pages_tell_take(runtime_pages_handle *pages, const runtime_pages_page *page);
spisor_status runtime_pages_chosen_on_take(runtime_pages_handle *pages, const runtime_pages_page *page, const char *row);
/** The question was left: without a yes the plugin stays as it is. */
void runtime_pages_left_take(runtime_pages_handle *pages, const runtime_pages_page *page);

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

/** The static runtime_pages_definition of pages.0, which a program asks weivel for by that id and never calls here. */
RUNTIME_DEFINITION_API const void *runtime_pages_definition_of(void);

#endif
