#include "plugin_scope.h"

#include "allocation.h"
#include "spisor/definition.h"
#include "atomic.h"
#include "scope_routes.h"
#include "standard_refusal.h"

#define REFUSAL_SHAPE SPISOR_SHAPE_THROUGH(spisor_refusal, storage)
#define SERVICE_REFUSAL_SHAPE SPISOR_SHAPE_THROUGH(weivel_standard_service_refusal, storage)
#define RELEASED_DETAIL "the plugin's scope was released"
#define RELEASED_FIX "call the plugin's services through a scope that is open"

#if defined(RUNTIME_SCOPE_TEST_HOOKS)
#include "scope_test_hooks.h"

/** The one call a test holds inside its scope, and what the test reads of it; `lock` guards every member. */
static struct {
    spisor_mutex lock;
    runtime_condition changed;
    int prepared;
    int armed;
    const runtime_plugin_scope *scope;
    int held;
    int release_waiting;
    int release_returned;
    int let_go;
    int left;
} hold = {.lock = SPISOR_MUTEX_INIT};

void runtime_scope_test_hold_next_call(void) {
    spisor_mutex_lock(&hold.lock);
    if (!hold.prepared) {
        runtime_condition_init(&hold.changed);
        hold.prepared = 1;
    }
    hold.armed = 1;
    hold.scope = NULL;
    hold.held = 0;
    hold.release_waiting = 0;
    hold.release_returned = 0;
    hold.let_go = 0;
    hold.left = 0;
    spisor_mutex_unlock(&hold.lock);
}

/** Waits up to `milliseconds` until `first` or `second` is set, and answers whether `first` is. */
static int await_flag(const int *first, const int *second, double milliseconds) {
    double deadline = runtime_clock_milliseconds() + milliseconds;
    spisor_mutex_lock(&hold.lock);
    while (!*first && !*second && runtime_clock_milliseconds() < deadline) {
        runtime_condition_wait_for(&hold.changed, &hold.lock, deadline - runtime_clock_milliseconds());
    }
    int set = *first;
    spisor_mutex_unlock(&hold.lock);
    return set;
}

int runtime_scope_test_await_held(double milliseconds) {
    return await_flag(&hold.held, &hold.held, milliseconds);
}

int runtime_scope_test_await_release_waiting(double milliseconds) {
    return await_flag(&hold.release_waiting, &hold.release_returned, milliseconds);
}

void runtime_scope_test_release_returned(void) {
    spisor_mutex_lock(&hold.lock);
    hold.release_returned = 1;
    runtime_condition_wake_all(&hold.changed);
    spisor_mutex_unlock(&hold.lock);
}

void runtime_scope_test_let_held_go(void) {
    spisor_mutex_lock(&hold.lock);
    hold.let_go = 1;
    runtime_condition_wake_all(&hold.changed);
    spisor_mutex_unlock(&hold.lock);
}

int runtime_scope_test_held_call_left(void) {
    spisor_mutex_lock(&hold.lock);
    int left = hold.left;
    spisor_mutex_unlock(&hold.lock);
    return left;
}

static void hold_if_armed(const runtime_plugin_scope *scope) {
    spisor_mutex_lock(&hold.lock);
    if (hold.armed) {
        hold.armed = 0;
        hold.scope = scope;
        hold.held = 1;
        runtime_condition_wake_all(&hold.changed);
        while (!hold.let_go) {
            runtime_condition_wait(&hold.changed, &hold.lock);
        }
    }
    spisor_mutex_unlock(&hold.lock);
}

static void mark_if_held(const runtime_plugin_scope *scope, int *flag) {
    spisor_mutex_lock(&hold.lock);
    if (hold.prepared && hold.scope == scope) {
        *flag = 1;
        runtime_condition_wake_all(&hold.changed);
    }
    spisor_mutex_unlock(&hold.lock);
}

#define HOLD_IF_ARMED(scope) hold_if_armed(scope)
#define MARK_LEFT(scope) mark_if_held(scope, &hold.left)
#define MARK_RELEASE_WAITING(scope) mark_if_held(scope, &hold.release_waiting)
#else
#define HOLD_IF_ARMED(scope) ((void)0)
#define MARK_LEFT(scope) ((void)0)
#define MARK_RELEASE_WAITING(scope) ((void)0)
#endif

runtime_config_request runtime_plugin_scope_request(const runtime_plugin_scope *scope) {
    runtime_config_request request = runtime_config_request_of(scope->host.home, scope->host.portable);
    request.plugin = scope->manifest.id;
    request.names = scope->host.names;
    request.config = scope->manifest.config;
    request.settings = scope->manifest.settings;
    request.access = cJSON_GetObjectItemCaseSensitive(scope->manifest.manifest, "access");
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
    spisor_mutex_lock(&scope->calls.lock);
    ended = scope->calls.ended;
    if (!ended) {
        scope->calls.running++;
    }
    spisor_mutex_unlock(&scope->calls.lock);
    if (!ended) {
        HOLD_IF_ARMED(scope);
    }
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
    MARK_LEFT(scope);
    spisor_mutex_lock(&scope->calls.lock);
    scope->calls.running--;
    if (scope->calls.running == 0) {
        runtime_condition_wake_all(&scope->calls.idle);
    }
    spisor_mutex_unlock(&scope->calls.lock);
}

void runtime_plugin_scope_close(runtime_plugin_scope *scope) {
    if (scope == NULL) {
        return;
    }
    spisor_mutex_lock(&scope->calls.lock);
    scope->calls.ended = 1;
    spisor_mutex_unlock(&scope->calls.lock);
    runtime_scope_http_end(scope);
    spisor_mutex_lock(&scope->calls.lock);
    while (scope->calls.running > 0) {
        MARK_RELEASE_WAITING(scope);
        runtime_condition_wait(&scope->calls.idle, &scope->calls.lock);
    }
    spisor_mutex_unlock(&scope->calls.lock);
    runtime_routes_end_owned_by(scope);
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
    runtime_condition_destroy(&scope->bodies.changed);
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
    runtime_scope_session_fill(scope);
    runtime_scope_routes_fill(scope);
}

spisor_status runtime_plugin_scope_open(const char *manifest_path, runtime_plugin_scope **scope,
                                        spisor_refusal *refusal) {
    static const spisor_mutex unlocked = SPISOR_MUTEX_INIT;
    static const runtime_condition quiet = RUNTIME_CONDITION_INIT;
    runtime_plugin_scope *opened = spisor_memory_allocate_zeroed(1, sizeof *opened);
    spisor_status status = opened == NULL ? SPISOR_OUT_OF_MEMORY : runtime_scopes_host(&opened->host);
    *scope = NULL;
    if (opened != NULL) {
        opened->references = 1;
        opened->calls.lock = unlocked;
        opened->calls.idle = quiet;
        runtime_condition_init(&opened->bodies.changed);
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
