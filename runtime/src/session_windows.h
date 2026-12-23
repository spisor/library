#ifndef RUNTIME_SESSION_WINDOWS_H
#define RUNTIME_SESSION_WINDOWS_H

#include "session_wire.h"

/**
 * @file
 * The windows of a session that are open though nothing holds its layers for them, as their launcher gave up: an empty
 * file for each process, `<state>/wire/<host_id>.windows/<pid>-<start>`, by which another that gets the id since is told
 * apart. Every other open window is known by the layers it holds.
 */

/** Notes that the process pid, running now, is an open window; 0 when that cannot be written or memory runs out. */
int runtime_note_open_window(const runtime_session_place *place, double pid);

/** Takes back what was noted of pid, running or ended. */
void runtime_forget_open_window(const runtime_session_place *place, double pid);

/** Whether a process noted still runs, what was noted of the others removed; taken to when unreadable, -1 out of memory. */
int runtime_is_noted_window_open(const runtime_session_place *place);

#endif
