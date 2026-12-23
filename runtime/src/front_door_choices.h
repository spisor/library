#ifndef RUNTIME_FRONT_DOOR_CHOICES_H
#define RUNTIME_FRONT_DOOR_CHOICES_H

#include "cJSON.h"

/**
 * settings as the loader of standard reads them, a copy: without the `enabled` of every plugin whose manifest declares
 * `frontDoor`, itself a loader's front door, and which standard does not require. A standard that is no loader's, one
 * without `plugins`, or NULL, reads them as they are, settings that are no object as empty ones. NULL when memory runs
 * out.
 *
 * @implNote Every loader reads the portable settings, so a front door enabled there would else listen in the session of
 * another loader's application. Its own manifest says what it is, so nothing is asked of loaders removed since.
 */
cJSON *runtime_settings_of_standard(const cJSON *settings, const cJSON *standard, const char *cache);

/** runtime_settings_of_standard with the standard host_id carries installed at version, NULL for none. */
cJSON *runtime_settings_of_loader(const cJSON *settings, const char *cache, const char *host_id, const char *version);

#endif
