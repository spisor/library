#ifndef RUNTIME_REMEMBERED_SETTINGS_H
#define RUNTIME_REMEMBERED_SETTINGS_H

#include "cJSON.h"
#include "config.h"

/**
 * @file
 * The note that a setting its plugin declares `remembered` holds something, so its loss is told from never having been set:
 * `remembered.<plugin>.<setting>` in the ecosystem settings of the layer the value is in, standing exactly while that layer
 * holds something. Whoever shares the value shares the note, and it lies in another file, so it outlives the value. A value
 * holds something unless it is null or a list or record of nothing but such. The declarations are the request's `settings`.
 */

/** Whether the request's key reaches a setting declared `remembered`: it is one, lies in one or holds one. */
int runtime_reaches_remembered(const runtime_config_request *request);

/**
 * Tells in *why, freed, as a clause with what to do, that a remembered setting the request's key reaches holds nothing while its
 * note stands, *is_lost then 1, or while its note cannot be read, *is_lost then 0. NULL when neither is so. `value` is what the
 * settings hold at the key now. @return OK; OUT_OF_MEMORY.
 */
spisor_status runtime_tell_lost_setting(const runtime_config_request *request, const cJSON *value, char **why, int *is_lost);

/**
 * Tells in *why, freed, that the application's own value of a remembered setting is lost while the portable layer holds one,
 * which applies in its place; NULL when that is not so or cannot be read. @return OK; OUT_OF_MEMORY.
 */
spisor_status runtime_tell_replaced_setting(const runtime_config_request *request, char **why);

/**
 * As runtime_tell_lost_setting and then runtime_tell_replaced_setting of what the settings hold, *why telling also when they
 * cannot be read. MALFORMED as a read.
 */
spisor_status runtime_tell_setting_in_doubt(const runtime_config_request *request, char **why, int *is_lost,
                                            spisor_refusal *refusal);

/**
 * runtime_config_set_value for a key that reaches a remembered setting, with its note.
 *
 * @implNote The note is first when the setting comes to hold something and last when it no longer does, so a write cut short
 * leaves a loss the user is told of, never one nobody notices. Nothing is written while a file it reads is damaged, since the
 * set could then be stored and still not be noted rightly.
 */
spisor_status runtime_set_remembering(const runtime_config_request *request, cJSON **previous, int *secret,
                                      spisor_refusal *refusal);

/** Notes the setting at the request's key, when it is remembered, in each layer that holds it without a note, however stored. */
spisor_status runtime_remember_stored_setting(const runtime_config_request *request, spisor_refusal *refusal);

#endif
