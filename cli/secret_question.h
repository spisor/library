#ifndef CLI_SECRET_QUESTION_H
#define CLI_SECRET_QUESTION_H

#include "cli/terminal_question.h"

/** The most bytes one secret takes. */
#define CLI_LONGEST_SECRET 65536

/** How asking for a secret ended. */
typedef enum cli_secret_outcome {
    CLI_SECRET_GIVEN,
    CLI_SECRET_NO_TERMINAL,
    CLI_SECRET_ENDED,
    CLI_SECRET_SEVERAL_LINES,
    CLI_SECRET_NOT_TEXT,
    CLI_SECRET_TOO_LONG,
    CLI_SECRET_OUT_OF_MEMORY
} cli_secret_outcome;

/**
 * Asks question on terminal and reads the line typed without showing it, *answer freed and set only for GIVEN: the line
 * without its end and otherwise as typed. A line empty but for blanks is passed over when more follows at once, as a
 * paste beginning with a line break has it, and otherwise the answer when optional is set, else asked for again.
 * SEVERAL_LINES when more than line ends and blanks arrives shortly after the line, ENDED when the terminal, a signal
 * or the user ends the question first, and NOT_TEXT for a line holding a NUL or what is no Unicode, or on POSIX any
 * other control character but a tab; whether a POSIX line is UTF-8 is not checked.
 *
 * Nothing typed is left for whoever reads the terminal next, and it shows what is typed again afterwards, also when a
 * signal or Ctrl+C ends this process at the question. Only an end no program can act on, such as SIGKILL, leaves a
 * POSIX terminal without echo, until `stty sane`.
 *
 * @implNote The line is read a key at a time on POSIX, since a terminal's own line editing keeps only 4,095 bytes of a
 * line on Linux and 1,024 on macOS, fewer than some keys have.
 */
cli_secret_outcome cli_ask_secret(const char *question, const cli_terminal *terminal, int optional, char **answer);

#endif
