#ifndef RUNTIME_FETCH_STOPPABLE_H
#define RUNTIME_FETCH_STOPPABLE_H

#include "download/cancel.h"
#include "runtime/fetch.h"

/**
 * fetch's get, refused at once, with nothing of the file left, when stop is stopped from any thread; NULL for a fetch
 * nobody stops.
 */
spisor_status runtime_fetch_stoppable(const runtime_fetch_get_argument *argument, download_cancel *stop,
                                      runtime_fetch_get_answer *answer, spisor_refusal *refusal);

#endif
