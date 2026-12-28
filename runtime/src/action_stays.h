#ifndef RUNTIME_ACTION_STAYS_H
#define RUNTIME_ACTION_STAYS_H

#include "cJSON.h"

/**
 * @file
 * What a run's caller hears of what was given for that run and could not be taken back, and of what it started that may
 * still run: `kept`, a sentence of what stays, why, and what the user can do. The caller
 * shows it by showing the texts it shows anyway.
 */

#define RUNTIME_STAYS_MESSAGE "what it added to the settings of its plugin may still stand there"
#define RUNTIME_STAYS_FIX "look there, and take it out yourself"
/** The sentence where none that says more could be made, since memory ran out. */
#define RUNTIME_STAYS RUNTIME_STAYS_MESSAGE "; " RUNTIME_STAYS_FIX
#define RUNTIME_STILL_RUNS_MESSAGE "something it started may still run, since it did not end in five seconds"
#define RUNTIME_STILL_RUNS_FIX "look for it and end it yourself"
/** The sentence of a run that something may still run of, which stands before any other in `kept`. */
#define RUNTIME_STILL_RUNS RUNTIME_STILL_RUNS_MESSAGE "; " RUNTIME_STILL_RUNS_FIX
#define RUNTIME_KEPT_JOINT ". And "

/**
 * text without the space and line breaks behind it and then kept, freed; kept alone for a text that is NULL or holds nothing
 * else, NULL when memory runs out.
 */
char *runtime_text_with_kept(const char *text, const char *kept);

/**
 * Moves `kept` of answer, a run's {exitCode, result?, failure?, kept?}, behind a text its caller shows: behind `failure` of
 * a run that has one, else behind `said` of its result, the `say` of a question or a result that is itself a text. A result
 * with no such text says "Done." first; one that is no object stands as `answer` in the object that then says it. 0 when
 * memory runs out even for RUNTIME_STAYS or RUNTIME_STILL_RUNS, whichever kept speaks of.
 */
int runtime_tell_kept(cJSON *answer);

#endif
