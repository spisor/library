#ifndef RUNTIME_SESSION_OPEN_H
#define RUNTIME_SESSION_OPEN_H

#include "session_wire.h"

/** Whether any window of a session is open. */
typedef enum runtime_session_openness {
    RUNTIME_SESSION_CLOSED,
    RUNTIME_SESSION_OPEN,
    /** The notes of windows that hold no layer cannot be read (session_windows.h), so one may be open. */
    RUNTIME_SESSION_UNREAD,
    RUNTIME_SESSION_OPENNESS_OUT_OF_MEMORY
} runtime_session_openness;

/**
 * Whether a window of place's session other than the process holder is open: one that holds any layer of it, those the
 * settings enable no more included, or one noted as open without.
 *
 * @implNote The one answer to whether a session goes on or another begins, which its launch and its front door both ask:
 * where they differ, a front door takes the settings of now for those of a session whose windows are open.
 */
runtime_session_openness runtime_look_for_windows(const runtime_session_place *place, double holder);

#endif
