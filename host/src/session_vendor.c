#include "session_vendor.h"

#include "allocation.h"
#include "cache_refusal.h"
#include "json_members.h"
#include "session_list.h"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int add_name(char **names, const char *name) {
    const char *parts[3] = {*names == NULL ? "" : *names, *names == NULL ? "" : ", ", name};
    char *longer = runtime_cache_text(parts, 3);
    spisor_memory_release(*names);
    *names = longer;
    return longer != NULL;
}

static int warn_first(cJSON *warnings, const char *const *parts, size_t count) {
    char *warning = runtime_cache_text(parts, count);
    int added = warning != NULL && cJSON_InsertItemInArray(warnings, 0, cJSON_CreateString(warning));
    spisor_memory_release(warning);
    return added;
}

static int has_any(const cJSON *list, const char *capability) {
    const cJSON *entry;
    cJSON_ArrayForEach(entry, member(list, "planned")) {
        if (runtime_json_text(entry, "unread") != NULL || runtime_session_provides(entry, capability)) {
            return 1;
        }
    }
    return 0;
}

/** Sets *names to the missing plugins of list that are not installed yet either; 0 when memory runs out. */
static int name_missing(const cJSON *list, const loader_start *loader, char **names) {
    const cJSON *id;
    cJSON_ArrayForEach(id, member(list, "missing")) {
        if (member(loader->plugins, id->string) == NULL && !add_name(names, id->string)) {
            return 0;
        }
    }
    return 1;
}

/** Sets *names to the providers the settings enable that list does not have; 0 when memory runs out. */
static int name_enabled_since(const launch_session *session, const cJSON *list, const loader_start *loader,
                              const char *capability, char **names) {
    cJSON *described = runtime_session_describe(session->context->cache, loader->plugins, NULL);
    int named = described != NULL;
    const cJSON *entry;
    cJSON_ArrayForEach(entry, described) {
        named = named && (member(member(list, "planned"), entry->string) != NULL ||
                          !runtime_session_provides(entry, capability) || add_name(names, entry->string));
    }
    cJSON_Delete(described);
    return named;
}

static int warn_of_missing(cJSON *warnings, const char *names, const char *loader_id) {
    const char *parts[4] = {names,
                            " is enabled and not installed, so a prompt no other provider answers is refused: install it or "
                            "disable it, then close every window of ",
                            loader_id, " and start again"};
    return warn_first(warnings, parts, 4);
}

static int warn_of_vendor(cJSON *warnings, const char *names, const launch_session *session, const loader_start *loader) {
    const char *label = runtime_json_text(member(loader->standard, "application"), "label");
    const char *parts[7] = {"what you send goes to ", label == NULL ? "the application" : label, "'s own service and not to ",
                            names, ", enabled only after this session began: to change that, close every window of ",
                            session->loader_id, " and start again"};
    return warn_first(warnings, parts, 7);
}

int host_warn_of_vendor(const launch_session *session, const loader_start *loader, int is_mapped, cJSON *warnings) {
    const char *capability =
        runtime_json_text(member(member(loader->standard, "application"), "proxy"), "providerCapability");
    int out_of_memory = 0;
    cJSON *list = capability == NULL ? NULL : runtime_session_list(session->context->state, session->loader_id, &out_of_memory);
    char *missing = NULL;
    char *since = NULL;
    int warned = !out_of_memory && (list == NULL || name_missing(list, loader, &missing));
    if (warned && missing != NULL) {
        warned = warn_of_missing(warnings, missing, session->loader_id);
    } else if (warned && list != NULL && !is_mapped && !has_any(list, capability)) {
        warned = name_enabled_since(session, list, loader, capability, &since) &&
                 (since == NULL || warn_of_vendor(warnings, since, session, loader));
    }
    spisor_memory_release(since);
    spisor_memory_release(missing);
    cJSON_Delete(list);
    return warned;
}
