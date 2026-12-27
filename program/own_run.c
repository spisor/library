#include "own_run.h"

#include "host_path.h"
#include "json_members.h"
#include "json_service.h"
#include "refusal_json.h"
#include "run_records.h"
#include "spisor/allocation.h"

#define RECORD_FIX "check that the folder can be written to, then start it again"

static void stamp(void *context) {
    const spisor_program *program = context;
    runtime_stamp_run(program->state, program->place.id, program->run.record, program->run.run,
                      RUNTIME_DEFAULT_CHECK_MILLISECONDS, NULL);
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
    int is_kept = runtime_start_stamping(&run->stamper, stamp, program);
    if (!is_kept) {
        *refusal = runtime_refusal("the system starts no further thread for this program", "close some programs, then "
                                                                                           "start it again");
    }
    return is_kept;
}

int program_add_to_run(spisor_program *program, const cJSON *libraries, cJSON **refusal) {
    program_run *run = &program->run;
    int added = 1;
    const cJSON *library;
    spisor_mutex_lock(&run->stamper.mutex);
    cJSON_ArrayForEach(library, libraries) {
        added = added && cJSON_AddStringToObject(run->run, library->string, runtime_json_text(library, "version")) != NULL;
    }
    runtime_run_stamp stamped = !added ? RUNTIME_RUN_OUT_OF_MEMORY
                                       : runtime_stamp_run(program->state, program->place.id, run->record, run->run,
                                                           RUNTIME_DEFAULT_CHECK_MILLISECONDS, NULL);
    spisor_mutex_unlock(&run->stamper.mutex);
    *refusal = stamped == RUNTIME_RUN_STAMPED || stamped == RUNTIME_RUN_OUT_OF_MEMORY ? NULL : unwritable(program);
    return stamped == RUNTIME_RUN_STAMPED;
}

void program_finish_run(spisor_program *program) {
    program_run *run = &program->run;
    runtime_end_stamping(&run->stamper);
    if (run->record != NULL) {
        runtime_remove_run_record(program->state, program->place.id, run->record);
    }
    spisor_memory_release(run->record);
    run->record = NULL;
    cJSON_Delete(run->run);
    run->run = NULL;
}
