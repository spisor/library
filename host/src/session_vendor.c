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

/** Sets *names to the missing plugins of list that settings enable and that are not installed yet; 0 when memory runs out. */
static int name_missing(const cJSON *list, const loader_start *loader, const cJSON *settings, char **names) {
    cJSON *enabled = runtime_chosen_plugins(settings);
    int named = enabled != NULL;
    const cJSON *id;
    cJSON_ArrayForEach(id, member(list, "missing")) {
        int is_missing = member(enabled, id->string) != NULL && member(loader->plugins, id->string) == NULL;
        named = named && (!is_missing || add_name(names, id->string));
    }
    cJSON_Delete(enabled);
    return named;
}

/** What a provider the session does not have was when it began, the names of each kind, NULL for none. */
typedef struct providers_since {
    char *enabled;
    char *installed;
} providers_since;

/** Sets *since to the providers enabled and installed now that list does not plan; 0 when memory runs out. */
static int name_since(const launch_session *session, const cJSON *list, const loader_start *loader,
                              const char *capability, providers_since *since) {
    cJSON *described = runtime_session_describe(session->context->cache, loader->plugins, NULL);
    int named = described != NULL;
    const cJSON *entry;
    cJSON_ArrayForEach(entry, described) {
        char **names = member(member(list, "missing"), entry->string) != NULL ? &since->installed : &since->enabled;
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

static int warn_of_installed_since(cJSON *warnings, const char *names, const char *loader_id) {
    const char *parts[4] = {names,
                            " was installed only after this session began, so a prompt no other provider answers is refused: "
                            "close every window of ",
                            loader_id, " and start again"};
    return warn_first(warnings, parts, 4);
}

int host_warn_of_vendor(const launch_session *session, const loader_start *loader, const cJSON *settings, int is_mapped,
                        cJSON *warnings) {
    const char *capability =
        runtime_json_text(member(member(loader->standard, "application"), "proxy"), "providerCapability");
    int out_of_memory = 0;
    cJSON *list = capability == NULL ? NULL : runtime_session_list(session->context->state, session->loader_id, &out_of_memory);
    char *missing = NULL;
    providers_since since = {NULL, NULL};
    int warned = !out_of_memory && (list == NULL || (name_missing(list, loader, settings, &missing) &&
                                                     name_since(session, list, loader, capability, &since)));
    if (warned && missing != NULL) {
        warned = warn_of_missing(warnings, missing, session->loader_id);
    } else if (warned && since.installed != NULL) {
        warned = warn_of_installed_since(warnings, since.installed, session->loader_id);
    } else if (warned && since.enabled != NULL && !is_mapped && !has_any(list, capability)) {
        warned = warn_of_vendor(warnings, since.enabled, session, loader);
    }
    spisor_memory_release(since.enabled);
    spisor_memory_release(since.installed);
    spisor_memory_release(missing);
    cJSON_Delete(list);
    return warned;
}
