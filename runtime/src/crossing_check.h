#ifndef RUNTIME_CROSSING_CHECK_H
#define RUNTIME_CROSSING_CHECK_H

#include "cJSON.h"

/**
 * Connects to every layer crossings, a plan's (hosts_session.h), imports from as the host program does, over the same
 * endpoint with the same secret and the contracts libraries, the plan's [{binary, declaration}], publish, reads what
 * each offers and disconnects.
 *
 * @return [{layer, capability, required, why, unreached, own}], each capability planned to be imported that no provider there offers
 * with the contract this layer holds, why an English text. unreached is
 * true where nothing was heard of that layer, which offers it perhaps, and own beside it where this process lacked what
 * it takes to ask; NULL when memory runs out.
 *
 * @implNote The host program only logs that it could not listen, connect or match a contract, and tells its provider
 * nothing, so the run asks the exporter itself. What it cannot see is the program's own connection failing where this
 * one did not.
 */
cJSON *runtime_missing_crossings(const cJSON *crossings, const cJSON *libraries);

#endif
