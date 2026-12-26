#ifndef RUNTIME_NATIVE_ANSWER_H
#define RUNTIME_NATIVE_ANSWER_H

#include "cJSON.h"

/**
 * The row of an install's report for the native host id, called label, from what its program answered: {id, label, home?,
 * commands?, refusedCommands?, entry}. `entry` is {written, message?, fix?} as every host's: its message holds why
 * there is none when the application is missing, else each file that was left as it is and why, then what the program
 * said meanwhile. Freed; NULL when memory runs out.
 */
cJSON *runtime_native_answer_row(const char *id, const char *label, const cJSON *answered);

#endif
