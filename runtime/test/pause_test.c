#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stddef.h>

#include "check.h"
#include "pause.h"

#if defined(_WIN32)
#include <windows.h>
#define elapsed_clock_milliseconds() ((double)GetTickCount64())
#else
#include "monotonic_clock.h"
#define elapsed_clock_milliseconds() runtime_monotonic_milliseconds()
#endif

#define PROMPT_MILLISECONDS 1000.0

static void a_pause_of_zero_or_less_returns_at_once(void) {
    long delays[] = {-1, -1500, 0};
    double started = elapsed_clock_milliseconds();
    for (size_t index = 0; index < sizeof delays / sizeof delays[0]; index++) {
        runtime_pause_milliseconds(delays[index]);
    }
    CHECK(elapsed_clock_milliseconds() - started < PROMPT_MILLISECONDS);
}

static void a_positive_pause_sleeps(void) {
    double started = elapsed_clock_milliseconds();
    runtime_pause_milliseconds(50);
    CHECK(elapsed_clock_milliseconds() - started >= 30.0);
}

int main(void) {
    a_pause_of_zero_or_less_returns_at_once();
    a_positive_pause_sleeps();
    return check_summary("pause_test");
}
