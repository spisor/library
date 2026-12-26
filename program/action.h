#ifndef PROGRAM_ACTION_H
#define PROGRAM_ACTION_H

#include <stddef.h>

#include "cJSON.h"
#include "cli/options.h"
#include "runtime/hosts.h"

#define ACTION_OPTIONS 2

/** One action to run: the host whose `plugin` declares it, its id, and what the command line gave it. */
typedef struct program_action {
    const char *host_id;
    const char *plugin;
    const char *action;
    cJSON *input;
    /** The change of what the plugin may reach that the user agreed to, NULL for none. */
    const char *allowed;
    cJSON *words;
    cli_option options[ACTION_OPTIONS];
} program_action;

/**
 * Who runs an action: the user's `environment`, {<name>: <value>}; the `state` place; and the `hosts` service, which
 * says how a plugin's layer starts.
 *
 * `records_start`, given `context`, says whether a host's registration records a start of its own, which then runs the
 * action, as `recorded_start` answers it: {executable, arguments, environment}, or NULL with *refusal set. Both are
 * NULL for a caller that knows no such host.
 */
typedef struct program_action_caller {
    const cJSON *environment;
    const char *state;
    const runtime_hosts_definition *hosts;
    void *context;
    int (*records_start)(void *context, const char *host_id);
    cJSON *(*recorded_start)(void *context, const char *host_id, const char *const *arguments, size_t count,
                             cJSON **refusal);
} program_action_caller;

/**
 * Reads `<plugin> <action> [--input name=value]... [--allow <change>]`, after the host's id when host_id is NULL, into
 * action, freed by program_free_action whatever this answers; the exit code, CLI_EXIT_DONE when it can be run.
 */
int program_read_action(program_action *action, const char *host_id, int count, char **arguments);

/**
 * Runs action in this terminal, asking there for each secret it takes and for what it would change of what the plugin
 * may reach; the exit code. Its result goes to standard output, and why it failed to standard error.
 */
int program_run_action(const program_action_caller *caller, const program_action *action);

void program_free_action(program_action *action);

#endif
