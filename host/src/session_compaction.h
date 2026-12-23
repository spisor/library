#ifndef HOST_SESSION_COMPACTION_H
#define HOST_SESSION_COMPACTION_H

#include "cJSON.h"
#include "session_variables.h"

/**
 * Has the application shorten a conversation early enough for every model that may take over from its own login, and says
 * from how many tokens on. The application asks that login for a model it knows, whose own context it goes by, so no limit
 * of the window variable reaches such a conversation. `window.compaction` of the standard tells how to:
 *
 * - `variable` takes the window it shortens at, in tokens from `least` up, and it does so `kept` tokens before its end.
 *   It does so on its own before `unneededFrom`, so a window from there up is not handed.
 * - `percentVariable` takes how many in a hundred of that window without its last `percentKept` tokens a conversation may
 *   fill, for a model with a smaller context than `least` lets the first one say.
 *
 * What is left free is the reply, the model's output limit or `output.share` of its context, whichever is less, and the
 * difference of the two kept counts, for what one turn adds. Nothing is handed over a variable the user set.
 *
 * @return 1, or 0 when memory runs out.
 */
int host_add_compaction(cJSON *environment, const cJSON *standard, const session_facts *facts, cJSON *warnings);

#endif
