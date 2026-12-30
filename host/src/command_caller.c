#include "command_caller.h"

#include "cli/output.h"
#include "cli/stops.h"

void host_write_entry(void *context, const char *line, const char *fix, int is_passing) {
    (void)context;
    (void)is_passing;
    cli_write(1, line);
    if (fix != NULL) {
        cli_write(1, "\nfix: ");
        cli_write(1, fix);
    }
    cli_write(1, "\n");
}

static int is_stopped(void *context, runtime_wait wait) {
    (void)context;
    (void)wait;
    return cli_stop_code() != 0;
}

const runtime_caller host_command_caller = {NULL, host_write_entry, is_stopped};
