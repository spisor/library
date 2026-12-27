#include "host_life.h"

#include <math.h>

#include "alive_stamp.h"
#include "process_alive.h"
#include "thread.h"

static int is_named_process(const runtime_holders_record *holders) {
    return holders->process_start > 0 ? runtime_is_process(holders->pid, holders->process_start)
                                      : !isnan(holders->pid) && runtime_process_is_alive(holders->pid);
}

/** time unless it is still to come, which only one of the machine's run before this one is; NaN then. */
static double of_this_run(double time, double now) {
    return time <= now ? time : NAN;
}

/** Whether the process is known to have started and has neither become ready nor had a turn. */
static int is_unready(const runtime_holders_record *holders, const cJSON *own) {
    int is_before_ready = own == NULL ? isnan(holders->check_milliseconds)
                                      : cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(own, "planned"));
    return holders->process_start > 0 && is_before_ready;
}

runtime_host_life runtime_life_of_host(const runtime_holders_record *holders, const cJSON *published) {
    const cJSON *own = runtime_number_or_nan(published, "pid") == holders->pid ? published : NULL;
    double now = runtime_clock_milliseconds();
    double stamped = of_this_run(holders->alive_awake, now);
    double said = of_this_run(runtime_number_or_nan(own, "publishedAwake"), now);
    if (!is_named_process(holders)) {
        return HOST_GONE;
    }
    if (runtime_is_stamp_fresh(holders->pid, fmax(stamped, said), holders->check_milliseconds, now)) {
        return HOST_HEARD;
    }
    double began = own == NULL ? stamped : said;
    return is_unready(holders, own) && now - began <= RUNTIME_LONGEST_START_MILLISECONDS ? HOST_STARTING : HOST_SILENT;
}

int runtime_is_host_running(const runtime_holders_record *holders, const cJSON *published) {
    runtime_host_life life = runtime_life_of_host(holders, published);
    return life == HOST_HEARD || life == HOST_STARTING;
}
