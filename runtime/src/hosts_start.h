#ifndef RUNTIME_HOSTS_START_H
#define RUNTIME_HOSTS_START_H

#include "cJSON.h"
#include "hosts_layers.h"

/**
 * How many turns of a held host's process timer may fail in a row before it stops, since it can no longer tell whether
 * anyone holds it.
 */
#define RUNTIME_PRUNE_FAILURES_BEFORE_EXIT 6

/**
 * How often a session host calls updates.check.
 *
 * @implNote Hourly is safe because updates.check itself skips a source asked within its updates.intervalHours.
 */
#define RUNTIME_UPDATE_CHECK_MILLISECONDS 3600000.0

/**
 * What hosts.start starts: the host host_id in environment, an object of variable names to values, beside the language
 * layer's bundle and the libraries it loaded, an object of library id to version; session is not 0 for the
 * application's session host, and in_process not 0 for a session host that serves the process it runs in alone, whose
 * refusal is never published to the loader's ready record, since a launch waiting on that record waits on another
 * process; anchored is not 0 for the start of an anchor, which stands in the session for a front door that runs inside
 * its application and so starts none of the plugins planned for it; layer_language is the language whose plugins the
 * start plans, and action_plugin the plugin an ACTION start runs an action of, NULL for any other start.
 */
typedef struct runtime_hosts_start_request {
    const cJSON *environment;
    const char *host_id;
    const char *layer_id;
    const char *layer_version;
    const cJSON *libraries;
    int session;
    int in_process;
    const char *layer_language;
    const char *action_plugin;
    int anchored;
} runtime_hosts_start_request;

/**
 * hosts.start: the whole start sequence of a host that runs its plugins in a language layer. Answers
 * {places, identity: {version, home, requiresCommand,
 * application?}, settings, plan, reusedRecordedRun, timers?: {recordRunMilliseconds, pruneFailuresBeforeExit,
 * updateCheckMilliseconds}, noColor, runId, standard?}: the places environment resolves to; the identity hostId's
 * registration records, refused with the reinstall fix unless it carries a string version and home, its version being
 * the one the plan runs hostId at; the ecosystem settings of that home; and the plan updates.apply answers
 * with running naming hostId, the layer and each library at the version it runs. A start that is not the
 * session start, or is an in-process one, reuses instead the run updates.recorded answers while a live run record is
 * that of a layer of hostId, neither the one of the host's own program nor an action's, with a run record of its own
 * and as plugins that run less the running ids, and then answers no next or rollback; without such a record it applies
 * as the session start does, but for an action_plugin records neither references nor active set. The plan's plugins are
 * then narrowed to those the catalog lists in layer_language, an unlisted one running in no layer, and for an
 * action_plugin to it and every plugin of the layer providing, transitively, a capability it consumes; a layer_language
 * the catalog lists no language-host item for is refused, naming it, an action_plugin of another language is refused,
 * naming its language, and a narrowed plugin consuming a capability that no plugin of the layer provides and a plugin
 * of another language does is refused, naming both. runId is the identity the run publishes its ready record and holds
 * its holders under, as runtime_run_identity answers it
 * for the front door runtime_read_loader_layers reads, and standard the loader standard that read holds, absent when
 * the loader carries none. The front door's SERVE session start runs, beside its own layer, the item of every other
 * layer the loader's plugins run in at the version its boot hint names, so its plan records them. A session start,
 * SERVE or in-process, of a loader whose
 * standard requires a plugin that is not installed or not enabled is refused as runtime_check_required_plugins
 * refuses it, one whose plan would run without such a plugin as runtime_check_planned_plugins does, and one that finds
 * a settings file of the loader or of spisor-host unreadable, naming it.
 * timers are answered to the session start alone, its update check 0 unless runId is hostId, so one layer of a session
 * runs updates.check. noColor is whether environment asks for no colour, as runtime_environment_asks_no_color answers
 * it. A refused session start publishes its refusal to the ready record of runId, or of hostId before runId is known,
 * as processes.ready does, once its places have resolved. An answer that cannot be built removes the run record its
 * plan wrote. The plan of a SERVE session start carries `crossings` when its layer crosses into others, as
 * runtime_add_session_crossings adds them, for an in-process one only once a session was formed for it to join.
 */
cJSON *runtime_hosts_start(const runtime_hosts_start_request *request, cJSON **refusal);

/** Removes the run record plan, a start's plan, names, allocating nothing. */
void runtime_hosts_start_undo(const cJSON *plan);

/** Has every start from now on answer milliseconds between two turns; for a runtime built for tests alone. */
void runtime_hurry_turns(double milliseconds);

#endif
