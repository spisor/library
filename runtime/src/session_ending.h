#ifndef RUNTIME_SESSION_ENDING_H
#define RUNTIME_SESSION_ENDING_H

#include "session_forming.h"

/**
 * @file
 * What a session does about a layer that ended, noted in its wire record (session_repairs.h) for every launch. Each
 * function answers 0 with *refusal set when no endpoint can be named, or with it NULL when memory runs out.
 */

/**
 * Notes that layer ended beside a front door that runs: it is started again, or stays away when no caller needs it. One
 * given up is ended if it runs, an answer it is still giving included, as nothing new would reach it.
 */
int runtime_note_beside_front(launch_session *session, cJSON *wire, const cJSON *layer, const runtime_layer_look *look,
                           cJSON **refusal);

/** The pause between two starts of a layer that waits for settings that can be read. */
#define RUNTIME_SETTINGS_PAUSE_MILLISECONDS 2000.0

/**
 * Has a layer beside the front door, which refused to start as its settings cannot be read, started again after a
 * pause, no end of it noted; 0 as runtime_note_beside_front.
 */
int runtime_await_settings(const launch_session *session, cJSON *wire, const cJSON *layer,
                           const runtime_layer_look *look,
                        cJSON **refusal);

/** Notes what became of layer before a new front door starts, which every layer that was not given up joins again. */
int runtime_note_with_front(launch_session *session, cJSON *wire, const cJSON *layer, cJSON **refusal);

/**
 * Notes, for a launch joining a front door that is connected to its layers, a layer of them that ended: one its callers
 * need is started with a new front door at once, since the window waits for it, unless it ended before or the front
 * door is answering someone, which that would cut.
 */
int runtime_note_at_launch(launch_session *session, cJSON *wire, const cJSON *layer, cJSON **refusal);

/** Why the front door refused to serve for the very run of layer that a look found, if it did. */
typedef enum layer_silence {
    LAYER_ANSWERED,
    /**
     * That run took no connection, or listed nothing in time: left out and asked again, it is ended the second time,
     * and at once when it has not said for long that it runs either.
     */
    LAYER_UNREACHED,
    /**
     * The front door had no thread or memory to ask with, which says nothing of the layer: it is never ended for it,
     * but may be for not having said for long that it runs.
     */
    LAYER_UNASKED
} layer_silence;

/**
 * Whether the front door last seen as look refused to serve for another layer's silence, no matter what became of that.
 */
int runtime_refused_for_silence(const runtime_layer_look *look);

layer_silence runtime_silence_of(const launch_session *session, const cJSON *layer, const runtime_layer_look *look);

/**
 * Forgets in wire that a front door got no answer of a layer, for each one that serves the front door now; whether any
 * was forgotten.
 */
int runtime_forget_silences(const launch_session *session, cJSON *wire);

/**
 * Whether look finds layer ended by a run whose end wire has not noted yet; one that only came too late did not end.
 */
int runtime_is_end_new(const cJSON *wire, const cJSON *layer, const runtime_layer_look *look);

/**
 * Notes that layer, last seen as look has it, ended: its ends, those before forgotten when it had run well for long or
 * was made of something else, and this one not added when it refused or waited only as a layer it imports from is
 * gone, then at least 1; 0 when memory runs out.
 */
int runtime_note_end(const launch_session *session, cJSON *wire, const cJSON *layer, const runtime_layer_look *look);

/** Whether layer waits where one it imports from listens no more, so it has to be started again to go on. */
int runtime_waits_in_vain(const launch_session *session, const cJSON *wire, const cJSON *layer,
                          const runtime_layer_look *look);

/** Whether layer waits for one it imports from that is still starting, so the time it takes is not its own. */
int runtime_waits_for_another(const launch_session *session, const cJSON *wire, const cJSON *layer,
                           const runtime_layer_look *look);

/**
 * Has the session go on without a layer that has not joined (session_joining.h), which goes on running: it is tried
 * again after a pause, and given up once that failed too often; 0 when memory runs out.
 */
int runtime_note_unjoined(const launch_session *session, cJSON *wire, const cJSON *layer);

/**
 * Has the session go on without a layer that is late (session_hanging.h), which goes on starting and joins once it is
 * ready and nobody is connected to the front door. No end is noted.
 */
int runtime_note_late(const launch_session *session, cJSON *wire, const cJSON *layer, const runtime_layer_look *look);

/**
 * Whether layer ended by a run wire has not noted, one this launch started also when it left no record, is about to
 * end, as it listens no more where the session has it or could not be reached, or is late.
 */
int runtime_has_run_failed(const launch_session *session, const cJSON *wire, const cJSON *layer,
                           const runtime_layer_look *look);

/**
 * Has the session go on without every layer beside the front door that ended, refused to serve or was late as a launch
 * failed: one the front door needs is started again while the application runs, unless it ended too often; 0 with
 * *refusal set or out of memory.
 */
int runtime_note_failed_launch(launch_session *session, cJSON *wire, cJSON **refusal);

/**
 * Notes, like an end, that layer's program could not be started for problem, a {message, fix}, which the user is told:
 * one the front door needs is tried again, unless it ended too often; 0 as runtime_note_beside_front.
 */
int runtime_note_unstartable(launch_session *session, cJSON *wire, const cJSON *layer, const cJSON *problem,
                          cJSON **refusal);

/** Why a layer that ended ends times is given up, as runtime_absence_text takes it, into text. */
void runtime_describe_ends(int ends, char *text, size_t capacity);

#endif
