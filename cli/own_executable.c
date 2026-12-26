#include "cli/own_executable.h"

#include "executable_path.h"

char *cli_own_executable(void) {
    int out_of_memory = 0;
    return spisor_own_executable(&out_of_memory);
}
