#ifndef HOST_SESSION_ENDING_H
#define HOST_SESSION_ENDING_H

#include "session_forming.h"

/**
 * @file
 * What a session does about a layer that ended, noted in its wire record (session_repairs.h) for every launch. Each
 * function answers 0 with *refusal set when no endpoint can be named, or with it NULL when memory runs out.
 */

/** Notes that layer ended beside a front door that runs: it is started again, or stays away when no caller needs it. */
int host_note_beside_front(launch_session *session, cJSON *wire, const cJSON *layer, const layer_look *look,
                           cJSON **refusal);

/** Notes what became of layer before a new front door starts, which every layer that was not given up joins again. */
int host_note_with_front(launch_session *session, cJSON *wire, const cJSON *layer, cJSON **refusal);

/**
 * Notes, for a launch joining a front door that is connected to its layers, a layer of them that ended: one its callers
 * need is started with a new front door at once, since the window waits for it, unless it ended before.
 */
int host_note_at_launch(launch_session *session, cJSON *wire, const cJSON *layer, cJSON **refusal);

/** Whether look finds layer ended by a run whose end wire has not noted yet; one that only came too late did not end. */
int host_is_end_new(const cJSON *wire, const cJSON *layer, const layer_look *look);

/**
 * Notes that layer, last seen as look has it, ended: its ends, those before forgotten when it had run well for long or
 * was made of something else; 0 when memory runs out.
 */
int host_note_end(cJSON *wire, const cJSON *layer, const layer_look *look);

/**
 * Notes the layers that ended as a launch failed: 1 when one of them ended too often, which the launch can then go on
 * without, 0 when none did, -1 when memory runs out.
 */
int host_note_failed_launch(launch_session *session, cJSON *wire);

/** Why a layer that ended ends times is given up, as host_absence_text takes it, into text. */
void host_describe_ends(int ends, char *text, size_t capacity);

#endif
