#include "session_vendor.h"

#include <string.h>

#include "allocation.h"
#include "active_versions.h"
#include "refusal_json.h"
#include "json_members.h"
#include "session_list.h"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int add_name(char **names, const char *name) {
    const char *parts[3] = {*names == NULL ? "" : *names, *names == NULL ? "" : ", ", name};
    char *longer = spisor_joined_text(parts, 3);
    spisor_memory_release(*names);
    *names = longer;
    return longer != NULL;
}

static int warn_first(cJSON *warnings, const char *const *parts, size_t count) {
    char *warning = spisor_joined_text(parts, count);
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

/**
 * Sets *names to the missing plugins of list that settings enable and that are not installed yet; 0 when memory runs
 * out.
 */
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

/** Sets *names to the providers missing from list that are installed by now, enabled or not; 0 when memory runs out. */
static int name_installed_since(const char *cache, const cJSON *list, const char *capability, char **names) {
    cJSON *installed = runtime_active_versions(cache, NULL, NULL);
    int named = installed != NULL;
    const cJSON *id;
    cJSON_ArrayForEach(id, member(list, "missing")) {
        int out_of_memory = 0;
        cJSON *entry = named ? runtime_describe_installed(cache, installed, id->string, &out_of_memory) : NULL;
        named = named && !out_of_memory && (!runtime_session_provides(entry, capability) || add_name(names, id->string));
        cJSON_Delete(entry);
    }
    cJSON_Delete(installed);
    return named;
}

/** Sets *names to the providers enabled and installed now that list does not name; 0 when memory runs out. */
static int name_enabled_since(const launch_session *session, const cJSON *list, const loader_start *loader,
                              const char *capability, char **names) {
    cJSON *described = runtime_session_describe(session->place->cache, loader->plugins, NULL);
    int named = described != NULL;
    const cJSON *entry;
    cJSON_ArrayForEach(entry, described) {
        named = named && (member(member(list, "planned"), entry->string) != NULL ||
                          member(member(list, "missing"), entry->string) != NULL ||
                          !runtime_session_provides(entry, capability) || add_name(names, entry->string));
    }
    cJSON_Delete(described);
    return named;
}

static int warn_of_missing(cJSON *warnings, const char *names, const char *loader_id) {
    int is_one = strchr(names, ',') == NULL;
    const char *parts[4] = {names,
                            is_one ? " is enabled and not installed, so a prompt no other provider answers is refused: install it or "
                                     "disable it, then close every window of "
                                   : " are enabled and not installed, so a prompt no other provider answers is refused: install "
                                     "them or disable them, then close every window of ",
                            loader_id, " and start again"};
    return warn_first(warnings, parts, 4);
}

static const char *label_of(const cJSON *standard) {
    const char *label = runtime_json_text(member(standard, "application"), "label");
    return label == NULL ? "the application" : label;
}

static int warn_of_vendor(cJSON *warnings, const char *names, const launch_session *session, const loader_start *loader) {
    const char *parts[7] = {"what you send goes to ", label_of(loader->standard), "'s own service and not to ",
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

int host_warn_of_missing_login(const cJSON *standard, const cJSON *own_login, cJSON *warnings) {
    const char *label = label_of(standard);
    char *names = NULL;
    int warned = 1;
    const cJSON *slot;
    cJSON_ArrayForEach(slot, own_login) {
        if (!add_name(&names, slot->string)) {
            return 0;
        }
    }
    if (names != NULL) {
        const char *parts[7] = {names, cJSON_GetArraySize(own_login) == 1 ? " is" : " are", " set to your own login, but ", label,
                                " has none: sign in to ", label, " itself, then start it again"};
        warned = warn_first(warnings, parts, 7);
    }
    spisor_memory_release(names);
    return warned;
}

int host_warn_of_vendor(const launch_session *session, const loader_start *loader, const cJSON *settings, int is_mapped,
                        cJSON *warnings) {
    const char *capability =
        runtime_json_text(member(member(loader->standard, "application"), "proxy"), "providerCapability");
    int out_of_memory = 0;
    cJSON *list = capability == NULL
                  ? NULL : runtime_session_list(session->place->state, session->loader_id, &out_of_memory);
    char *missing = NULL;
    char *installed_since = NULL;
    char *enabled_since = NULL;
    int warned = !out_of_memory && (list == NULL || (name_missing(list, loader, settings, &missing) &&
                                                     name_installed_since(session->place->cache, list, capability,
                                                                          &installed_since) &&
                                                     name_enabled_since(session, list, loader, capability, &enabled_since)));
    if (warned && missing != NULL) {
        warned = warn_of_missing(warnings, missing, session->loader_id);
    } else if (warned && installed_since != NULL) {
        warned = warn_of_installed_since(warnings, installed_since, session->loader_id);
    } else if (warned && enabled_since != NULL && !is_mapped && !has_any(list, capability)) {
        warned = warn_of_vendor(warnings, enabled_since, session, loader);
    }
    spisor_memory_release(enabled_since);
    spisor_memory_release(installed_since);
    spisor_memory_release(missing);
    cJSON_Delete(list);
    return warned;
}
