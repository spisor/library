#ifndef PROGRAM_SAID_LINES_H
#define PROGRAM_SAID_LINES_H

#include "cJSON.h"
#include "spisor/mutex.h"

/** How many lines a program keeps, more than a terminal shows at once. */
#define PROGRAM_KEPT_LINES 64

/**
 * What a program said, for any thread: `kept`, [{text, times}], a line said again right after itself being one; how many
 * were `dropped` from its front; and `unwritten`, how often the last was said since it was written.
 */
typedef struct program_said {
    spisor_mutex mutex;
    cJSON *kept;
    int keeps_all;
    double dropped;
    double unwritten;
} program_said;

/** Keeps PROGRAM_KEPT_LINES lines from now on, or with keeps_all each; 0 when memory runs out. */
int program_start_saying(program_said *said, int keeps_all);

void program_say_line(program_said *said, const char *text);

/** Writes the kept lines again, after how many are kept no more. */
void program_say_lines_again(program_said *said);

/** The kept lines as they are read, [text], each with how often it was said when that was more than once; NULL out of memory. */
cJSON *program_said_lines(program_said *said);

/** Writes how often the last line was said since, and frees. */
void program_end_saying(program_said *said);

#endif
