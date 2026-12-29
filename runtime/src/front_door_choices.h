#ifndef RUNTIME_FRONT_DOOR_CHOICES_H
#define RUNTIME_FRONT_DOOR_CHOICES_H

#include "cJSON.h"

/** The member, true, of a plugin's choice that its loader leaves out although the user enabled it. */
#define RUNTIME_LEFT_OUT "leftOut"

/**
 * settings as the host of registration reads them, a copy: every plugin whose manifest declares `frontDoor`, itself a
 * host's front door, and which this one does not require has RUNTIME_LEFT_OUT set in place of its `enabled`. A host that
 * runs no session of plugins, or NULL, reads them as they are, settings that are no object as empty ones. NULL when
 * memory runs out.
 *
 * @implNote Every host reads the portable settings, so a front door enabled there would else listen in the session of
 * another one's application. Its own manifest says what it is, so nothing is asked of hosts removed since.
 */
cJSON *runtime_settings_of_host(const cJSON *settings, const cJSON *registration, const char *cache);

/** runtime_settings_of_host with the registration host_id has under state, none when it cannot be read. */
cJSON *runtime_settings_of_registered(const cJSON *settings, const char *state, const char *host_id, const char *cache);

#endif
