#ifndef RUNTIME_INSTALL_DRAFT_H
#define RUNTIME_INSTALL_DRAFT_H

#include <stddef.h>

#include "cJSON.h"
#include "install_run.h"

/**
 * @file
 * The set an install prepares and the one step that puts it in use. Until that step nothing the set in use reads is
 * touched: every item is stored beside the installed ones, and run->draft, shaped as active_set.h says, only notes it.
 */

/**
 * Starts run->draft from the set in use, whose items it keeps until the run stores others, and keeps a sweep away from
 * what the catalog lists until runtime_end_draft; 0 with *refusal set, or with it NULL when memory runs out.
 */
int runtime_start_draft(runtime_install_run *run, cJSON **refusal);

void runtime_end_draft(runtime_install_run *run);

/**
 * runtime_install_item of target, which the draft holds from then on; the version, borrowed as there. One that is not
 * stored leaves the draft incomplete, unless no catalog lists it and the draft holds it from the set in use.
 */
const char *runtime_install_drafted(runtime_install_run *run, const cJSON *target, const char *kind,
                                    int *out_of_memory);

/** Takes id out of what this run stored and out of the draft, with what it boots. */
void runtime_undraft(runtime_install_run *run, const char *id);

/** Has host_id, when the draft holds it, boot those of the libraries that the draft holds. 0 when memory runs out. */
int runtime_draft_boot(runtime_install_run *run, const char *host_id, const char *const *libraries, size_t count);

/**
 * What became of a switch: the draft is in use, or the set before still is, the report saying why, or memory ran out.
 */
typedef enum runtime_switch { RUNTIME_SWITCHED, RUNTIME_STAYED, RUNTIME_SWITCH_OUT_OF_MEMORY } runtime_switch;

/**
 * Puts the draft in use by replacing the one record, once every item of it is found whole and nothing runs that boots
 * another host or library than it holds. `unfinished` is what the install has still to do, which the record keeps until
 * install_finish.h did it.
 *
 * @implNote Under the registry lock, which a start takes to record its run, so no window opens between the last look
 * and the switch. An install that finds no set in use switches to what it could store, as there is none to keep.
 */
runtime_switch runtime_switch_to_draft(runtime_install_run *run, const cJSON *unfinished);

/**
 * Adds what this run stored to the set in use, whose other items, set before it and unfinished work stay as they are.
 * The caller holds the registry lock.
 */
runtime_switch runtime_extend_set(runtime_install_run *run);

#endif
