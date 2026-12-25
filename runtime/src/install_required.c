#include "install_required.h"

#include <string.h>

#include "active_set.h"
#include "allocation.h"
#include "hosts_layers.h"
#include "install_items.h"
#include "install_report.h"
#include "json_members.h"
#include "refusal_json.h"

const cJSON *runtime_install_first_unlisted_plugin(const runtime_install_run *run, const cJSON *plugins) {
    const cJSON *items = cJSON_GetObjectItemCaseSensitive(run->catalog, "items");
    const cJSON *id;
    cJSON_ArrayForEach(id, plugins) {
        const char *kind = runtime_json_text(cJSON_GetObjectItemCaseSensitive(items, id->valuestring), "kind");
        if ((kind == NULL || strcmp(kind, "plugin") != 0) &&
            runtime_active_version(run->draft, id->valuestring) == NULL) {
            return id;
        }
    }
    return NULL;
}

cJSON *runtime_install_unlisted_plugin_refusal(const char *kind, const char *id, const char *plugin) {
    const char *parts[7] = {"the ", kind, " ", id, " cannot run without the plugin ", plugin,
                            ", which no catalog lists"};
    return spisor_refusal_json(parts, 7, "add a catalog that lists the plugin with spisor-host install "
                                         "--catalog <path or url>, then install again");
}

static int store_plugin(runtime_install_run *run, const char *id) {
    const char *language = runtime_plugin_language(run->catalog, id);
    int out_of_memory = 0;
    if (language != NULL && runtime_language_host_item(run->catalog, language, &out_of_memory) == NULL) {
        return !out_of_memory && runtime_install_refuse_item(run, id, runtime_unhosted_language_refusal(language));
    }
    return runtime_install_pinned_one(run, id, "plugin");
}

int runtime_install_store_required_plugins(runtime_install_run *run, const cJSON *plugins) {
    const cJSON *id;
    cJSON_ArrayForEach(id, plugins) {
        if (!store_plugin(run, id->valuestring)) {
            return 0;
        }
    }
    return 1;
}

int runtime_install_refuse_item(runtime_install_run *run, const char *id, cJSON *refusal) {
    run->is_incomplete = 1;
    return refusal != NULL && runtime_install_report_refusal(run->report, id, refusal);
}
