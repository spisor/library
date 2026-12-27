#include "host_life.h"

#include <math.h>

#include "alive_stamp.h"
#include "process_alive.h"

static int is_named_process(const runtime_holders_record *holders) {
    return holders->process_start > 0 ? runtime_is_process(holders->pid, holders->process_start)
                                      : !isnan(holders->pid) && runtime_process_is_alive(holders->pid);
}

/** When own, the ready record of the process itself, was published; NaN for none, and for a time still to come. */
static double published_at(const cJSON *own, double now) {
    double published = runtime_number_or_nan(own, "publishedAt");
    return published <= now ? published : NAN;
}

/** Whether the process is known to have started and has neither become ready nor had a turn. */
static int is_unready(const runtime_holders_record *holders, const cJSON *own) {
    int is_before_ready = own == NULL ? isnan(holders->check_milliseconds)
                                      : cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(own, "planned"));
    return holders->process_start > 0 && is_before_ready;
}

runtime_host_life runtime_life_of_host(const runtime_holders_record *holders, const cJSON *published, double now) {
    const cJSON *own = runtime_number_or_nan(published, "pid") == holders->pid ? published : NULL;
    if (!is_named_process(holders)) {
        return HOST_GONE;
    }
    if (runtime_is_stamp_fresh(holders->pid, fmax(holders->alive_at, published_at(own, now)), holders->check_milliseconds,
                               now)) {
        return HOST_HEARD;
    }
    double began = own == NULL ? holders->alive_at : runtime_number_or_nan(own, "publishedAt");
    return is_unready(holders, own) && now - began <= RUNTIME_LONGEST_START_MILLISECONDS ? HOST_STARTING : HOST_SILENT;
}

int runtime_is_host_running(const runtime_holders_record *holders, const cJSON *published, double now) {
    runtime_host_life life = runtime_life_of_host(holders, published, now);
    return life == HOST_HEARD || life == HOST_STARTING;
}
