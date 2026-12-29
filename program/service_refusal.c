#include "program/service_refusal.h"

#include "cli/refusal.h"
#include "spisor/allocation.h"

static cJSON *refusal_of(const char *name, spisor_status status, const char *detail, const char *fix) {
    const char *declined[] = {"a service of ", name, " declined and did not say why"};
    const char *unknown[] = {"it cannot be known whether a service of ", name, " did what it was asked"};
    if (detail != NULL) {
        return cli_refusal(&detail, 1, fix);
    }
    return cli_refusal(status == SPISOR_OUTCOME_UNKNOWN ? unknown : declined, 3, fix);
}

static char *fix_of(const char *name, spisor_status status, const char *fix) {
    const char *report[] = {"report it as a fault of ", name};
    if (fix != NULL) {
        return spisor_memory_duplicate_text(fix);
    }
    return status == SPISOR_OUTCOME_UNKNOWN
               ? spisor_memory_duplicate_text("look whether it was done before you ask again")
               : spisor_joined_text(report, 2);
}

cJSON *spisor_program_service_refusal(const char *name, spisor_status status, const spisor_refusal *refusal) {
    if (status == SPISOR_OUT_OF_MEMORY) {
        return NULL;
    }
    char *fix = fix_of(name, status, refusal->fix);
    cJSON *said = fix == NULL ? NULL : refusal_of(name, status, refusal->detail, fix);
    spisor_memory_release(fix);
    return said;
}
