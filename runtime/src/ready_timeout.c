#include "ready_timeout.h"

#if defined(RUNTIME_READY_TIMEOUT_TEST_HOOK)
#include <stdlib.h>
#endif

#define READY_TIMEOUT_MILLISECONDS 10000u

double runtime_wait_of(double milliseconds) {
#if defined(RUNTIME_READY_TIMEOUT_TEST_HOOK)
    const char *hurry = getenv("SPISOR_TEST_HURRY");
    double divisor = hurry == NULL ? 0 : strtod(hurry, NULL);
    return divisor > 1 ? milliseconds / divisor : milliseconds;
#else
    return milliseconds;
#endif
}

unsigned runtime_ready_timeout_milliseconds(void) {
#if defined(RUNTIME_READY_TIMEOUT_TEST_HOOK)
    const char *overridden = getenv("SPISOR_TEST_READY_TIMEOUT");
    unsigned long milliseconds = overridden == NULL ? 0 : strtoul(overridden, NULL, 10);
    return milliseconds == 0 ? READY_TIMEOUT_MILLISECONDS : (unsigned)milliseconds;
#else
    return READY_TIMEOUT_MILLISECONDS;
#endif
}
