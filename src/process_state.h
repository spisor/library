#ifndef SPISOR_PROCESS_STATE_H
#define SPISOR_PROCESS_STATE_H

/** What the system tells of a process, on the two systems that say more than whether an id is taken. */
typedef enum spisor_process_state {
    /** It has ended, one that nobody has reaped yet included. */
    SPISOR_PROCESS_ENDED,
    SPISOR_PROCESS_RUNNING,
    /** The system could not be asked, as without a free descriptor. */
    SPISOR_PROCESS_UNTOLD
} spisor_process_state;

#if defined(__linux__)

#include <stdlib.h>
#include <string.h>

/** From the state in /proc/<pid>/stat, its third field, to its twentieth, how many threads the process has. */
#define SPISOR_THREADS_AFTER_STATE 17

/** What stands behind the parenthesised name in the text of /proc/<pid>/stat, from the state on; NULL for no such text. */
static inline const char *spisor_state_in_stat(const char *text) {
    const char *name_end = strrchr(text, ')');
    return name_end != NULL && name_end[1] == ' ' ? name_end + 2 : NULL;
}

/** The field that many behind the state, NULL when there are fewer. */
static inline const char *spisor_field_after_state(const char *state, int count) {
    const char *field = state;
    for (int index = 0; field != NULL && index < count; index++) {
        field = strchr(field, ' ');
        field = field == NULL ? NULL : field + 1;
    }
    return field;
}

/**
 * Whether a process in this state, as spisor_state_in_stat answers it, has ended and only waits to be reaped.
 *
 * @implNote The state is the first thread's alone, which may have ended while others run on, or still give back the
 * memory and the files they share.
 */
static inline int spisor_is_ended_state(const char *state) {
    const char *threads = spisor_field_after_state(state, SPISOR_THREADS_AFTER_STATE);
    return state != NULL && (*state == 'Z' || *state == 'X') && (threads == NULL || strtol(threads, NULL, 10) <= 1);
}

#elif defined(__APPLE__)

#include <errno.h>
#include <libproc.h>
#include <sys/proc.h>
#include <sys/types.h>

#define SPISOR_ENDING_TOO 1

/**
 * Asks about pid, *told filled when it is SPISOR_PROCESS_RUNNING.
 *
 * @implNote Without SPISOR_ENDING_TOO the system finds no process whose end has begun, though it still holds its files.
 */
static inline spisor_process_state spisor_process_told(pid_t pid, struct proc_bsdinfo *told) {
    errno = 0;
    if (proc_pidinfo(pid, PROC_PIDTBSDINFO, SPISOR_ENDING_TOO, told, (int)sizeof *told) == (int)sizeof *told) {
        return told->pbi_status == SZOMB ? SPISOR_PROCESS_ENDED : SPISOR_PROCESS_RUNNING;
    }
    return errno == ESRCH ? SPISOR_PROCESS_ENDED : SPISOR_PROCESS_UNTOLD;
}

#endif

#endif
