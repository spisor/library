#ifndef RUNTIME_SESSION_VIEW_H
#define RUNTIME_SESSION_VIEW_H

#include <stddef.h>

#include <weivel/host.h>

#include "host_run.h"

/** @file What a run lets its plugins' scopes tell of the session it serves (session_teller.h), from its start to its end. */

/**
 * Has the scopes tell of the session of run, a SERVE run of language's layer that planned what it runs; nothing for any
 * other run. 0 when memory runs out.
 */
int runtime_session_view_open(const runtime_host_run *run, const char *language);

/**
 * Notes what became of the run's plugins, one outcome for each of its located ones in their order, and what the run
 * published of itself by now; 0 when memory runs out.
 */
int runtime_session_view_activated(const runtime_host_run *run, const weivel_standard_host_outcome *outcomes, size_t count);

/** Has nobody tell any more. */
void runtime_session_view_close(void);

#endif
