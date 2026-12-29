#ifndef RUNTIME_PAGES_OFFER_H
#define RUNTIME_PAGES_OFFER_H

#include "pages/action_run.h"

/**
 * @file
 * What the user is asked about before a plugin is on, an offer: {version, content, access, hold?, stored?}, the version
 * that would run, what tells its files from any other, active_set.h's, and what its manifest says it wants to access. One
 * fetched for the question has `hold`, the record that keeps a sweep away from it, and `stored`, what cache_install.h stored
 * of it, which nothing runs before it is marked. Freed with runtime_pages_free_offer.
 */

/**
 * The offer of the installed plugin in *offer, NULL there while none of it that could run is installed; 1, or 0 with
 * *refusal set, or with it NULL when memory runs out.
 */
int runtime_pages_installed_offer(const runtime_pages_run_place *place, const char *plugin, cJSON **offer,
                                  cJSON **refusal);

/** Whether offer is of the version and content the user agreed to; 0 with *refusal set, or with it NULL when memory runs out. */
int runtime_pages_is_agreed(const cJSON *offer, const cJSON *agreed, const char *plugin, cJSON **refusal);

/**
 * Frees the offer, or what a run answered instead of one, and lets a sweep have what it held, whether that was taken back or
 * not. NULL does nothing.
 */
void runtime_pages_free_offer(cJSON *offer);

/**
 * Removes what was fetched for the offer, NULL for none, and is not marked; 0 when it could not, since another held the cache
 * until wait was over.
 */
int runtime_pages_take_back(const cJSON *offer, const runtime_lock_wait *wait);

/**
 * Starts runtime_pages_take_back for the offer, which it takes over, waiting as lock_wait.h says whatever is stopped. A run
 * that takes back an offer in vain, one of these or an install that came to nothing, has it as `owed` in what it answers or is
 * refused with. NULL as below, a sweep having what was fetched.
 */
runtime_pages_run *runtime_pages_take_back_run(const runtime_pages_run_place *place, cJSON *offer);

/**
 * Starts fetching the version of plugin an install would take into the cache, to answer its offer. NULL when memory or
 * threads run out. A run of either kind that was stopped in time answers {cancelled: true}, having left nothing of what it
 * was fetching.
 */
runtime_pages_run *runtime_pages_look_run(const runtime_pages_run_place *place, const char *plugin);

/**
 * Starts installing the plugin as agreed, an offer it takes over, for the host and switching it on, answering as
 * runtime_install_plugins does. NULL as above. One that was stopped or refused, though the agreed version is whole by then and
 * the settings have the plugin on, names that version as `runs` in what it answers or is refused with: a start runs it.
 */
runtime_pages_run *runtime_pages_install_run(const runtime_pages_run_place *place, const char *plugin,
                                             cJSON *agreed);

#endif
