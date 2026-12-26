#include "fetch_waits.h"

#include <stdio.h>

#include "allocation.h"
#include "cli/output.h"
#include "fetch_repeat.h"

static void say_wait(const char *detail, unsigned seconds) {
    char ending[64];
    char *shown = cli_printable(detail);
    snprintf(ending, sizeof ending, "; trying again in %u second%s\n", seconds, seconds == 1 ? "" : "s");
    cli_write(1, shown == NULL ? "a file could not be fetched" : shown);
    cli_write(1, ending);
    spisor_memory_release(shown);
}

void host_say_fetch_waits(void) {
    runtime_fetch_tell_waits(say_wait);
}
