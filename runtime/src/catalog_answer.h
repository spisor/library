#ifndef RUNTIME_CATALOG_ANSWER_H
#define RUNTIME_CATALOG_ANSWER_H

#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"

/** Sets *refusal to the refusal of an argument that carries no usable member and answers NULL; *refusal is NULL out of memory. */
cJSON *runtime_catalog_refuse_member(const char *member, const char *shape, cJSON **refusal);

#endif
