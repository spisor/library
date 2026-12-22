#ifndef HOST_SECRET_QUESTION_H
#define HOST_SECRET_QUESTION_H

#include "terminal_question.h"

/** The most bytes one secret takes. */
#define HOST_LONGEST_SECRET 65536

/** How asking for a secret ended. */
typedef enum host_secret_outcome {
    HOST_SECRET_GIVEN,
    HOST_SECRET_NO_TERMINAL,
    HOST_SECRET_ENDED,
    HOST_SECRET_SEVERAL_LINES,
    HOST_SECRET_NOT_TEXT,
    HOST_SECRET_TOO_LONG,
    HOST_SECRET_OUT_OF_MEMORY
} host_secret_outcome;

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
host_secret_outcome host_ask_secret(const char *question, const host_terminal *terminal, int optional, char **answer);

#endif
