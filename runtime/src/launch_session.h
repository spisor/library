#ifndef RUNTIME_LAUNCH_SESSION_H
#define RUNTIME_LAUNCH_SESSION_H

#include "cJSON.h"
#include "launch_place.h"
#include "session_caller.h"
#include "thread.h"

/**
 * @file
 * The layers one launch holds, as one session with those other launches of the loader hold. Whoever forms or repairs a
 * session holds the loader's launch lock while it changes it (session_forming.h, session_repair.h).
 */

/** Whether a launch met a layer that came too late for a session only it is in, and formed that anew for it, once. */
typedef enum session_lateness { NOBODY_LATE, LATE_TO_FORM_ANEW, FORMED_ANEW } session_lateness;

/**
 * One launch's part in the session of loader_id: the place it starts for, `layers`, the start of each in the order
 * hosts' layer_start answered them, `holder`, this process, and once it runs `application`, 0 before, which started at
 * `application_started`, 0 where that is not known; `caller`, whom it
 * tells and asks, NULL for nobody, and `is_told_again`, whether what the caller was told while the application ran is
 * said once more after it, as on a terminal it drew on; and `is_kept`, whether it is held for an application this
 * process did not start, so that nobody can press Ctrl+C for it. The rest is the session's own, empty to begin with:
 * `renewed`, the layers as a repair read them again, NULL before; `pids`, the process of each layer it holds;
 * `started`, {host id: true} of those it started itself; `opened`, when the launch began, on
 * runtime_clock_milliseconds; `met`, {trouble and process and its start: when it was first found}, on that clock too,
 * for one of no known age and one that does not end; `unheld`, {host id: true} of layers that run but that this launch
 * cannot hold, and `is_unheld`, whether its watch tries again to hold what it or its application could not;
 * `waited_enough`, whether its last attempt ended as a layer was late; `waited_out`, whether the time of a wait for its
 * layers ran out since that was last cleared; `home`, the loader's, whose logs a refusal names; `left_out`, {host id:
 * true} of the layers it goes on without; `published`, how the front door is reached as it published it, {address?,
 * authorization?}, and `asks_entry`, whether it lets in only who has the session's secret (session_entry.h); `said`,
 * {language: text} of what the user was told; `refusal`, why the last repair failed; `outdated`, the process of a front
 * door that a layer started since has to be connected to, 0 for none; `lateness`, whether a layer came too late for a
 * front door nobody else holds; `told_before`, [text] of what the user was told before the application runs, and
 * `told`, [{line, fix?}] of what since, NULL before; whether there is anything to watch; and how its watch stands.
 * `connected`, {peer: when it was first seen} of who is connected to the front door, as runtime_has_young_requests
 * keeps it, NULL before.
 */
typedef struct launch_session {
    const runtime_launch_place *place;
    const char *loader_id;
    const cJSON *layers;
    const char *home;
    double holder;
    double application;
    double application_started;
    const runtime_caller *caller;
    int is_told_again;
    int is_kept;
    cJSON *renewed;
    cJSON *pids;
    cJSON *started;
    double opened;
    cJSON *met;
    int waited_enough;
    int waited_out;
    cJSON *unheld;
    int is_unheld;
    cJSON *left_out;
    cJSON *published;
    int asks_entry;
    /**
     * Whether the front door was left out or has no record this version can read, so the application would be told of
     * none.
     */
    int is_front_missing;
    cJSON *said;
    cJSON *refusal;
    double outdated;
    session_lateness lateness;
    cJSON *told_before;
    cJSON *told;
    cJSON *connected;
    int watched;
    int gave_up;
    int repairing;
    int doubtful_looks;
    double doubted;
    spisor_mutex lock;
    runtime_condition woken;
    int stopping;
    int watching;
    runtime_thread watcher;
} launch_session;

/**
 * Forms or joins the session and waits until each layer is ready, saying what a layer warns its user of and which
 * plugins the session goes on without; 0 with *refusal set when a hold is refused, a layer publishes a refusal or ends
 * before it is ready, or the launch's one deadline passes, nothing then held, or with it NULL when memory runs out.
 * Closed with runtime_close_session once opened.
 */
int runtime_open_session(launch_session *session, cJSON **refusal);

/**
 * Holds every layer for the application's process as well, so a launcher killed hard leaves each one serving it until
 * it exits; what cannot be held is said and never ends the launch. `started` is when the application started, 0 for not
 * known: another process that got its id since holds nothing.
 */
void runtime_hold_for_application(launch_session *session, double application, double started);

/** Whether the application the session is held for runs, no other process under its id being taken for it. */
int runtime_is_application_running(const launch_session *session);

/**
 * runtime_hold_for_application for a session that is watched already, the watch resting meanwhile: it waits for a
 * repair under way, which gives up its waits and is gone on with after. An application held for before is let go of.
 */
void runtime_hold_beside_watch(launch_session *session, double application, double started);

/**
 * Watches the session on a thread of its own and repairs it (session_repair.h) until it is closed, when there is
 * anything to watch; without the thread the session goes on unwatched.
 */
void runtime_start_watching(launch_session *session);

/**
 * Ends the watch, a repair under way included, and gives back every hold of the launch and its application, saying which
 * is refused. 0 when memory ran out for one, all others given back, after which it may be called again.
 */
int runtime_give_session_back(launch_session *session);

/**
 * Says once more what the user was told while the application ran, waits for the layers nobody holds to leave, and
 * frees: the end of a session that was given back.
 */
void runtime_end_session(launch_session *session);

/** Both of them, where nobody could try again: a hold that memory ran out for is said too. */
void runtime_close_session(launch_session *session);

#endif
