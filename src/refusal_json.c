#include "refusal_json.h"
#include "allocation.h"


cJSON *spisor_refusal_json(const char *const *parts, size_t count, const char *fix) {
    char *message = spisor_joined_text(parts, count);
    cJSON *refusal = message == NULL ? NULL : cJSON_CreateObject();
    if (refusal != NULL && (cJSON_AddStringToObject(refusal, "message", message) == NULL ||
                            cJSON_AddStringToObject(refusal, "fix", fix) == NULL)) {
        cJSON_Delete(refusal);
        refusal = NULL;
    }
    spisor_memory_release(message);
    return refusal;
}
