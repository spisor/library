#include "own_contracts.h"

#include <string.h>

#include <weivel/contracts.h>

#include "spisor/mutex.h"

static spisor_mutex lock = SPISOR_MUTEX_INIT;

/** What the text says and how many hold it, guarded by lock; NULL while nobody does. */
static weivel_standard_contracts *held;
static size_t holders;

static spisor_status read_text(void) {
    const char *text = runtime_contracts();
    weivel_status status = weivel_standard_read_contracts(text, strlen(text), &held, NULL);
    if (status == WEIVEL_STATUS_OK) {
        return SPISOR_OK;
    }
    return status == WEIVEL_STATUS_OUT_OF_MEMORY ? SPISOR_OUT_OF_MEMORY : SPISOR_REFUSED;
}

spisor_status runtime_own_contracts_hold(void) {
    spisor_mutex_lock(&lock);
    spisor_status status = held == NULL ? read_text() : SPISOR_OK;
    if (status == SPISOR_OK) {
        holders++;
    }
    spisor_mutex_unlock(&lock);
    return status;
}

void runtime_own_contracts_release(void) {
    weivel_standard_contracts *ended = NULL;
    spisor_mutex_lock(&lock);
    if (--holders == 0) {
        ended = held;
        held = NULL;
    }
    spisor_mutex_unlock(&lock);
    weivel_standard_contracts_release(ended);
}

/** @implNote Read without the lock: a caller holds it, so nobody writes held meanwhile. */
const weivel_standard_description *runtime_own_description(const char *id) {
    return weivel_standard_contract_named(held, id)->description;
}
