#ifndef RUNTIME_INSTALL_IN_USE_H
#define RUNTIME_INSTALL_IN_USE_H

#include "cJSON.h"

/**
 * The id and version of every item in use: what set, active_set.h's or NULL, holds, or, where it names only what each
 * host boots, those and what each host's references say it runs. NULL when memory runs out.
 *
 * @implNote What the first install after a set without items finds: such a set names no plugin, and without them an
 * install would leave out each one that only a single loader has enabled.
 */
cJSON *runtime_versions_in_use(const cJSON *set, const char *state);

#endif
