#ifndef RUNTIME_PAGES_OFFER_H
#define RUNTIME_PAGES_OFFER_H

#include "pages/action_run.h"

/**
 * @file
 * What the user is asked about before a plugin is on, an offer: {version, content, access, hold?}, the version that would
 * run, what tells its files from any other, active_set.h's, what its manifest says it wants to access, and the record that
 * keeps a sweep away from one that was fetched for the question. Freed with runtime_pages_drop_offer.
 */

/**
 * The offer of the installed plugin in *offer, NULL there while none of it that could run is installed; 1, or 0 with
 * *refusal set, or with it NULL when memory runs out.
 */
int runtime_pages_installed_offer(const runtime_pages_run_place *place, const char *plugin, cJSON **offer,
                                  cJSON **refusal);

/** Whether offer is of the version and content the user agreed to; 0 with *refusal set, or with it NULL when memory runs out. */
int runtime_pages_is_agreed(const cJSON *offer, const cJSON *agreed, const char *plugin, cJSON **refusal);

/** Frees the offer, or what a run answered instead of one, and lets a sweep have what it held; NULL does nothing. */
void runtime_pages_drop_offer(cJSON *offer);

/**
 * Starts fetching the version of plugin an install would take into the cache, to answer its offer. NULL when memory or
 * threads run out. A run of either kind that was stopped in time answers {cancelled: true}, having left nothing of what it
 * was fetching.
 */
runtime_pages_run *runtime_pages_look_run(const runtime_pages_run_place *place, const char *plugin);

/**
 * Starts installing the plugin as agreed, an offer it copies, for the host and switching it on, answering as
 * runtime_install_plugins does. NULL as above.
 */
runtime_pages_run *runtime_pages_install_run(const runtime_pages_run_place *place, const char *plugin,
                                             const cJSON *agreed);

#endif
