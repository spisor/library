#include "cli/refusal.h"

#include "allocation.h"
#include "cli/output.h"
#include "refusal_json.h"

#define START_FIX "install the application again"

cJSON *cli_refusal(const char *const *parts, size_t count, const char *fix) {
    return spisor_refusal_json(parts, count, fix);
}

cJSON *cli_start_refusal(const char *executable, const char *reason) {
    const char *mend = cli_speaker()->mend_fix;
    const char *parts[3] = {executable, " could not be started: ", reason};
    const char *fix_parts[3] = {START_FIX, ", or ", mend};
    char *fix = spisor_joined_text(fix_parts, mend == NULL ? 1 : 3);
    cJSON *refusal = fix == NULL ? NULL : cli_refusal(parts, 3, fix);
    spisor_memory_release(fix);
    return refusal;
}
