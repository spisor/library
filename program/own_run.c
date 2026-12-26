#include "own_run.h"

#include "host_path.h"
#include "json_members.h"
#include "json_service.h"
#include "refusal_json.h"
#include "run_records.h"
#include "spisor/allocation.h"

#define RECORD_FIX "check that the folder can be written to, then start it again"

static void stamp_until_over(void *argument) {
    spisor_program *program = argument;
    program_run *run = &program->run;
    spisor_mutex_lock(&run->mutex);
    double due = runtime_clock_milliseconds() + RUNTIME_DEFAULT_CHECK_MILLISECONDS;
    while (!run->is_over) {
        double left = due - runtime_clock_milliseconds();
        if (left > 0) {
            runtime_condition_wait_for(&run->wake, &run->mutex, left);
            continue;
        }
        runtime_stamp_run(program->state, program->place.id, run->record, run->run, RUNTIME_DEFAULT_CHECK_MILLISECONDS,
                          NULL);
        due = runtime_clock_milliseconds() + RUNTIME_DEFAULT_CHECK_MILLISECONDS;
    }
    spisor_mutex_unlock(&run->mutex);
}

static cJSON *unwritable(const spisor_program *program) {
    const char *parts[3] = {"it could not be recorded in ", program->state,
                            " that this program runs, so an update could take it away meanwhile"};
    return spisor_refusal_json(parts, 3, RECORD_FIX);
}

int program_start_run(spisor_program *program, cJSON **refusal) {
    program_run *run = &program->run;
    spisor_prepared_path removal;
    int out_of_memory = 0;
    run->run = cJSON_CreateObject();
    if (run->run == NULL || cJSON_AddStringToObject(run->run, program->place.id, program->place.version) == NULL) {
        return 0;
    }
    run->record = runtime_record_run(program->state, program->place.id, run->run, RUNTIME_DEFAULT_CHECK_MILLISECONDS,
                                     &removal, &out_of_memory);
    if (run->record == NULL) {
        *refusal = out_of_memory ? NULL : unwritable(program);
        return 0;
    }
    spisor_release_prepared_path(&removal);
    runtime_condition_init(&run->wake);
    run->is_stamped = runtime_thread_start_beside_signals(&run->thread, stamp_until_over, program);
    if (!run->is_stamped) {
        runtime_condition_destroy(&run->wake);
        *refusal = runtime_refusal("the system starts no further thread for this program", "close some programs, then "
                                                                                           "start it again");
    }
    return run->is_stamped;
}

int program_add_to_run(spisor_program *program, const cJSON *libraries, cJSON **refusal) {
    program_run *run = &program->run;
    int added = 1;
    const cJSON *library;
    spisor_mutex_lock(&run->mutex);
    cJSON_ArrayForEach(library, libraries) {
        added = added && cJSON_AddStringToObject(run->run, library->string, runtime_json_text(library, "version")) != NULL;
    }
    runtime_run_stamp stamped = !added ? RUNTIME_RUN_OUT_OF_MEMORY
                                       : runtime_stamp_run(program->state, program->place.id, run->record, run->run,
                                                           RUNTIME_DEFAULT_CHECK_MILLISECONDS, NULL);
    spisor_mutex_unlock(&run->mutex);
    *refusal = stamped == RUNTIME_RUN_STAMPED || stamped == RUNTIME_RUN_OUT_OF_MEMORY ? NULL : unwritable(program);
    return stamped == RUNTIME_RUN_STAMPED;
}

void program_finish_run(spisor_program *program) {
    program_run *run = &program->run;
    if (run->is_stamped) {
        spisor_mutex_lock(&run->mutex);
        run->is_over = 1;
        runtime_condition_wake_all(&run->wake);
        spisor_mutex_unlock(&run->mutex);
        runtime_thread_join(&run->thread);
        runtime_condition_destroy(&run->wake);
        run->is_stamped = 0;
    }
    if (run->record != NULL) {
        runtime_remove_run_record(program->state, program->place.id, run->record);
    }
    spisor_memory_release(run->record);
    run->record = NULL;
    cJSON_Delete(run->run);
    run->run = NULL;
}
