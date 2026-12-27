#ifndef RUNTIME_HOST_LIFE_H
#define RUNTIME_HOST_LIFE_H

#include "cJSON.h"
#include "holders.h"

/** How long a background host may take to start before another is started in its place. */
#define RUNTIME_LONGEST_START_MILLISECONDS 60000

/**
 * What the files of a background host tell of the process its holders name: that it is gone, or its id another's by now;
 * that it said lately that it runs; that it did not, as it is still starting; or that it did not though it should have.
 */
typedef enum runtime_host_life { HOST_GONE, HOST_HEARD, HOST_STARTING, HOST_SILENT } runtime_host_life;

/**
 * The life of the process holders names, published being the ready record beside them, NULL for none.
 *
 * @implNote Everyone who has to know whether a host runs asks here, so that none starts a second beside one that another
 * takes for running. A host has its first turn, which stamps, only once it is ready: until then its stamp is as old as
 * its start, so it counts as starting by when that was, and publishing that it is ready counts as a stamp. Every age is
 * of the time the machine was awake, as nothing runs that could stamp while it sleeps. That time starts anew with the
 * machine, so an age counts only for the very process, told by its start from one that has its id after a restart.
 */
runtime_host_life runtime_life_of_host(const runtime_holders_record *holders, const cJSON *published);

/** Whether the process holders names runs, starting or heard of, so that it is to be joined and not replaced. */
int runtime_is_host_running(const runtime_holders_record *holders, const cJSON *published);

#endif
