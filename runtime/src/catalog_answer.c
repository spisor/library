#include "catalog_answer.h"

#include <stdio.h>

#include "json_service.h"

cJSON *runtime_catalog_refuse_member(const char *member, const char *shape, cJSON **refusal) {
    char message[256];
    char fix[512];
    snprintf(message, sizeof message, "the argument carries no usable %s", member);
    snprintf(fix, sizeof fix, "send %s as %s", member, shape);
    *refusal = runtime_refusal(message, fix);
    return NULL;
}

