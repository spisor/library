#ifndef RUNTIME_PAGES_ACTION_RUN_H
#define RUNTIME_PAGES_ACTION_RUN_H

#include "lock_wait.h"
#include "pages/run.h"

/** Where every run of these pages belongs, borrowed for as long as one of them runs. */
typedef struct runtime_pages_run_place {
    const cJSON *environment;
    const cJSON *places;
    const char *host_id;
    const terminal_writer *writer;
    /** How long closing the pages may still wait for locks, NULL while they are open; for the thread that closes them alone. */
    const runtime_lock_wait *closing;
} runtime_pages_run_place;

/**
 * Starts plugin's action with input, its text copied, and with what the user approved it to reach, NULL for nothing. It
 * answers as runtime_processes_run_action, and a stop ends all it started. NULL when memory or threads run out.
 */
runtime_pages_run *runtime_pages_action_run(const runtime_pages_run_place *place, const char *plugin, const char *action,
                                            const cJSON *input, const char *approved_reach);

/** The change of what the plugin may reach that a run would make, {reach?, adds}; NULL as runtime_processes_action_reach. */
cJSON *runtime_pages_reach_of(const runtime_pages_run_place *place, const char *plugin, const char *action,
                              const cJSON *input, cJSON **refusal);

#endif
