#ifndef PROGRAM_SAID_LINES_H
#define PROGRAM_SAID_LINES_H

#include "cJSON.h"
#include "spisor/mutex.h"

/** How many entries a program keeps, more than a terminal shows at once. */
#define PROGRAM_KEPT_ENTRIES 64

/**
 * What a program said, for any thread: `kept`, [{text, fix?, times}], an entry said again right after itself being one,
 * and how many were `dropped` from its front. `is_last_due` says that the last is written anew when it is said again, as
 * after all were: what comes back then is news to who has just read them.
 */
typedef struct program_said {
    spisor_mutex mutex;
    cJSON *kept;
    int keeps_all;
    int is_last_due;
    double dropped;
} program_said;

/** Keeps PROGRAM_KEPT_ENTRIES entries from now on, or with keeps_all each; 0 when memory runs out. */
int program_start_saying(program_said *said, int keeps_all);

/**
 * Says text with fix, NULL for none, as one entry; only counts one that equals the last, unless all were
 * said again since.
 */
void program_say_entry(program_said *said, const char *text, const char *fix);

/** Writes text with fix, NULL for none, and neither keeps nor counts it. */
void program_say_passing_entry(program_said *said, const char *text, const char *fix);

/** Writes the kept entries again, after how many are kept no more. */
void program_say_entries_again(program_said *said);

/**
 * The kept entries as they are read, [{message, fix?}], each message with how often it was said when that was more than
 * once; NULL when memory runs out.
 */
cJSON *program_said_entries(program_said *said);

void program_end_saying(program_said *said);

#endif
