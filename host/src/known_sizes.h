#ifndef HOST_KNOWN_SIZES_H
#define HOST_KNOWN_SIZES_H

#include "cJSON.h"
#include "host_context.h"

/**
 * The sizes of the models loader_id met at earlier starts, as runtime_model_sizes takes them, from
 * `<cache>/hosts/<loader id>/sizes.json`; an empty object for none or a file that cannot be read, NULL when memory
 * runs out.
 */
cJSON *host_known_sizes(const host_context *context, const char *loader_id);

/** Writes them back whole. A file that cannot be written is left as it is, since the next start asks again. */
void host_keep_sizes(const host_context *context, const char *loader_id, const cJSON *known);

#endif
