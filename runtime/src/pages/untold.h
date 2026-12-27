#ifndef RUNTIME_PAGES_UNTOLD_H
#define RUNTIME_PAGES_UNTOLD_H

#include "cJSON.h"
#include "spisor/status.h"

/**
 * @file
 * What came of runs and no page told yet: a list of `{text, role}`, `role` the terminal_role it is said in. When the pages
 * are closed before, it is kept as `<state>/hosts/<host id>/untold/<name>.json`, `{format, news}`, one file for each closing,
 * which goes with the host's other files when the host is forgotten. It holds what the page would have said, so no secret
 * and nothing the user typed.
 */

/** Adds what came of a run, text freed, NULL as memory running out leaves it; 0 when memory runs out. */
int runtime_pages_add_news(cJSON *news, char *text, uint32_t role);

/**
 * said, NULL for nothing, and below it everything in news, each on a line of its own, freed, *role then the gravest of all
 * their roles; NULL when memory runs out.
 */
char *runtime_pages_words_of_news(const cJSON *news, const char *said, uint32_t *role);

/**
 * Keeps news for the pages of host_id that are opened next, but for what went as the user said. OK, also when there is
 * nothing to keep or the host was removed meanwhile, whose folder is not to come back; REFUSED when it cannot be written; OUT_OF_MEMORY.
 */
spisor_status runtime_pages_keep_untold(const char *state, const char *host_id, const cJSON *news);

/**
 * Moves what earlier pages of host_id kept to the end of news, the oldest first. Who takes it alone has it: when another
 * program is just taking it, there is nothing. What a newer version kept, or cannot be read, stays. OK or OUT_OF_MEMORY,
 * with what was not taken still kept.
 */
spisor_status runtime_pages_take_untold(const char *state, const char *host_id, cJSON *news);

#endif
