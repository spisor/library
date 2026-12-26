#include "opening_stop.h"

#include "cli/stops.h"

static volatile int is_called_off;

void host_call_off_opening(void) {
    is_called_off = 1;
}

int host_asks_to_stop(host_wait wait) {
    return cli_stop_code() != 0 || (wait == HOST_WAIT_OPENING && is_called_off);
}
