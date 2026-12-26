#include <stdlib.h>
#include <string.h>

#include "program/state.h"

#define STOPPED_CODE 70

/** Ends the program as a power cut would at the step SPISOR_TEST_STOP names: recorded, read, registered or settled. */
void program_reached(const char *step) {
    const char *asked = getenv("SPISOR_TEST_STOP");
    if (asked != NULL && strcmp(asked, step) == 0) {
        _Exit(STOPPED_CODE);
    }
}
