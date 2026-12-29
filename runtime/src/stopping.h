#ifndef RUNTIME_STOPPING_H
#define RUNTIME_STOPPING_H

#include <stddef.h>

#include "download/cancel.h"

/**
 * Whether work that takes a stop was asked to end early; NULL stands for work nobody stops.
 *
 * @implNote download's own token is the stop of a whole piece of work, since the work fetches one file after another and a
 * token serves one transfer at a time.
 */
static inline int runtime_is_stopped(download_cancel *stop) {
    return stop != NULL && download_cancel_is_stopped(stop);
}

#endif
