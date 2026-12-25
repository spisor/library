#ifndef RUNTIME_OWN_CONTRACTS_H
#define RUNTIME_OWN_CONTRACTS_H

#include <weivel/description.h>

#include "runtime/definition.h"
#include "spisor/status.h"

/**
 * The text of every contract runtime serves or makes for a plugin's scope, which `library.json` names in `describedBy`.
 * The build writes it from the headers and compiles it in.
 */
RUNTIME_DEFINITION_API const char *runtime_contracts(void);

/**
 * Holds what the text says, from any thread: the first holder has it read, every further one shares it, and
 * runtime_own_contracts_release lets go of it once, freeing it with the last.
 *
 * @return OK; OUT_OF_MEMORY; REFUSED for a text the standard refuses. Nothing is held unless the answer is OK.
 */
spisor_status runtime_own_contracts_hold(void);
void runtime_own_contracts_release(void);

/** The description of the contract `id`, for a caller holding what the text says, and valid as long as it does. */
const weivel_standard_description *runtime_own_description(const char *id);

#endif
