#ifndef RUNTIME_HOST_RUN_LOG_H
#define RUNTIME_HOST_RUN_LOG_H

#include <stddef.h>
#include <stdint.h>

#include "host_run.h"
#include "log.h"

/**
 * Writes a warning about the run, `parts` joined, to the loader's own log under the loader's id at `now`, and answers
 * in `console` the line due on stderr, freed with runtime_release_storage; none when it could not be written.
 */
void runtime_write_run_warning(const runtime_host_run *run, int64_t now, const char *const *parts, size_t count,
                               runtime_log_console *console);

/**
 * runtime_write_run_warning with the line then printed, as the archived host wrote one to stderr.
 *
 * @implNote Best effort, and synchronous, so it costs the tick what one log write costs: a line that cannot be written,
 * memory running out included, leaves the tick's answer as it was, since what it reports already happened.
 */
void runtime_log_run_warning(const runtime_host_run *run, int64_t now, const char *const *parts, size_t count);

#endif
