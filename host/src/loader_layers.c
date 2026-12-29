#include "loader_layers.h"

#include "host_output.h"
#include "host_start.h"
#include "refusal_json.h"
#include "registered_host.h"

/**
 * The starts of the loader's layers, or an empty array after saying why they cannot be started; NULL when
 * memory runs out.
 *
 * @implNote Never refuses the launch (RULES section 2): the application runs without its plugins rather
 * than not at all, and the next launch tries again.
 */
static cJSON *layers_or_report(const host_context *context, const host_caller *caller, const char *loader_id) {
    cJSON *refusal = NULL;
    cJSON *layers = host_session_layers(context, loader_id, &refusal);
    if (layers == NULL && refusal != NULL) {
        const char *parts[3] = {"spisor could not start the session host of ", loader_id,
                                ", so the application runs without its plugins: "};
        host_say_refusal(caller, parts, 3, refusal);
        layers = cJSON_CreateArray();
    }
    cJSON_Delete(refusal);
    return layers;
}

/** The starts of the layers of a loader that requires plugins, which cannot run without them; NULL with *refusal set. */
static cJSON *layers_or_refuse(const host_context *context, const char *loader_id, cJSON **refusal) {
    cJSON *layers = host_session_layers(context, loader_id, refusal);
    if (layers == NULL && *refusal != NULL) {
        const char *message = host_text(*refusal, "message");
        const char *fix = host_text(*refusal, "fix");
        const char *parts[4] = {"spisor could not start the session host of ", loader_id,
                                ", which runs the plugins it requires: ", message == NULL ? "" : message};
        cJSON *explained = spisor_refusal_json(parts, 4, fix == NULL ? HOST_REINSTALL_FIX : fix);
        cJSON_Delete(*refusal);
        *refusal = explained;
    }
    return layers;
}

static int requires_plugins(const loader_start *loader) {
    return runtime_required_plugin(loader->registration, 0) != NULL;
}

cJSON *host_loader_layers(const host_context *context, const host_caller *caller, const char *loader_id,
                          const loader_start *loader, cJSON **refusal) {
    if (requires_plugins(loader)) {
        return layers_or_refuse(context, loader_id, refusal);
    }
    return cJSON_GetArraySize(loader->plugins) > 0 ? layers_or_report(context, caller, loader_id) : cJSON_CreateArray();
}
