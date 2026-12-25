#include "absent_applications.h"

#include <string.h>

#include "cli/refusal.h"
#include "cli/output.h"
#include "allocation.h"
#include "refusal_json.h"
#include "host_context.h"
#include "host_output.h"

#define INSTALL_YOURSELF_FIX "install it yourself, then run install again"

static cJSON *missing_refusal(const char *id, const char *flag) {
    const char *parts[2] = {id, " is not installed and was not found"};
    const char *fix_parts[2] = {"install it yourself, or run install again with ", flag};
    char *fix = spisor_joined_text(fix_parts, 2);
    cJSON *refusal = fix == NULL ? NULL : cli_refusal(parts, 2, fix);
    spisor_memory_release(fix);
    return refusal;
}

static cJSON *unavailable_refusal(const char *id) {
    const char *parts[2] = {id, " is not installed, and nothing here can install it"};
    return cli_refusal(parts, 2, INSTALL_YOURSELF_FIX);
}

static cJSON *failed_refusal(const char *id, const cJSON *reason) {
    const char *message = host_text(reason, "message");
    const char *fix = host_text(reason, "fix");
    const char *parts[3] = {id, " could not be installed: ", message == NULL ? "no reason was given" : message};
    return cli_refusal(parts, 3, fix == NULL ? INSTALL_YOURSELF_FIX : fix);
}

cJSON *host_absence_of(const cJSON *row, int *out_of_memory) {
    const char *id = host_text(row, "id");
    const char *state = host_text(row, "state");
    const char *flag = host_text(row, "flag");
    int missing = strcmp(state, "missing") == 0;
    int unavailable = strcmp(state, "unavailable") == 0;
    int failed = strcmp(state, "failed") == 0;
    cJSON *refusal = missing       ? missing_refusal(id, flag)
                     : unavailable ? unavailable_refusal(id)
                     : failed ? failed_refusal(id, cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(row, "unavailable"), 0))
                              : NULL;
    *out_of_memory = refusal == NULL && (missing || unavailable || failed);
    return refusal;
}

int host_refuse_absent_applications(const cJSON *applications) {
    int code = CLI_EXIT_DONE;
    const cJSON *row;
    cJSON_ArrayForEach(row, applications) {
        int out_of_memory = 0;
        cJSON *refusal = host_absence_of(row, &out_of_memory);
        if (refusal != NULL || out_of_memory) {
            code = cli_refuse_printably(refusal);
        }
    }
    return code;
}
