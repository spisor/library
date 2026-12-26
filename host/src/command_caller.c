#include "command_caller.h"

#include "cli/output.h"
#include "cli/stops.h"

void host_write_line(void *context, const char *line) {
    (void)context;
    cli_write(1, line);
    cli_write(1, "\n");
}

static int is_stopped(void *context, host_wait wait) {
    (void)context;
    (void)wait;
    return cli_stop_code() != 0;
}

const host_caller host_command_caller = {NULL, host_write_line, is_stopped};
