#include "install_items.h"

#include "allocation.h"
#include "hosts_layers.h"
#include "install_draft.h"
#include "install_entries.h"
#include "install_report.h"
#include "install_runtime.h"
#include "install_support.h"
#include "plugin_choices.h"

int runtime_install_pinned(runtime_install_run *run, const char *const *ids, size_t count, const char *kind) {
    cJSON *names = cJSON_CreateArray();
    for (size_t index = 0; names != NULL && index < count; index++) {
        if (!runtime_install_add_text(names, ids[index])) {
            cJSON_Delete(names);
            names = NULL;
        }
    }
    cJSON *targets = names == NULL ? NULL : runtime_pinned_candidates(names, run->values);
    int out_of_memory = targets == NULL;
    const cJSON *target;
    cJSON_ArrayForEach(target, targets) {
        if (!out_of_memory) {
            runtime_install_drafted(run, target, kind, &out_of_memory);
        }
    }
    cJSON_Delete(targets);
    cJSON_Delete(names);
    return !out_of_memory;
}

int runtime_install_pinned_one(runtime_install_run *run, const char *id, const char *kind) {
    return runtime_install_pinned(run, &id, 1, kind);
}

int runtime_install_language_host(runtime_install_run *run, const char *language) {
    static const char *const libraries[2] = {RUNTIME_LIBRARY_ID, RUNTIME_FOREBAY_LIBRARY_ID};
    char *host_id = runtime_language_host_id(language);
    int installed = host_id != NULL && runtime_install_pinned_one(run, host_id, "language-host") &&
                    runtime_draft_boot(run, host_id, libraries, 2);
    spisor_memory_release(host_id);
    return installed;
}

int runtime_install_acquire_javascript(runtime_install_run *run) {
    cJSON *refusal = NULL;
    cJSON *acquired = runtime_find_javascript(run->draft, run->cache, run->platform, run->environment, run->stop,
                                              run->servers, &refusal);
    if (acquired == NULL) {
        run->is_incomplete = 1;
        return refusal != NULL && runtime_install_report_refusal(run->report, "node", refusal);
    }
    return cJSON_AddItemToObject(run->report, "javascript", acquired);
}
