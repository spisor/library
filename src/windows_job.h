#ifndef SPISOR_WINDOWS_JOB_H
#define SPISOR_WINDOWS_JOB_H

#include <windows.h>

/** How many processes a job is waited for without memory for more. */
#define SPISOR_WINDOWS_JOB_ROOM 64

/** A process that was told to end, whose id names no other while its handle is open. */
typedef struct spisor_windows_ending {
    DWORD id;
    HANDLE process;
} spisor_windows_ending;

/** The job a run's child and what it starts belong to, and those of its processes that were told to end. */
typedef struct spisor_windows_job {
    HANDLE handle;
    spisor_windows_ending first[SPISOR_WINDOWS_JOB_ROOM];
    spisor_windows_ending *more;
    size_t count;
} spisor_windows_job;

/**
 * Opens a job a descendant may leave by asking to (CREATE_BREAKAWAY_FROM_JOB), as one leaves a process group with setsid,
 * so a host an action starts to outlive it, as processes.hold starts one, does; 0 when none could be made. Its one handle
 * is this process's, never inherited, and every process still in the job ends when it closes: when the run ends, or
 * when this process ends however it ends.
 */
int spisor_windows_job_open(spisor_windows_job *job);

/** Has the job let what is left in it go on once it is closed. */
void spisor_windows_job_let_go(spisor_windows_job *job);

/** Tells every process in the job to end with exit_code, which returns before they have; no other joins it from then on. */
void spisor_windows_job_stop(spisor_windows_job *job, UINT exit_code);

/**
 * Stops what is left in the job, again with each look, and waits until all that was ever stopped in it has ended: 1 then,
 * and 0 when that is not known by `until`, a GetTickCount64.
 *
 * @implNote The processes are waited for by handles taken before they are stopped: a job counts a process as gone while
 * its memory is still being given back. For one that lets nobody open it, or past SPISOR_WINDOWS_JOB_ROOM without memory
 * for more, the job's count is all there is.
 */
int spisor_windows_job_end(spisor_windows_job *job, ULONGLONG until);

/** Closes the job; nothing for one that is not open. */
void spisor_windows_job_close(spisor_windows_job *job);

#endif
