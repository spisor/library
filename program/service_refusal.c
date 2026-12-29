#include "program/service_refusal.h"

#include "cli/refusal.h"
#include "spisor/allocation.h"

static cJSON *refusal_of(const char *name, const char *detail, const char *fix) {
    const char *unsaid[] = {"a service of ", name, " declined and did not say why"};
    return detail == NULL ? cli_refusal(unsaid, 3, fix) : cli_refusal(&detail, 1, fix);
}

cJSON *spisor_program_service_refusal(const char *name, spisor_status status, const spisor_refusal *refusal) {
    const char *report[] = {"report it as a fault of ", name};
    if (status == SPISOR_OUT_OF_MEMORY) {
        return NULL;
    }
    char *fix = refusal->fix == NULL ? spisor_joined_text(report, 2) : spisor_memory_duplicate_text(refusal->fix);
    cJSON *said = fix == NULL ? NULL : refusal_of(name, refusal->detail, fix);
    spisor_memory_release(fix);
    return said;
}
