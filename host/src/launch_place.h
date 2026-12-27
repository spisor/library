#ifndef HOST_LAUNCH_PLACE_H
#define HOST_LAUNCH_PLACE_H

#include "cJSON.h"

/** Whom and where a program starts something for: its environment, an object of strings, and the folders of the install. */
typedef struct host_launch_place {
    cJSON *environment;
    const char *portable;
    const char *state;
    const char *cache;
} host_launch_place;

/** {places: {portable, state, cache}} of place, freed by the caller; NULL when memory runs out. */
cJSON *host_places_argument(const host_launch_place *place);

/** fix as the user of the install can run it, with the path of its spisor-host; freed, NULL when memory runs out. */
char *host_runnable_fix(const host_launch_place *place, const char *fix);

/** text, which may hold more than a fix, with every fix in it as host_runnable_fix names one; freed, NULL out of memory. */
char *host_runnable_text(const host_launch_place *place, const char *text);

#endif
