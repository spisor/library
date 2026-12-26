#ifndef PROGRAM_LAYER_JSON_H
#define PROGRAM_LAYER_JSON_H

#include <stddef.h>

#include "cJSON.h"
#include "runtime/environment.h"
#include "runtime/hosts.h"

/** Variables as an object of strings, the first of a name given twice kept; NULL when memory runs out. */
cJSON *program_variables_json(const runtime_variable *variables, size_t count);

/** How a layer is started, {language, hostId, executable, arguments, environment}; NULL when memory runs out. */
cJSON *program_layer_json(const runtime_hosts_layer *layer);

#endif
