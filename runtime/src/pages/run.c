#include "pages/run.h"

#include "spisor/allocation.h"
#include "spisor/mutex.h"
#include "thread.h"

struct runtime_pages_run {
    const terminal_writer *writer;
    runtime_pages_work work;
    runtime_thread thread;
    spisor_mutex lock;
    int is_over;
    runtime_pages_ended ended;
};

static void run(void *argument) {
    runtime_pages_run *run = argument;
    const terminal_writer *writer = run->writer;
    run->ended.answer = run->work.perform(run->work.context, &run->ended.refusal);
    spisor_mutex_lock(&run->lock);
    run->is_over = 1;
    spisor_mutex_unlock(&run->lock);
    writer->changed(writer->context);
}

runtime_pages_run *runtime_pages_run_start(const terminal_writer *writer, const runtime_pages_work *work) {
    runtime_pages_run *started = spisor_memory_allocate_zeroed(1, sizeof *started);
    if (started != NULL) {
        started->writer = writer;
        started->work = *work;
        started->lock = (spisor_mutex)SPISOR_MUTEX_INIT;
    }
    if (started == NULL || !runtime_thread_start_beside_signals(&started->thread, run, started)) {
        work->release(work->context);
        spisor_memory_release(started);
        return NULL;
    }
    return started;
}

void runtime_pages_run_stop(runtime_pages_run *run) {
    if (run->work.stop != NULL) {
        run->work.stop(run->work.context);
    }
}

int runtime_pages_run_is_over(runtime_pages_run *run) {
    spisor_mutex_lock(&run->lock);
    int is_over = run->is_over;
    spisor_mutex_unlock(&run->lock);
    return is_over;
}

void runtime_pages_run_end(runtime_pages_run *run, runtime_pages_ended *ended) {
    runtime_thread_join(&run->thread);
    if (ended != NULL) {
        *ended = run->ended;
    } else {
        cJSON_Delete(run->ended.answer);
        cJSON_Delete(run->ended.refusal);
    }
    run->work.release(run->work.context);
    spisor_memory_release(run);
}
