#ifndef SPISOR_WINDOWS_JOB_H
#define SPISOR_WINDOWS_JOB_H

#include <windows.h>

/** The job a run's child and what it starts belong to, and those of its processes that were told to end. */
typedef struct spisor_windows_job {
    HANDLE handle;
    HANDLE *ending;
    size_t ending_count;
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

/** Tells every process in the job to end with exit_code, which returns before they have. */
void spisor_windows_job_stop(spisor_windows_job *job, UINT exit_code);

/**
 * Stops what is left in the job and waits until all that was ever stopped in it has ended, for five seconds at most,
 * since the system may hold one in a call that nothing ends.
 *
 * @implNote The processes are waited for by handles taken before they are stopped: a job counts a process as gone while
 * its memory is still being given back.
 */
void spisor_windows_job_end(spisor_windows_job *job);

/** Closes the job; nothing for one that is not open. */
void spisor_windows_job_close(spisor_windows_job *job);

#endif
