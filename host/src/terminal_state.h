#ifndef HOST_TERMINAL_STATE_H
#define HOST_TERMINAL_STATE_H

/** How the terminal this process shares with a child was set before the child ran. */
typedef struct host_terminal_state host_terminal_state;

/** What the terminal is set to now, freed by host_restore_terminal; NULL without a terminal or out of memory. */
host_terminal_state *host_keep_terminal(void);

/**
 * Puts the terminal back as kept, NULL for nothing, when a child left it otherwise: one that was killed while it drew
 * could not leave its own screen, show the cursor again or have what is typed shown.
 */
void host_restore_terminal(host_terminal_state *kept);

#endif
