#ifndef CLI_TERMINAL_STATE_H
#define CLI_TERMINAL_STATE_H

/** How the terminal this process shares with a child was set before the child ran. */
typedef struct cli_terminal_state cli_terminal_state;

/**
 * What the terminal is set to now, freed by cli_restore_terminal or cli_leave_terminal; NULL without a terminal or out of
 * memory.
 */
cli_terminal_state *cli_keep_terminal(void);

/**
 * Puts the terminal back as kept, NULL for nothing, when a child left it otherwise: one that was killed while it drew
 * could not leave its own screen, show the cursor again or have what is typed shown, nor have the mouse, the focus, what
 * is pasted and each key told as before. On Windows the two code pages are put back too. It does nothing in the
 * background of the terminal, which the shell has set since, nor in a terminal that is not this session's, as after setsid.
 */
void cli_restore_terminal(cli_terminal_state *kept);

/** Leaves the terminal as it is and frees kept, NULL for none. */
void cli_leave_terminal(cli_terminal_state *kept);

#endif
