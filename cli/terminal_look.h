#ifndef CLI_TERMINAL_LOOK_H
#define CLI_TERMINAL_LOOK_H

#include <stddef.h>

/** The columns of the terminal standard output is, 80 where it does not say; 0 when standard output is none. */
size_t cli_terminal_width(void);

/**
 * Whether to write colours on standard output: it is a terminal that takes them, TERM is not dumb and NO_COLOR is unset or
 * empty.
 *
 * @implNote A Windows console takes them only in a mode this switches on. The mode is left on, since what was written
 * already keeps its colours either way.
 */
int cli_shows_colour(void);

#endif
