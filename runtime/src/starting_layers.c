#include "starting_layers.h"

#include "host_advice.h"
#include "hosts_layer_start.h"
#include "runtime/hosts.h"
#include "json_members.h"
#include "refusal_json.h"
#include "registered_host.h"

cJSON *runtime_session_layers(const runtime_launch_place *place, const char *loader_id, cJSON **refusal) {
    runtime_hosts_layer_start_request request = {.environment = place->environment, .loader_id = loader_id,
                                                 .mode = RUNTIME_HOSTS_LAYER_SERVE, .names_unstartable = 1};
    *refusal = NULL;
    cJSON *answer = runtime_hosts_layer_start(&request, refusal);
    cJSON *layers = cJSON_DetachItemFromObjectCaseSensitive(answer, "layers");
    cJSON_Delete(answer);
    return layers;
}

/**
 * The starts of the loader's layers, or an empty array after saying why they cannot be started; NULL when
 * memory runs out.
 *
 * @implNote Never refuses the launch (RULES section 2): the application runs without its plugins rather
 * than not at all, and the next launch tries again.
 */
static cJSON *layers_or_report(const runtime_launch_place *place, const runtime_caller *caller, const char *loader_id) {
    cJSON *refusal = NULL;
    cJSON *layers = runtime_session_layers(place, loader_id, &refusal);
    if (layers == NULL && refusal != NULL) {
        const char *parts[3] = {"spisor could not start the session host of ", loader_id,
                                ", so the application runs without its plugins: "};
        runtime_say_refusal(place, caller, parts, 3, refusal);
        layers = cJSON_CreateArray();
    }
    cJSON_Delete(refusal);
    return layers;
}

/**
 * The starts of the layers of a loader that requires plugins, which cannot run without them; NULL with *refusal set.
 */
static cJSON *layers_or_refuse(const runtime_launch_place *place, const char *loader_id, cJSON **refusal) {
    cJSON *layers = runtime_session_layers(place, loader_id, refusal);
    if (layers == NULL && *refusal != NULL) {
        const char *message = runtime_json_text(*refusal, "message");
        const char *fix = runtime_json_text(*refusal, "fix");
        const char *parts[4] = {"spisor could not start the session host of ", loader_id,
                                ", which runs the plugins it requires: ", message == NULL ? "" : message};
        cJSON *explained = spisor_refusal_json(parts, 4, fix == NULL ? RUNTIME_MEND_FIX : fix);
        cJSON_Delete(*refusal);
        *refusal = explained;
    }
    return layers;
}

cJSON *runtime_layers_to_start(const runtime_launch_place *place, const runtime_caller *caller, const char *loader_id,
                          const cJSON *registration, const cJSON *plugins, cJSON **refusal) {
    int requires_plugins = runtime_required_plugin(registration, 0) != NULL;
    if (requires_plugins) {
        return layers_or_refuse(place, loader_id, refusal);
    }
    return cJSON_GetArraySize(plugins) > 0 ? layers_or_report(place, caller, loader_id) : cJSON_CreateArray();
}
