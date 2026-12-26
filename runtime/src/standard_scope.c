#include "runtime/standard.h"

#include <string.h>

#include <weivel/scope.h>

#include "open_scopes.h"
#include "plugin_scope.h"
#include "spisor/definition.h"
#include "standard_refusal.h"

#define SCOPE_SHAPE SPISOR_SHAPE_THROUGH(weivel_standard_scope, storage)
#define SERVICES_SHAPE SPISOR_SHAPE_THROUGH(weivel_standard_scope, service_count)

static int reaches_services(const weivel_standard_scope *scope) {
    return WEIVEL_STANDARD_HOLDS(weivel_standard_scope, scope, service_count);
}

static int is_empty_scope(const weivel_standard_scope *scope) {
    if (!SPISOR_IS_EMPTY_ANSWER(scope, SCOPE_SHAPE)) {
        return 0;
    }
    return !reaches_services(scope) || (scope->services == NULL && scope->service_count == 0);
}

static spisor_status refuse_missing_manifest(spisor_refusal *refusal) {
    return spisor_refuse_as(refusal, SPISOR_MALFORMED, "scopes' open was called without a manifest path",
                            "pass the path of the plugin's manifest");
}

static weivel_status open_scope(void *context, const char *manifest_path, weivel_standard_scope *scope,
                                weivel_standard_service_refusal *refusal) {
    spisor_refusal filled = SPISOR_INIT(spisor_refusal);
    runtime_plugin_scope *opened = NULL;
    spisor_status status;
    (void)context;
    if (!runtime_is_usable_service_refusal(refusal)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    if (!is_empty_scope(scope)) {
        return runtime_answer_service(spisor_refuse_shape(&filled, "scopes' open"), &filled, refusal);
    }
    if (manifest_path == NULL) {
        return runtime_answer_service(refuse_missing_manifest(&filled), &filled, refusal);
    }
    status = runtime_plugin_scope_open(manifest_path, &opened, &filled);
    if (status == SPISOR_OK) {
        runtime_note_open_scope(opened);
        scope->config = &opened->config;
        scope->secrets = &opened->secrets;
        scope->paths = &opened->paths;
        scope->log = &opened->log;
        scope->storage = opened;
        if (reaches_services(scope)) {
            scope->services = opened->services;
            scope->service_count = opened->service_count;
        }
        runtime_zero_beyond(scope, sizeof *scope);
    }
    return runtime_answer_service(status, &filled, refusal);
}

static void release_scope(void *context, weivel_standard_scope *scope) {
    (void)context;
    if (scope == NULL || !spisor_has_shape(scope->size, SCOPE_SHAPE)) {
        return;
    }
    runtime_plugin_scope_close(scope->storage);
    runtime_forget_open_scope(scope->storage);
    runtime_plugin_scope_release(scope->storage);
    SPISOR_CLEAR_ANSWER(scope, reaches_services(scope) ? SERVICES_SHAPE : SCOPE_SHAPE);
}

static const weivel_standard_scopes definition = {
    sizeof(weivel_standard_scopes), NULL, open_scope, release_scope, runtime_release_service_refusal,
};

RUNTIME_DEFINITION_API const void *runtime_standard_scope_definition_of(void) {
    return &definition;
}
