#include "loader_versions.h"

#include <string.h>

#include "host_definition.h"
#include "runtime/processes.h"
#include "runtime/updates.h"
#include "spisor/json_value.h"
#include "text_copy.h"

static void remove_run_record(const host_context *context, const char *id, const char *record) {
    const runtime_processes_definition *processes = runtime_processes_definition_of();
    runtime_processes_remove_argument argument = SPISOR_INIT(runtime_processes_remove_argument);
    argument.state = context->state;
    argument.host_id = id;
    argument.record = record;
    processes->remove_runs(processes->context, &argument, NULL);
}

static const char *version_of(const runtime_item_version *versions, size_t count, const char *id) {
    for (size_t index = 0; index < count; index++) {
        if (strcmp(versions[index].id, id) == 0) {
            return versions[index].version;
        }
    }
    return NULL;
}

/** {id: version} of each plugin; NULL when memory runs out. */
static cJSON *plugins_json(const runtime_item_version *plugins, size_t count) {
    cJSON *json = cJSON_CreateObject();
    for (size_t index = 0; json != NULL && index < count; index++) {
        if (cJSON_AddStringToObject(json, plugins[index].id, plugins[index].version) == NULL) {
            cJSON_Delete(json);
            json = NULL;
        }
    }
    return json;
}

/** Keeps the plugins a start runs and the version of id it runs; 0 when memory runs out. */
static int keep_applied(const char *id, const runtime_updates_apply_answer *applied, cJSON **plugins, char **version) {
    const char *applied_version = version_of(applied->run, applied->run_count, id);
    *plugins = plugins_json(applied->plugins, applied->plugin_count);
    *version = applied_version == NULL ? NULL : spisor_copy_text(applied_version);
    return *plugins != NULL && (applied_version == NULL || *version != NULL);
}

/**
 * @implNote running names the registered version, which a start runs when its references record none, as
 * after they were removed; a scheduled version installed intact still wins.
 */
int host_switch_loader_version(const host_context *context, const char *id, const cJSON *registration,
                               cJSON **plugins, char **version, cJSON **refusal) {
    const runtime_updates_definition *updates = runtime_updates_definition_of();
    runtime_updates_apply_argument argument = SPISOR_INIT(runtime_updates_apply_argument);
    runtime_updates_apply_answer applied = SPISOR_INIT(runtime_updates_apply_answer);
    spisor_refusal declined = SPISOR_INIT(spisor_refusal);
    spisor_value_tree tree = SPISOR_INIT(spisor_value_tree);
    runtime_item_version running = {id, host_text(registration, "version")};
    *plugins = NULL;
    *version = NULL;
    cJSON *settings = host_settings_of(context, host_text(registration, "home"), refusal);
    spisor_status status = settings == NULL ? SPISOR_OUT_OF_MEMORY : spisor_value_of_json(settings, &tree);
    argument.state = context->state;
    argument.cache = context->cache;
    argument.host_id = id;
    argument.settings = &tree.root;
    argument.running = &running;
    argument.running_count = running.version == NULL ? 0 : 1;
    if (status == SPISOR_OK) {
        status = updates->apply(updates->context, &argument, &applied, &declined);
        *refusal = status == SPISOR_OK ? NULL : host_refusal_json(&declined);
    }
    if (status == SPISOR_OK && applied.run_record != NULL) {
        remove_run_record(context, id, applied.run_record);
    }
    int kept = status == SPISOR_OK && keep_applied(id, &applied, plugins, version);
    updates->release_apply_answer(updates->context, &applied);
    updates->release_refusal(updates->context, &declined);
    spisor_value_release(&tree);
    cJSON_Delete(settings);
    return kept;
}
