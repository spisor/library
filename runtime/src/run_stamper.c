#include "run_stamper.h"

#include "file_times.h"
#include "run_records.h"

#define LOOK_MILLISECONDS 250.0

static int is_due(double stamped) {
    double age = runtime_now_milliseconds() - stamped;
    return age < 0 || age >= RUNTIME_DEFAULT_CHECK_MILLISECONDS;
}

static void stamp_until_over(void *argument) {
    runtime_run_stamper *stamper = argument;
    spisor_mutex_lock(&stamper->mutex);
    while (!stamper->is_over) {
        if (is_due(stamper->stamped)) {
            stamper->stamp(stamper->context);
            stamper->stamped = runtime_now_milliseconds();
        }
        runtime_condition_wait_for(&stamper->wake, &stamper->mutex, LOOK_MILLISECONDS);
    }
    spisor_mutex_unlock(&stamper->mutex);
}

int runtime_start_stamping(runtime_run_stamper *stamper, void (*stamp)(void *context), void *context) {
    *stamper = (runtime_run_stamper){.stamp = stamp, .context = context, .mutex = SPISOR_MUTEX_INIT};
    stamper->stamped = runtime_now_milliseconds();
    runtime_condition_init(&stamper->wake);
    stamper->is_started = runtime_thread_start_beside_signals(&stamper->thread, stamp_until_over, stamper);
    if (!stamper->is_started) {
        runtime_condition_destroy(&stamper->wake);
    }
    return stamper->is_started;
}

void runtime_end_stamping(runtime_run_stamper *stamper) {
    if (!stamper->is_started) {
        return;
    }
    spisor_mutex_lock(&stamper->mutex);
    stamper->is_over = 1;
    runtime_condition_wake_all(&stamper->wake);
    spisor_mutex_unlock(&stamper->mutex);
    runtime_thread_join(&stamper->thread);
    runtime_condition_destroy(&stamper->wake);
    stamper->is_started = 0;
}
