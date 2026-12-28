#include "windows_job.h"

#include <string.h>

#include "allocation.h"

#define ENDING_MILLISECONDS 5000
/** Room for processes that join the job between the question how many there are and the one which. */
#define SPARE_PROCESSES 16

static int limit_job(HANDLE job, DWORD flags) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
    memset(&limits, 0, sizeof limits);
    limits.BasicLimitInformation.LimitFlags = flags;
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
               : 0;
}

/** The ids of what runs in the job, freed; NULL when nothing does, or when memory ran out. */
static JOBOBJECT_BASIC_PROCESS_ID_LIST *running_ids(HANDLE job) {
    DWORD count = running_processes(job);
    size_t bytes = sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) + (count + SPARE_PROCESSES) * sizeof(ULONG_PTR);
    JOBOBJECT_BASIC_PROCESS_ID_LIST *ids = count == 0 ? NULL : spisor_memory_allocate_zeroed(1, bytes);
    if (ids != NULL && !QueryInformationJobObject(job, JobObjectBasicProcessIdList, ids, (DWORD)bytes, NULL) &&
        GetLastError() != ERROR_MORE_DATA) {
        ids->NumberOfProcessIdsInList = 0;
    }
    return ids;
}

/** Whether process, whose id may have passed to another meanwhile, is one of the job. */
static int is_member(HANDLE process, HANDLE job) {
    BOOL is_in = FALSE;
    return process != NULL && IsProcessInJob(process, job, &is_in) && is_in;
}

static void keep_running(spisor_windows_job *job) {
    JOBOBJECT_BASIC_PROCESS_ID_LIST *ids = running_ids(job->handle);
    size_t count = ids == NULL ? 0 : ids->NumberOfProcessIdsInList;
    HANDLE *kept = count == 0 ? NULL : spisor_memory_allocate_zeroed(job->ending_count + count, sizeof *kept);
    if (kept != NULL) {
        if (job->ending_count > 0) {
            memcpy(kept, job->ending, job->ending_count * sizeof *kept);
        }
        spisor_memory_release(job->ending);
        job->ending = kept;
        for (size_t index = 0; index < count; index++) {
            HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                                         (DWORD)ids->ProcessIdList[index]);
            if (is_member(process, job->handle)) {
                kept[job->ending_count++] = process;
            } else if (process != NULL) {
                CloseHandle(process);
            }
        }
    }
    spisor_memory_release(ids);
}

void spisor_windows_job_stop(spisor_windows_job *job, UINT exit_code) {
    keep_running(job);
    TerminateJobObject(job->handle, exit_code);
}

void spisor_windows_job_end(spisor_windows_job *job) {
    ULONGLONG until = GetTickCount64() + ENDING_MILLISECONDS;
    spisor_windows_job_stop(job, 1);
    for (size_t index = 0; index < job->ending_count; index++) {
        ULONGLONG now = GetTickCount64();
        WaitForSingleObject(job->ending[index], now < until ? (DWORD)(until - now) : 0);
    }
    while (running_processes(job->handle) > 0 && GetTickCount64() < until) {
        Sleep(1);
    }
}

void spisor_windows_job_close(spisor_windows_job *job) {
    for (size_t index = 0; index < job->ending_count; index++) {
        CloseHandle(job->ending[index]);
    }
    spisor_memory_release(job->ending);
    if (job->handle != NULL) {
        CloseHandle(job->handle);
    }
    memset(job, 0, sizeof *job);
}
