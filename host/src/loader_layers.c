#include "loader_layers.h"

#include "cli/refusal.h"
#include "cli/output.h"
#include "host_output.h"
#include "host_start.h"

/**
 * The starts of the loader's layers, or an empty array after writing to stderr why they cannot be started; NULL when
 * memory runs out.
 *
 * @implNote Never refuses the launch (RULES section 2): the application runs without its plugins rather
 * than not at all, and the next launch tries again.
 */
static cJSON *layers_or_report(const host_context *context, const char *loader_id) {
    cJSON *refusal = NULL;
    cJSON *layers = host_session_layers(context, loader_id, &refusal);
    if (layers == NULL && refusal != NULL) {
        cli_write(1, "spisor could not start the session host of ");
        cli_write(1, loader_id);
        cli_write(1, ", so the application runs without its plugins: ");
        cli_print_refusal(refusal);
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
        cJSON *explained = cli_refusal(parts, 4, fix == NULL ? HOST_REINSTALL_FIX : fix);
        cJSON_Delete(*refusal);
        *refusal = explained;
    }
    return layers;
}

static int requires_plugins(const loader_start *loader) {
    return cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(loader->standard, "plugins")) > 0;
}

/** The layers the loader's plugins run in, which a loader with required plugins cannot do without; NULL with *refusal set. */
static cJSON *layers_of(const host_context *context, const char *loader_id, const loader_start *loader,
                        cJSON **refusal) {
    if (requires_plugins(loader)) {
        return layers_or_refuse(context, loader_id, refusal);
    }
    return cJSON_GetArraySize(loader->plugins) > 0 ? layers_or_report(context, loader_id) : cJSON_CreateArray();
}

/** Adds each layer's start to starts under the identity hosts' layer_start answered for it; 0 when memory runs out. */
static int add_layer_starts(cJSON *starts, const cJSON *layers) {
    const cJSON *layer;
    cJSON_ArrayForEach(layer, layers) {
        cJSON *start = cJSON_Duplicate(layer, 1);
        cJSON_DeleteItemFromObjectCaseSensitive(start, "language");
        cJSON_DeleteItemFromObjectCaseSensitive(start, "hostId");
        if (start == NULL || !cJSON_AddItemToObject(starts, host_text(layer, "hostId"), start)) {
            cJSON_Delete(start);
            return 0;
        }
    }
    return 1;
}

cJSON *host_loader_starts(const host_context *context, const char *loader_id, const loader_start *loader,
                          cJSON **layers, cJSON **refusal) {
    cJSON *starts = cJSON_CreateObject();
    const cJSON *background = cJSON_GetObjectItemCaseSensitive(loader->standard, "background");
    *layers = NULL;
    for (const cJSON *id = starts == NULL || background == NULL ? NULL : background->child; id != NULL; id = id->next) {
        cJSON *start = cJSON_IsString(id) ? host_start_of(context, id->valuestring, NULL, 0, refusal) : NULL;
        if (start == NULL || !cJSON_AddItemToObject(starts, id->valuestring, start)) {
            cJSON_Delete(start);
            cJSON_Delete(starts);
            return NULL;
        }
    }
    *layers = starts == NULL ? NULL : layers_of(context, loader_id, loader, refusal);
    if (*layers == NULL || !add_layer_starts(starts, *layers)) {
        cJSON_Delete(*layers);
        cJSON_Delete(starts);
        *layers = NULL;
        return NULL;
    }
    return starts;
}
