#include "windows_job.h"

#include <string.h>

#include "allocation.h"

#define LONGEST_WAIT_MILLISECONDS 10

/** Room for processes that join the job between the question how many there are and the one which. */
#define SPARE_PROCESSES 16

typedef union job_ids {
    JOBOBJECT_BASIC_PROCESS_ID_LIST list;
    unsigned char room[sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) + SPISOR_WINDOWS_JOB_ROOM * sizeof(ULONG_PTR)];
} job_ids;

static int limit_job(HANDLE job, DWORD flags) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
    memset(&limits, 0, sizeof limits);
    limits.BasicLimitInformation.LimitFlags = flags;
    limits.BasicLimitInformation.ActiveProcessLimit = 1;
    return SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits) != 0;
}

int spisor_windows_job_open(spisor_windows_job *job) {
    memset(job, 0, sizeof *job);
    job->handle = CreateJobObjectW(NULL, NULL);
    if (job->handle != NULL &&
        !limit_job(job->handle, JOB_OBJECT_LIMIT_BREAKAWAY_OK | JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE)) {
        spisor_windows_job_close(job);
    }
    return job->handle != NULL;
}

void spisor_windows_job_let_go(spisor_windows_job *job) {
    limit_job(job->handle, JOB_OBJECT_LIMIT_BREAKAWAY_OK);
}

static DWORD running_processes(HANDLE job) {
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION told;
    memset(&told, 0, sizeof told);
    return QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &told, sizeof told, NULL)
               ? told.ActiveProcesses
               : MAXDWORD;
}

static spisor_windows_ending *ending_at(spisor_windows_job *job, size_t index) {
    return index < SPISOR_WINDOWS_JOB_ROOM ? &job->first[index] : &job->more[index - SPISOR_WINDOWS_JOB_ROOM];
}

static int is_kept(spisor_windows_job *job, DWORD id) {
    for (size_t index = 0; index < job->count; index++) {
        if (ending_at(job, index)->id == id) {
            return 1;
        }
    }
    return 0;
}

/** Makes room for one more; 0 when memory runs out. */
static int has_room(spisor_windows_job *job) {
    if (job->count < SPISOR_WINDOWS_JOB_ROOM) {
        return 1;
    }
    size_t more = job->count - SPISOR_WINDOWS_JOB_ROOM + 1;
    spisor_windows_ending *grown = spisor_memory_reallocate(job->more, more * sizeof *grown);
    job->more = grown == NULL ? job->more : grown;
    return grown != NULL;
}

/** Keeps a handle of the process with this id where it can be had, unless the id has passed to one outside the job. */
static void keep(spisor_windows_job *job, DWORD id) {
    BOOL is_member = FALSE;
    if (is_kept(job, id)) {
        return;
    }
    HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);
    if (process == NULL) {
        return;
    }
    if ((IsProcessInJob(process, job->handle, &is_member) && !is_member) || !has_room(job)) {
        CloseHandle(process);
    } else {
        *ending_at(job, job->count++) = (spisor_windows_ending){id, process};
    }
}

/** Reads which processes run in the job into ids of that many bytes; whether all of them are in it. */
static int read_ids(HANDLE job, JOBOBJECT_BASIC_PROCESS_ID_LIST *ids, size_t bytes) {
    memset(ids, 0, bytes);
    return QueryInformationJobObject(job, JobObjectBasicProcessIdList, ids, (DWORD)bytes, NULL) != 0;
}

static void keep_listed(spisor_windows_job *job, const JOBOBJECT_BASIC_PROCESS_ID_LIST *ids) {
    for (DWORD index = 0; index < ids->NumberOfProcessIdsInList; index++) {
        keep(job, (DWORD)ids->ProcessIdList[index]);
    }
}

static void keep_running(spisor_windows_job *job) {
    job_ids few;
    if (read_ids(job->handle, &few.list, sizeof few)) {
        keep_listed(job, &few.list);
    } else {
        size_t bytes = sizeof few + ((size_t)few.list.NumberOfAssignedProcesses + SPARE_PROCESSES) * sizeof(ULONG_PTR);
        JOBOBJECT_BASIC_PROCESS_ID_LIST *many = spisor_memory_allocate(bytes);
        if (many != NULL) {
            read_ids(job->handle, many, bytes);
        }
        keep_listed(job, many != NULL ? many : &few.list);
        spisor_memory_release(many);
    }
}

/** @implNote A process started after the look at who is there would be ended with nobody waiting for it. */
static void close_to_others(HANDLE job) {
    limit_job(job, JOB_OBJECT_LIMIT_BREAKAWAY_OK | JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS);
}

void spisor_windows_job_stop(spisor_windows_job *job, UINT exit_code) {
    close_to_others(job->handle);
    keep_running(job);
    TerminateJobObject(job->handle, exit_code);
}

/** The first that has not ended of those a handle was kept of; NULL when all have. */
static HANDLE first_running(spisor_windows_job *job) {
    for (size_t index = 0; index < job->count; index++) {
        HANDLE process = ending_at(job, index)->process;
        if (WaitForSingleObject(process, 0) != WAIT_OBJECT_0) {
            return process;
        }
    }
    return NULL;
}

/** @implNote A process is waited for itself where one is known, since a sleep takes a whole tick of the system's clock. */
static void wait_a_moment(HANDLE running) {
    if (running != NULL) {
        WaitForSingleObject(running, LONGEST_WAIT_MILLISECONDS);
    } else {
        Sleep(1);
    }
}

int spisor_windows_job_end(spisor_windows_job *job, ULONGLONG until) {
    for (;;) {
        spisor_windows_job_stop(job, 1);
        HANDLE running = first_running(job);
        if (running == NULL && running_processes(job->handle) == 0) {
            return 1;
        }
        if (GetTickCount64() >= until) {
            return 0;
        }
        wait_a_moment(running);
    }
}

void spisor_windows_job_close(spisor_windows_job *job) {
    for (size_t index = 0; index < job->count; index++) {
        CloseHandle(ending_at(job, index)->process);
    }
    spisor_memory_release(job->more);
    if (job->handle != NULL) {
        CloseHandle(job->handle);
    }
    memset(job, 0, sizeof *job);
}
