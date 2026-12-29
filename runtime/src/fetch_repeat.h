#ifndef RUNTIME_FETCH_REPEAT_H
#define RUNTIME_FETCH_REPEAT_H

#include "download/fetch.h"

/** The most times one fetch asks for its file. */
#define RUNTIME_FETCH_MOST_REQUESTS 5

/** What a server that fails is asked for, in the order runtime_fetch_wait_before_repeat reads the answer's values. */
extern const char *const runtime_fetch_repeat_headers[];

/**
 * Whether what ended the transfer may be gone when asked again: a 429, a 5xx but 501 and 505, a connection that broke,
 * stalled, was refused or was never made. Never another status, a file with the wrong bytes or too many of them, a time
 * that is over, or a name nobody resolves, which is a machine without a network.
 */
int runtime_fetch_is_passing(const download_answer *answer);

/** Whether the server answered the request with what lasts: the file, whatever it holds, or a status that is not passing. */
int runtime_fetch_is_lasting_answer(const download_answer *answer);

/**
 * How many milliseconds to wait before the next request, after requests of them were sent: 1, 2, 4 and 8 seconds, or
 * what the answer's Retry-After asks when that is longer, its seconds or its date read against now_milliseconds.
 */
double runtime_fetch_wait_before_repeat(const download_answer *answer, unsigned requests, double now_milliseconds);

/** Hears, on the thread that fetches, why a file is asked for again and after how many seconds. */
typedef void (*runtime_fetch_wait_listener)(const char *detail, unsigned seconds);

/** Has every wait of this process told to listener. Called before the first fetch; NULL, as at the start, tells none. */
void runtime_fetch_tell_waits(runtime_fetch_wait_listener listener);

void runtime_fetch_say_wait(const char *detail, double milliseconds);

/**
 * Makes the first pause that long and each next one twice the one before it; 0 restores the second.
 *
 * @implNote Defined only when SPISOR_FETCH_TEST_HOOKS is set.
 */
void runtime_fetch_use_first_pause(double milliseconds);

#endif
