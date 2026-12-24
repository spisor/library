#ifndef HOST_OUTPUT_H
#define HOST_OUTPUT_H

#include "cJSON.h"

/** What a spisor-host command exits with: done, refused, or misused. */
#define HOST_EXIT_DONE 0
#define HOST_EXIT_REFUSED 1
#define HOST_EXIT_MISUSED 2

#define HOST_REINSTALL_FIX "run spisor-host update"

/**
 * Writes the UTF-8 text to standard output, or to standard error when to_error is set.
 *
 * @implNote A Windows console is written through WriteConsoleW, since the bytes of a non-ASCII path would
 * otherwise be shown in the console's codepage; a redirected stream gets the UTF-8 bytes unchanged.
 */
void host_write(int to_error, const char *text);

/** Prints value as JSON.stringify(value, null, 2) does, and a newline, on standard output. */
void host_print_json(const cJSON *value);

/**
 * text as it may be printed on a terminal: every byte below 0x20, 0x7F and each character
 * runtime_begins_with_unseen names becomes a visible \\xNN or \\uNNNN, so a name read from elsewhere cannot move the
 * cursor, hide the line or turn it around. NULL when memory runs out.
 */
char *host_printable(const char *text);

/**
 * Has every fix printed from now on name spisor-host by what executable answers, freed by the caller, so that the user
 * can run it as it stands; NULL where none is installed, which has the fix name the release's install script instead.
 */
void host_name_program_by(char *(*executable)(void));

/** fix as the user can run it, freed, by what host_name_program_by said; NULL when memory runs out. */
char *host_shown_fix(const char *fix);

/** text, which may hold more than a fix, with every fix in it as the user can run it; freed, NULL out of memory. */
char *host_shown_text(const char *text);

/** Prints refusal, a {message, fix}, as "<message>\nfix: <fix>" on standard error; NULL is out of memory. */
void host_print_refusal(const cJSON *refusal);

/** host_print_refusal with every name in the message and the fix escaped as host_printable does. */
void host_print_refusal_printably(const cJSON *refusal);

/**
 * Reads a leading `--refused-exit <code>` from the arguments, a code from 1 to 255 that every refusal from then on
 * exits with in place of HOST_EXIT_REFUSED. Answers how many arguments it read, 0 or 2, or -1 for a code out of range.
 *
 * @implNote A caller that runs this program and reads one exit code as its own signal, as an application's hook does,
 * names that code here, so nothing in the program knows the caller.
 */
int host_take_refused_exit(int count, char **arguments);

/** host_print_refusal_printably, then the refused exit code; refusal is freed. */
int host_refuse_printably(cJSON *refusal);

/** host_print_refusal, then the refused exit code; refusal is freed. */
int host_refuse(cJSON *refusal);

/** Prints message and the usage on standard error and answers HOST_EXIT_MISUSED. */
int host_misuse(const char *message);

#endif
