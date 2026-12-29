#include "own_run.h"
#include "allocation.h"

#include <stdlib.h>
#include <string.h>

#include "active_set.h"
#include "boot_stub.h"
#include "host_output.h"
#include "install_run.h"
#include "cache_place.h"
#include "file_times.h"
#include "cli/own_executable.h"
#include "paths.h"
#include "refusal_json.h"
#include "runtime/processes.h"
#include "path_separator.h"

#define STAMP_MILLISECONDS 5000u

#if defined(_WIN32)
#include <windows.h>

#include "wide_path.h"
#endif

#if defined(_WIN32)

/**
 * The path the file system finally names for path, 8.3 names and links resolved, without the \\?\ prefix;
 * freed, NULL when it cannot be opened.
 */
static char *final_path(const char *path) {
    wchar_t *wide = spisor_wide_path(path);
    HANDLE handle = wide == NULL ? INVALID_HANDLE_VALUE
                                 : CreateFileW(wide, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                                               OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    spisor_memory_release(wide);
    if (handle == INVALID_HANDLE_VALUE) {
        return NULL;
    }
    wchar_t final[32768];
    DWORD length = GetFinalPathNameByHandleW(handle, final, 32768, VOLUME_NAME_DOS);
    CloseHandle(handle);
    if (length == 0 || length >= 32768) {
        return NULL;
    }
    const wchar_t *start = final;
    if (wcsncmp(final, L"\\\\?\\UNC\\", 8) == 0) {
        final[6] = L'\\';
        start = final + 6;
    } else if (wcsncmp(final, L"\\\\?\\", 4) == 0) {
        start = final + 4;
    }
    int bytes = WideCharToMultiByte(CP_UTF8, 0, start, -1, NULL, 0, NULL, NULL);
    char *narrow = bytes <= 0 ? NULL : spisor_memory_allocate((size_t)bytes);
    if (narrow != NULL) {
        WideCharToMultiByte(CP_UTF8, 0, start, -1, narrow, bytes, NULL, NULL);
    }
    return narrow;
}

#else

static char *final_path(const char *path) {
    return runtime_cache_resolve(path, NULL, 0);
}

#endif

static void report(const own_run *run, const char *executable, const char *problem) {
    const char *parts[5] = {"spisor cannot keep the ", run->id, " version it runs from a sweep: ", executable, problem};
    const char *way_out[5] = {"run ", run->id, " from <cache>/bundles/", run->id, "/<version>/, as spisor-boot does"};
    char *fix = spisor_joined_text(way_out, 5);
    host_say(run->caller, parts, 5, fix);
    spisor_memory_release(fix);
}

/** The version segment of the executable below the bundles of the program, freed; NULL outside it. */
static char *own_version(const own_run *run) {
    char *executable = cli_own_executable();
    const char *segments[2] = {"bundles", run->id};
    char *joined = runtime_cache_resolve(run->context->cache, segments, 2);
    char *folder = joined == NULL ? NULL : final_path(joined);
    char *resolved = executable == NULL ? NULL : final_path(executable);
    char *version = NULL;
    if (folder != NULL && resolved != NULL && runtime_cache_is_strictly_inside(folder, resolved)) {
        const char *start = resolved + strlen(folder) + 1;
        size_t length = 0;
        while (start[length] != 0 && !spisor_is_host_separator(start[length])) {
            length++;
        }
        version = start[length] == 0 ? NULL : spisor_memory_allocate(length + 1);
        if (version != NULL) {
            memcpy(version, start, length);
            version[length] = 0;
        } else {
            report(run, executable, " lies in the bundles folder but in no version of it");
        }
    }
    spisor_memory_release(resolved);
    spisor_memory_release(folder);
    spisor_memory_release(joined);
    spisor_memory_release(executable);
    return version;
}

static char *recorded(const own_run *run, const char *version) {
    const runtime_processes_definition *processes = runtime_processes_definition_of();
    runtime_item_version ran = {run->id, version};
    runtime_processes_record_argument argument = SPISOR_INIT(runtime_processes_record_argument);
    runtime_processes_record_answer answer = SPISOR_INIT(runtime_processes_record_answer);
    argument.state = run->context->state;
    argument.host_id = run->id;
    argument.run = version == NULL ? NULL : &ran;
    argument.run_count = version == NULL ? 0 : 1;
    argument.check_milliseconds = STAMP_MILLISECONDS;
    argument.record = run->record;
    char *copy = NULL;
    if (processes->record_run(processes->context, &argument, &answer, NULL) == SPISOR_OK) {
        copy = spisor_memory_allocate(strlen(answer.record) + 1);
    }
    if (copy != NULL) {
        strcpy(copy, answer.record);
    }
    processes->release_record_answer(processes->context, &answer);
    return copy;
}

static void stamp_until_over(void *argument) {
    own_run *run = argument;
    double due = runtime_clock_milliseconds() + STAMP_MILLISECONDS;
    spisor_mutex_lock(&run->mutex);
    while (!run->is_over) {
        double left = due - runtime_clock_milliseconds();
        if (left > 0) {
            runtime_condition_wait_for(&run->wake, &run->mutex, left);
            continue;
        }
        spisor_memory_release(recorded(run, run->version));
        due = runtime_clock_milliseconds() + STAMP_MILLISECONDS;
    }
    spisor_mutex_unlock(&run->mutex);
}

static void start_stamping(own_run *run) {
    run->is_over = 0;
    run->mutex = (spisor_mutex)SPISOR_MUTEX_INIT;
    runtime_condition_init(&run->wake);
    run->is_stamped = runtime_thread_start_beside_signals(&run->thread, stamp_until_over, run);
    if (!run->is_stamped) {
        runtime_condition_destroy(&run->wake);
        report(run, run->version, " is recorded, but the system starts no thread that keeps the record up to date");
    }
}

static void end_stamping(own_run *run) {
    if (!run->is_stamped) {
        return;
    }
    spisor_mutex_lock(&run->mutex);
    run->is_over = 1;
    runtime_condition_wake_all(&run->wake);
    spisor_mutex_unlock(&run->mutex);
    runtime_thread_join(&run->thread);
    runtime_condition_destroy(&run->wake);
    run->is_stamped = 0;
}

void host_start_own_run(own_run *run, const host_context *context, const host_caller *caller, const char *id) {
    run->context = context;
    run->caller = caller;
    run->id = id;
    run->record = NULL;
    run->is_stamped = 0;
    run->version = own_version(run);
    run->record = run->version == NULL ? NULL : recorded(run, run->version);
    if (run->record != NULL) {
        start_stamping(run);
    } else if (run->version != NULL) {
        report(run, run->version, " could not be recorded as running");
    }
}

int host_is_own_run_current(const own_run *run, cJSON **refusal) {
    int out_of_memory = 0;
    if (!runtime_is_set_usable(run->context->cache, refusal)) {
        return 0;
    }
    cJSON *set = run->version == NULL ? NULL : runtime_read_active_set(run->context->cache, &out_of_memory);
    const char *installed = runtime_active_version(set, run->id);
    int current = installed == NULL || strcmp(installed, run->version) == 0;
    if (!current) {
        const char *parts[1] = {"an update replaced the installed versions while this start began"};
        *refusal = spisor_refusal_json(parts, 1, "start it again");
    }
    cJSON_Delete(set);
    return current && !out_of_memory;
}

void host_finish_own_run(own_run *run) {
    end_stamping(run);
    spisor_memory_release(run->version);
    run->version = NULL;
    if (run->record == NULL) {
        return;
    }
    const runtime_processes_definition *processes = runtime_processes_definition_of();
    runtime_processes_remove_argument argument = SPISOR_INIT(runtime_processes_remove_argument);
    argument.state = run->context->state;
    argument.host_id = run->id;
    argument.record = run->record;
    processes->remove_runs(processes->context, &argument, NULL);
    spisor_memory_release(run->record);
    run->record = NULL;
}
