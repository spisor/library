#ifndef HOST_SERVICE_H
#define HOST_SERVICE_H

#include <stddef.h>

#include "cJSON.h"

/** The string member name of object, or NULL. */
const char *host_text(const cJSON *object, const char *name);

#endif
