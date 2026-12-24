#ifndef RUNTIME_ACCESS_NOTE_H
#define RUNTIME_ACCESS_NOTE_H

#include "cJSON.h"
#include "spisor/status.h"

/** What the user is told of a url that travels in clear, the one wording every interface and plugin shows. */
extern const char runtime_in_clear_note[];

/** The value of the setting `key`, a new tree, or NULL for none. @return OK; NONE for none; why it cannot be read. */
typedef spisor_status (*runtime_setting_reader)(const void *context, const char *key, cJSON **value);

/**
 * Whether what the settings hold that `access` names, as `read` answers them, travels in clear: the places of every such
 * url, then runtime_in_clear_note, in `*note`, freed, or NULL for none. Only the settings at `key`, inside it or holding
 * it count, and only for `network` entries of mode `connect`, whose urls a request goes to.
 *
 * @return OK; what `read` answered when it failed; OUT_OF_MEMORY.
 */
spisor_status runtime_access_note(const cJSON *access, const char *key, runtime_setting_reader read,
                                  const void *context, char **note);

#endif
