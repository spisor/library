#ifndef CLI_OUTPUT_H
#define CLI_OUTPUT_H

#include "cJSON.h"

/** What a command exits with: done, refused, or misused. */
#define CLI_EXIT_DONE 0
#define CLI_EXIT_REFUSED 1
#define CLI_EXIT_MISUSED 2

/** What the library says in the name of the program it is linked into. */
typedef struct cli_program {
    const char *name;
    /** What the user runs to have the program whole again, such as "run <program> update"; NULL for none. */
    const char *mend_fix;
    /** A fix as the user can run it, freed, NULL when memory runs out; NULL for a program whose fixes stand as written. */
    char *(*shown_fix)(const char *fix);
} cli_program;

/** Has everything the library says from now on name program, whose texts live as long as the process. */
void cli_speak_for(const cli_program *program);

/** The program cli_speak_for named last, one called "the program" before. */
const cli_program *cli_speaker(void);

/**
 * Writes the UTF-8 text to standard output, or to standard error when to_error is set.
 *
 * @implNote A Windows console is written through WriteConsoleW, since the bytes of a non-ASCII path would
 * otherwise be shown in the console's codepage; a redirected stream gets the UTF-8 bytes unchanged.
 */
void cli_write(int to_error, const char *text);

/** Prints value as JSON.stringify(value, null, 2) does, and a newline, on standard output. */
void cli_print_json(const cJSON *value);

/**
 * text as it may be printed on a terminal: every byte below 0x20, 0x7F and each character
 * spisor_begins_with_unseen names becomes a visible \\xNN or \\uNNNN, so a name read from elsewhere cannot move the
 * cursor, hide the line or turn it around. NULL when memory runs out.
 */
char *cli_printable(const char *text);

/** Prints refusal, a {message, fix}, as "<message>\nfix: <fix>" on standard error; NULL is out of memory. */
void cli_print_refusal(const cJSON *refusal);

/** cli_print_refusal with every name in the message and the fix escaped as cli_printable does. */
void cli_print_refusal_printably(const cJSON *refusal);

/** cli_print_refusal_printably, then CLI_EXIT_REFUSED; refusal is freed. */
int cli_refuse_printably(cJSON *refusal);

/** cli_print_refusal, then CLI_EXIT_REFUSED; refusal is freed. */
int cli_refuse(cJSON *refusal);

/** Prints message and usage, which ends in a line break, on standard error and answers CLI_EXIT_MISUSED. */
int cli_misuse(const char *message, const char *usage);

#endif
