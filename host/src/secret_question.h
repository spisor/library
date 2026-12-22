#ifndef HOST_SECRET_QUESTION_H
#define HOST_SECRET_QUESTION_H

#include "terminal_question.h"

/** The most bytes one secret takes. */
#define HOST_LONGEST_SECRET 65536

/** How asking for a secret ended. */
typedef enum host_secret_outcome {
    HOST_SECRET_GIVEN,
    HOST_SECRET_NO_TERMINAL,
    HOST_SECRET_TOO_LONG,
    HOST_SECRET_OUT_OF_MEMORY
} host_secret_outcome;

/**
 * Asks question on terminal and reads the line typed without showing it, *answer freed and set only for GIVEN: the line
 * without its end and otherwise as typed, empty when the terminal ends instead. The terminal shows what is typed again
 * afterwards, also when a signal or Ctrl+C ends this process at the question.
 *
 * @implNote The line is read a key at a time on POSIX, since a terminal's own line editing keeps only 4,095 bytes of a
 * line on Linux and 1,024 on macOS, fewer than some keys have.
 */
host_secret_outcome host_ask_secret(const char *question, const host_terminal *terminal, char **answer);

#endif
