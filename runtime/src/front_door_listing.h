#ifndef RUNTIME_FRONT_DOOR_LISTING_H
#define RUNTIME_FRONT_DOOR_LISTING_H

#include "cJSON.h"

/**
 * What the front door serving at base_url answers a GET of `listing`, the standard's `modelVariables.listing`: its
 * models as {data: [{id, ...}]}. NULL when it answers no 2xx with JSON within deadline_milliseconds.
 *
 * @implNote The front door is asked, never a catalog or the stored map: only the providers it holds know their models,
 * and only its own routing knows which of them answers a tier. It waits for a provider still listing its models as long
 * as it does for any request.
 */
cJSON *runtime_front_door_listing(const char *base_url, const char *listing, unsigned deadline_milliseconds);

/** The model {id, ...} the same front door answers a request for `name` with, a word of ASCII letters, digits and _; NULL for none. */
cJSON *runtime_front_door_model(const char *base_url, const char *listing, const char *name, unsigned deadline_milliseconds);

/** The entry the listing holds for the model id, NULL for none or a NULL listing. */
const cJSON *runtime_listed_model(const cJSON *listing, const char *id);

#endif
