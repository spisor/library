#ifndef RUNTIME_SESSION_REPAIRS_H
#define RUNTIME_SESSION_REPAIRS_H

#include "cJSON.h"

/**
 * @file
 * What the session's wire record (session_wire.h) keeps of its layers that ended or came too late, `repairs`:
 * {<language>: {state, ends, noted?, build?, missed?, unasked?, missedRun?, cause?, why?, text?, endpoint?, due?, started?, ready?, asked?,
 * until?, replaces?}}, for every launch of the loader to go on where another stopped. `replaces` is the run of the front
 * door that another was to take the place of for the layer to join, kept once that failed. Whoever changes it holds the loader's launch lock. Its ends are times of
 * runtime_now_milliseconds and outlive the session; its other times are those of runtime_clock_milliseconds, which every
 * process of the machine reads alike, and go with it. What an ended run left at an endpoint is removed as the record lets
 * go of it.
 */

typedef enum runtime_repair_state {
    /** The layer belongs to the session as any other; what it was before is only remembered. */
    RUNTIME_REPAIR_NONE,
    /** It is started again beside the living session, at an endpoint of its own, and joins once it proved to last. */
    RUNTIME_REPAIR_AGAIN,
    /** The session goes on without it, and the user is told text. */
    RUNTIME_REPAIR_AWAY
} runtime_repair_state;

/** Why a layer is away. */
typedef enum runtime_absence_cause {
    /** It ended, or was not reached, too often. */
    RUNTIME_ABSENT_GIVEN_UP,
    RUNTIME_ABSENT_COULD_NOT_START,
    /** The session goes on without it for another reason, as one that came too late for it. */
    RUNTIME_ABSENT_LEFT_OUT
} runtime_absence_cause;

/** How often a layer may end within RUNTIME_REPAIR_SPAN_MILLISECONDS and still be started again. */
#define RUNTIME_REPAIR_MOST_ENDS 3
#define RUNTIME_REPAIR_SPAN_MILLISECONDS (15 * 60 * 1000.0)
/** How long a layer has to have run for its earlier ends to be forgotten. */
#define RUNTIME_REPAIR_WELL_MILLISECONDS (10 * 60 * 1000.0)
/** How long the session's layers trust that a repair goes on without hearing of it. */
#define RUNTIME_REPAIR_TRUST_MILLISECONDS 10000.0

runtime_repair_state runtime_repair_of(const cJSON *wire, const char *language);

/** The repair entry of language, NULL for none. */
const cJSON *runtime_repair_entry(const cJSON *wire, const char *language);

/** Whether an importer of language goes on without it: it is away, or a launch that was heard of lately repairs it. */
int runtime_is_repair_kept(const cJSON *wire, const char *language, double now);

/** Where language's layer listens or is to: where its repair has it, else where the session does; NULL for nowhere. */
const char *runtime_layer_endpoint(const cJSON *wire, const char *language);

/** {<language>: true} of every layer the session is formed without; NULL when memory runs out. */
cJSON *runtime_left_out_layers(const cJSON *wire);

/** Notes that language's layer ended at now, forgetting ends longer ago than the span; its ends, 0 out of memory. */
int runtime_note_layer_end(cJSON *wire, const char *language, double now);

/**
 * Notes that a front door got no answer of run, the one language's layer is now, at now, or, with was_asked 0, had not
 * what it takes to ask it: how often that very thing befell this very run since it last served, however long ago; 0 when
 * memory runs out.
 */
int runtime_note_layer_missed(cJSON *wire, const char *language, double run, int was_asked, double now);

/** Forgets what runtime_note_layer_missed noted, as once the layer served a front door; whether there was any. */
int runtime_forget_layer_missed(cJSON *wire, const char *language);

/** Forgets that language's layer ever ended, as once it ran well for long. */
void runtime_forget_layer_ends(cJSON *wire, const char *language);

/** Has every layer belong to a session yet to be formed, its ends within the span before now kept; 0 out of memory. */
int runtime_keep_only_ends(cJSON *wire, double now);

/** The run of language's layer whose end was noted last, 0 for none. */
double runtime_noted_run(const cJSON *wire, const char *language);

/** Notes run as the one whose end was noted last, 0 to have the end of any run noted; 0 when memory runs out. */
int runtime_set_noted_run(cJSON *wire, const char *language, double run);

/** Keeps build, what the ended run was made of: 1 when the one before was made of something else, 0, or -1 out of memory. */
int runtime_is_other_build(cJSON *wire, const char *language, const char *build);

/** How often the layer ended within the span before now. */
int runtime_layer_ends(const cJSON *wire, const char *language, double now);

/** How long after its last of ends a layer waits to be started again, growing with each. */
double runtime_repair_pause(int ends);

/** How long after being ready a layer started after its last of ends has to last before the session relies on it. */
double runtime_repair_probation(int ends);

/** Has language away for cause, text saying to the user why; 0 when memory runs out. */
int runtime_set_layer_away(cJSON *wire, const char *language, runtime_absence_cause cause, const char *text);

/**
 * Keeps in few words why language's layer is away or started again, `ended 4 times`, for whoever tells it in a sentence of
 * its own; every new state forgets it. 0 when memory runs out.
 */
int runtime_set_layer_why(cJSON *wire, const char *language, const char *why);

/** What runtime_set_layer_why kept, NULL for nothing. */
const char *runtime_layer_why(const cJSON *wire, const char *language);

/** Why language's layer is away. */
runtime_absence_cause runtime_layer_cause(const cJSON *wire, const char *language);

/** Has language started again at endpoint no earlier than due, text saying why it is not there; 0 out of memory. */
int runtime_set_layer_again(cJSON *wire, const char *language, const char *endpoint, const char *text, double due);

/** Has language belong to the session again, listening where its repair had it when keeps_endpoint; 0 out of memory. */
int runtime_set_layer_back(cJSON *wire, const char *language, int keeps_endpoint);

/** Sets the time named name of language's repair, `asked` being when a layer that runs is asked again; 0 when memory runs out. */
int runtime_set_repair_time(cJSON *wire, const char *language, const char *name, double time);

/** The time named name of language's repair, NaN when none is set. */
double runtime_repair_time(const cJSON *wire, const char *language, const char *name);

#endif
