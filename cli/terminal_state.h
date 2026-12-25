#ifndef CLI_TERMINAL_STATE_H
#define CLI_TERMINAL_STATE_H

/** How the terminal this process shares with a child was set before the child ran. */
typedef struct cli_terminal_state cli_terminal_state;

/** What the terminal is set to now, freed by cli_restore_terminal; NULL without a terminal or out of memory. */
cli_terminal_state *cli_keep_terminal(void);

/**
 * Puts the terminal back as kept, NULL for nothing, when a child left it otherwise: one that was killed while it drew
 * could not leave its own screen, show the cursor again or have what is typed shown.
 */
void cli_restore_terminal(cli_terminal_state *kept);

#endif
