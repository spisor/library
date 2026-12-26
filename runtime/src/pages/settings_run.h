#ifndef RUNTIME_PAGES_SETTINGS_RUN_H
#define RUNTIME_PAGES_SETTINGS_RUN_H

#include "pages/action_run.h"
#include "pages/settings_form.h"

/**
 * @file
 * What a page writes to the settings of its host. Another program may hold their lock, so a page tries without waiting, and
 * has a run wait where that was in vain.
 */

/**
 * That plugin is to be on or off for the host whose home it is. `agreed` is the offer, offer.h's, that the user said yes to,
 * without which another version could be on by then than the one they were asked about; NULL where nobody was asked.
 */
typedef struct runtime_pages_switching {
    const char *home;
    const char *plugin;
    int is_on;
    const cJSON *agreed;
} runtime_pages_switching;

/** Switches it, waiting for its lock as wait says; 0 with *refusal set, or with it NULL when memory runs out. */
int runtime_pages_switch_over(const runtime_pages_run_place *place, const runtime_pages_switching *switching,
                              const runtime_lock_wait *wait, cJSON **refusal);

/**
 * Starts switching it, everything copied, answering {}, or {cancelled: true} for one that was stopped while it waited. NULL
 * when memory or threads run out.
 */
runtime_pages_run *runtime_pages_switch_run(const runtime_pages_run_place *place, const runtime_pages_switching *switching);

/**
 * Starts saving what runtime_pages_settings_save could not, answering {saved, refused} as runtime_pages_saved. settings is
 * its own until it ended. A stop ends the waiting, so that what is not saved by then is refused. NULL as above.
 */
runtime_pages_run *runtime_pages_save_run(const runtime_pages_run_place *place, runtime_pages_settings *settings);

#endif
