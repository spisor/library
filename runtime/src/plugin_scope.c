#include "plugin_scope.h"

#include "allocation.h"
#include "spisor/definition.h"
#include "atomic.h"
#include "standard_refusal.h"

#define REFUSAL_SHAPE SPISOR_SHAPE_THROUGH(spisor_refusal, storage)
#define SERVICE_REFUSAL_SHAPE SPISOR_SHAPE_THROUGH(weivel_standard_service_refusal, storage)
#define RELEASED_DETAIL "the plugin's scope was released"
#define RELEASED_FIX "call the plugin's services through a scope that is open"

runtime_config_request runtime_plugin_scope_request(const runtime_plugin_scope *scope) {
    runtime_config_request request = runtime_config_request_of(scope->host.home, scope->host.portable);
    request.plugin = scope->manifest.id;
    request.names = scope->host.names;
    request.config = scope->manifest.config;
    request.settings = scope->manifest.settings;
    return request;
}

runtime_secret_places runtime_plugin_scope_secret_places(const runtime_plugin_scope *scope) {
    runtime_secret_places places;
    places.size = (uint32_t)sizeof places;
    places.secrets_file = scope->host.secrets_file;
    places.force_file_store = scope->host.force_file_store;
    return places;
}

spisor_status runtime_plugin_scope_enter(runtime_plugin_scope *scope, spisor_refusal *refusal) {
    int ended;
    runtime_mutex_lock(&scope->calls.lock);
    ended = scope->calls.ended;
    if (!ended) {
        scope->calls.running++;
    }
    runtime_mutex_unlock(&scope->calls.lock);
    if (ended && runtime_refusal_storage(refusal) == NULL && refusal != NULL &&
        spisor_has_shape(refusal->size, REFUSAL_SHAPE) && refusal->detail == NULL) {
        refusal->detail = RELEASED_DETAIL;
        refusal->fix = RELEASED_FIX;
    }
    return ended ? SPISOR_REFUSED : SPISOR_OK;
}

weivel_status runtime_plugin_scope_enter_service(runtime_plugin_scope *scope,
                                                 weivel_standard_service_refusal *refusal) {
    if (!runtime_is_usable_service_refusal(refusal)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    if (runtime_plugin_scope_enter(scope, NULL) == SPISOR_OK) {
        return WEIVEL_STATUS_OK;
    }
    if (refusal != NULL) {
        refusal->detail = RELEASED_DETAIL;
        refusal->fix = RELEASED_FIX;
    }
    return WEIVEL_STATUS_REFUSED;
}

void *runtime_refusal_storage(const spisor_refusal *refusal) {
    return refusal != NULL && spisor_has_shape(refusal->size, REFUSAL_SHAPE) ? refusal->storage : NULL;
}

void runtime_plugin_scope_hold_answers(runtime_plugin_scope *scope, const void *answer_storage,
                                       const weivel_standard_service_refusal *refusal) {
    if (answer_storage != NULL) {
        runtime_plugin_scope_hold(scope);
    }
    if (refusal != NULL && refusal->storage != NULL) {
        runtime_plugin_scope_hold(scope);
    }
}

void runtime_plugin_scope_hold_spisor_answers(runtime_plugin_scope *scope, const void *answer_storage,
                                              const void *refusal_before, const spisor_refusal *refusal) {
    void *refusal_after = runtime_refusal_storage(refusal);
    if (answer_storage != NULL) {
        runtime_plugin_scope_hold(scope);
    }
    if (refusal_after != NULL && refusal_after != refusal_before) {
        runtime_plugin_scope_hold(scope);
    }
}

void runtime_plugin_scope_drop_answer(void *context, const void *storage) {
    if (storage != NULL) {
        runtime_plugin_scope_release(context);
    }
}

void runtime_plugin_scope_release_refusal(void *context, weivel_standard_service_refusal *refusal) {
    void *storage = refusal != NULL && spisor_has_shape(refusal->size, SERVICE_REFUSAL_SHAPE) ? refusal->storage : NULL;
    runtime_release_service_refusal(context, refusal);
    runtime_plugin_scope_drop_answer(context, storage);
}

void runtime_plugin_scope_release_spisor_refusal(void *context, spisor_refusal *refusal) {
    void *storage = runtime_refusal_storage(refusal);
    spisor_release_refusal(context, refusal);
    runtime_plugin_scope_drop_answer(context, storage);
}

void runtime_plugin_scope_leave(runtime_plugin_scope *scope) {
    runtime_mutex_lock(&scope->calls.lock);
    scope->calls.running--;
    if (scope->calls.running == 0) {
        runtime_condition_wake_all(&scope->calls.idle);
    }
    runtime_mutex_unlock(&scope->calls.lock);
}

void runtime_plugin_scope_close(runtime_plugin_scope *scope) {
    if (scope == NULL) {
        return;
    }
    runtime_mutex_lock(&scope->calls.lock);
    scope->calls.ended = 1;
    runtime_mutex_unlock(&scope->calls.lock);
    runtime_scope_http_end(scope);
    runtime_mutex_lock(&scope->calls.lock);
    while (scope->calls.running > 0) {
        runtime_condition_wait(&scope->calls.idle, &scope->calls.lock);
    }
    runtime_mutex_unlock(&scope->calls.lock);
}

void runtime_plugin_scope_hold(runtime_plugin_scope *scope) {
    runtime_atomic_increment(&scope->references);
}

void runtime_plugin_scope_release(runtime_plugin_scope *scope) {
    if (scope == NULL || runtime_atomic_decrement(&scope->references) > 0) {
        return;
    }
    runtime_scope_host_free(&scope->host);
    runtime_scope_manifest_free(&scope->manifest);
    runtime_scope_directories_free(&scope->directories);
    spisor_memory_release(scope);
}

static spisor_status refuse_unstarted(spisor_refusal *refusal) {
    return spisor_refuse_as(refusal, SPISOR_REFUSED, "no host is started, so no plugin's scope can open",
                            "start the host through weivel.host before opening a plugin's scope");
}

/** The host's checks of every later operation, made once, so a name or id no operation could use refuses here. */
static spisor_status check_plugin(const runtime_plugin_scope *scope, const char *manifest_path,
                                  spisor_refusal *refusal) {
    runtime_config_request request = runtime_plugin_scope_request(scope);
    return runtime_check_scope_plugin(&request, manifest_path, refusal);
}

static void fill_definitions(runtime_plugin_scope *scope) {
    runtime_scope_config_fill(scope);
    runtime_scope_secrets_fill(scope);
    runtime_scope_paths_fill(scope);
    runtime_scope_log_fill(scope);
    runtime_scope_http_fill(scope);
}

spisor_status runtime_plugin_scope_open(const char *manifest_path, runtime_plugin_scope **scope,
                                        spisor_refusal *refusal) {
    static const runtime_mutex unlocked = RUNTIME_MUTEX_INIT;
    static const runtime_condition quiet = RUNTIME_CONDITION_INIT;
    runtime_plugin_scope *opened = spisor_memory_allocate_zeroed(1, sizeof *opened);
    spisor_status status = opened == NULL ? SPISOR_OUT_OF_MEMORY : runtime_scopes_host(&opened->host);
    *scope = NULL;
    if (opened != NULL) {
        opened->references = 1;
        opened->calls.lock = unlocked;
        opened->calls.idle = quiet;
    }
    if (status == SPISOR_NONE) {
        status = refuse_unstarted(refusal);
    }
    if (status == SPISOR_OK) {
        status = runtime_read_scope_manifest(manifest_path, &opened->manifest, refusal);
    }
    if (status == SPISOR_OK) {
        status = check_plugin(opened, manifest_path, refusal);
    }
    if (status == SPISOR_OK) {
        status = runtime_scope_paths_resolve(opened, refusal);
    }
    if (status != SPISOR_OK) {
        runtime_plugin_scope_release(opened);
        return status;
    }
    fill_definitions(opened);
    *scope = opened;
    return SPISOR_OK;
}
