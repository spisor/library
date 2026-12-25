#ifndef CLI_OWN_EXECUTABLE_H
#define CLI_OWN_EXECUTABLE_H

/** The path of this process's own executable, freed; NULL when the OS will not say. */
char *cli_own_executable(void);

#endif
