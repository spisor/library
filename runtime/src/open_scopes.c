#include "open_scopes.h"

#include "text_copy.h"
#include "thread.h"

static spisor_mutex lock = SPISOR_MUTEX_INIT;
static runtime_plugin_scope *last;

void runtime_note_open_scope(runtime_plugin_scope *scope) {
    spisor_mutex_lock(&lock);
    scope->opened_before = last;
    last = scope;
    spisor_mutex_unlock(&lock);
}

void runtime_forget_open_scope(runtime_plugin_scope *scope) {
    runtime_plugin_scope **at = &last;
    spisor_mutex_lock(&lock);
    while (*at != NULL && *at != scope) {
        at = &(*at)->opened_before;
    }
    if (*at != NULL) {
        *at = scope->opened_before;
    }
    spisor_mutex_unlock(&lock);
}

char *runtime_last_open_plugin(void) {
    spisor_mutex_lock(&lock);
    char *id = last == NULL ? NULL : spisor_copy_text(last->manifest.id);
    spisor_mutex_unlock(&lock);
    return id;
}
