#ifndef RUNTIME_SECRETS_H
#define RUNTIME_SECRETS_H

#include <stdint.h>

#include "cJSON.h"
#include "lock_wait.h"
#include "runtime/secrets.h"
#include "spisor/status.h"

/** Whether places are present, reach through their first shape and name an absolute secrets file. */
int runtime_is_usable_secret_place(const runtime_secret_places *place);

/** The MALFORMED refusal every secrets operation answers for places runtime_is_usable_secret_place refuses. */
spisor_status runtime_refuse_secret_place(spisor_refusal *refusal);

/**
 * The secrets service's operations on a usable place, with the rules, statuses and refusals
 * include/runtime/secrets.h documents for them. A value get answers is freed. `wait`, NULL for one without an end, is how long
 * set and delete wait for the secrets file, refused with who holds it once it is over.
 */
spisor_status runtime_get_secret(const runtime_secret_places *place, const char *plugin, const char *name, char **value,
                                 spisor_refusal *refusal);
spisor_status runtime_set_secret(const runtime_secret_places *place, const char *plugin, const char *name,
                                 const char *value, const runtime_lock_wait *wait, runtime_secret_location *location,
                                 spisor_refusal *refusal);
spisor_status runtime_delete_secret(const runtime_secret_places *place, const char *plugin, const char *name,
                                    const runtime_lock_wait *wait, spisor_refusal *refusal);
spisor_status runtime_clear_secrets(const runtime_secret_places *place, const char *plugin, spisor_refusal *refusal);
/**
 * The names of the secrets plugin has stored, an array of texts freed, in *names, for whoever tells that one is stored and
 * not what it is. The OS store is asked for names alone; the file's values are read with it and overwritten at once.
 *
 * @return OK, also for none; MALFORMED for no usable plugin; REFUSED when the store or the file cannot tell; OUT_OF_MEMORY.
 */
spisor_status runtime_stored_secret_names(const runtime_secret_places *place, const char *plugin, cJSON **names,
                                          spisor_refusal *refusal);
spisor_status runtime_reconcile_secrets(const runtime_secret_places *place, uint64_t *moved, spisor_refusal *refusal);

#endif
