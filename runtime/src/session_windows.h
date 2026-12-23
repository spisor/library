#ifndef RUNTIME_SESSION_WINDOWS_H
#define RUNTIME_SESSION_WINDOWS_H

#include "session_wire.h"

/**
 * @file
 * The windows of a session that are open though nothing holds its layers for them, as their launcher gave up: an empty
 * file for each process, `<state>/wire/<host_id>.windows/<pid>-<start>`, by which another that gets the id since is told
 * apart. Every other open window is known by the layers it holds.
 */

/** Where the windows of place are noted, freed; NULL when memory runs out. */
char *runtime_session_windows_folder(const runtime_session_place *place);

/**
 * Notes that the process pid is an open window, unless the system, which tells when a process started, tells none of it,
 * as it ended; 0 when that cannot be written or memory runs out.
 */
int runtime_note_open_window(const runtime_session_place *place, double pid);

/** Takes back what was noted of pid, running or ended. */
void runtime_forget_open_window(const runtime_session_place *place, double pid);

/** What the notes say of windows that hold no layer. */
typedef enum runtime_noted_windows {
    RUNTIME_WINDOWS_CLOSED,
    RUNTIME_WINDOWS_OPEN,
    /** Something that is no folder, or one that may not be read, stands there, so one may be open. */
    RUNTIME_WINDOWS_UNREADABLE,
    RUNTIME_WINDOWS_OUT_OF_MEMORY
} runtime_noted_windows;

/** Reads the notes, removing those of processes that ended. */
runtime_noted_windows runtime_look_at_noted_windows(const runtime_session_place *place);

#endif
