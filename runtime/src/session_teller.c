#include "session_teller.h"

#include "json_service.h"
#include "thread.h"

/** Held through a call, so whoever is replaced is not running any more. */
static spisor_mutex teller_lock = SPISOR_MUTEX_INIT;
static runtime_session_tell teller;
static runtime_session_tell_switched_off switched_off_teller;
static runtime_session_tell_entry entry_teller;

void runtime_session_told_by(runtime_session_tell tell, runtime_session_tell_switched_off tell_switched_off,
                             runtime_session_tell_entry tell_entry) {
    spisor_mutex_lock(&teller_lock);
    teller = tell;
    switched_off_teller = tell_switched_off;
    entry_teller = tell_entry;
    spisor_mutex_unlock(&teller_lock);
}

static cJSON *nobody_refusal(void) {
    return runtime_refusal("this process serves no session, so nobody can tell which plugins one was to run",
                           "ask from a plugin that a session's own start runs");
}

cJSON *runtime_session_ask(const char *service, cJSON **refusal) {
    cJSON *told = NULL;
    *refusal = NULL;
    spisor_mutex_lock(&teller_lock);
    if (teller != NULL) {
        told = teller(service, refusal);
    } else {
        *refusal = nobody_refusal();
    }
    spisor_mutex_unlock(&teller_lock);
    return told;
}

cJSON *runtime_session_ask_switched_off(cJSON **refusal) {
    cJSON *told = NULL;
    *refusal = NULL;
    spisor_mutex_lock(&teller_lock);
    if (switched_off_teller != NULL) {
        told = switched_off_teller(refusal);
    } else {
        *refusal = nobody_refusal();
    }
    spisor_mutex_unlock(&teller_lock);
    return told;
}

cJSON *runtime_session_ask_entry(const char *plugin, cJSON **refusal) {
    cJSON *told = NULL;
    *refusal = NULL;
    spisor_mutex_lock(&teller_lock);
    if (entry_teller != NULL) {
        told = entry_teller(plugin, refusal);
    } else {
        *refusal = nobody_refusal();
    }
    spisor_mutex_unlock(&teller_lock);
    return told;
}
