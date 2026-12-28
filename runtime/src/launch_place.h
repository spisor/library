#ifndef RUNTIME_LAUNCH_PLACE_H
#define RUNTIME_LAUNCH_PLACE_H

#include "cJSON.h"

/**
 * Whom and where a program starts something for: its environment, an object of strings, and the folders of the install.
 */
typedef struct runtime_launch_place {
    cJSON *environment;
    const char *portable;
    const char *state;
    const char *cache;
} runtime_launch_place;

/** {places: {portable, state, cache}} of place, freed by the caller; NULL when memory runs out. */
cJSON *runtime_places_argument(const runtime_launch_place *place);

/** fix as the user of the install can run it, with the path of its spisor-host; freed, NULL when memory runs out. */
char *runtime_runnable_fix(const runtime_launch_place *place, const char *fix);

/**
 * text, which may hold more than a fix, with every fix in it as runtime_runnable_fix names one; freed, NULL out of
 * memory.
 */
char *runtime_runnable_text(const runtime_launch_place *place, const char *text);

#endif
