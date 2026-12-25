#include "kept_format.h"

#define FORMAT_MEMBER "format"

int runtime_is_known_format(const cJSON *file) {
    const cJSON *format = cJSON_GetObjectItemCaseSensitive(file, FORMAT_MEMBER);
    return format == NULL || (cJSON_IsNumber(format) && format->valuedouble == RUNTIME_KEPT_FORMAT);
}
