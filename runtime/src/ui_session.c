#include "ui_session.h"

#include <string.h>

#include "active_versions.h"
#include "cache_locate.h"
#include "refusal_json.h"
#include "catalog_answer.h"
#include "catalog_semver.h"
#include "config.h"
#include "definition_support.h"
#include "hosts_layers.h"
#include "json_service.h"
#include "node_json_file.h"
#include "plugin_choices.h"
#include "scope_manifest.h"
#include "setting_value.h"
#include "allocation.h"
#include "spisor/definition.h"
#include "front_door_choices.h"
#include "json_members.h"
#include "ready_entries.h"

#define MANIFEST_FIX "repair the manifest, or install the plugin again"
#define LEFT_OUT_FIX "nothing has to be done; switch it off for this application to take this line away"
#define NOT_INSTALLED_FIX "install it"
#define UNDESCRIBED_DETAIL "it cannot be drawn, and what refused it gave no reason"
#define UNDESCRIBED_FIX "install it again"
#define CATALOG_PROBLEM_ID "catalog"
#define SETTING_TARGET "setting:"
#define CATALOG_DETAIL "no catalog source yields a catalog, so no plugin the catalog lists can be shown"
#define CATALOG_FIX "check the catalog sources spisor-host's settings name, then open the home again"

static const cJSON *at(const cJSON *object, const char *const *names) {
    for (; *names != NULL; names++) {
        object = cJSON_GetObjectItemCaseSensitive(object, *names);
    }
    return object;
}

static int add_row(cJSON *group, const char *id, const char *version) {
    cJSON *row = cJSON_CreateObject();
    int added = row != NULL && cJSON_AddStringToObject(row, "id", id) != NULL &&
                (version == NULL || cJSON_AddStringToObject(row, "version", version) != NULL) &&
                cJSON_AddItemToArray(group, row);
    if (!added) {
        cJSON_Delete(row);
    }
    return added;
}

/** Adds to the last row of group what the catalog's item says of the plugin; 0 when memory runs out. */
static int describe_row(cJSON *group, const cJSON *item) {
    static const char *const members[] = {"displayName", "provides", "ready"};
    cJSON *row = cJSON_GetArrayItem(group, cJSON_GetArraySize(group) - 1);
    for (size_t index = 0; index < sizeof members / sizeof *members; index++) {
        const cJSON *stated = cJSON_GetObjectItemCaseSensitive(item, members[index]);
        if (stated != NULL && !runtime_add_owned(row, members[index], cJSON_Duplicate(stated, 1))) {
            return 0;
        }
    }
    return 1;
}

static int is_listed(const cJSON *rows, const char *id) {
    const cJSON *row;
    cJSON_ArrayForEach(row, rows) {
        if (strcmp(runtime_json_text(row, "id"), id) == 0) {
            return 1;
        }
    }
    return 0;
}

/**
 * Adds {id, version?, detail, fix} to problems, kept in id order; 0 when memory runs out.
 *
 * @implNote A NULL detail or fix is substituted, since cJSON reads NULL text as an allocation that failed.
 */
static int add_problem(cJSON *problems, const char *id, const char *version, const char *detail, const char *fix) {
    cJSON *problem = cJSON_CreateObject();
    cJSON *after = problems->child;
    int built = problem != NULL && cJSON_AddStringToObject(problem, "id", id) != NULL &&
                (version == NULL || cJSON_AddStringToObject(problem, "version", version) != NULL) &&
                cJSON_AddStringToObject(problem, "detail", detail == NULL ? UNDESCRIBED_DETAIL : detail) != NULL &&
                cJSON_AddStringToObject(problem, "fix", fix == NULL ? UNDESCRIBED_FIX : fix) != NULL;
    int index = 0;
    while (after != NULL && strcmp(runtime_json_text(after, "id"), id) <= 0) {
        after = after->next;
        index++;
    }
    if (built) {
        built = after == NULL ? cJSON_AddItemToArray(problems, problem) : cJSON_InsertItemInArray(problems, index, problem);
    }
    if (!built) {
        cJSON_Delete(problem);
    }
    return built;
}

/**
 * The manifest at `manifest`, read and checked as the plugin's scope reads and checks it over home and portable,
 * into *description.
 *
 * @return OK; REFUSED with `refused` naming the manifest; OUT_OF_MEMORY.
 */
static spisor_status checked_description(const char *manifest, const char *home, const char *portable,
                                         cJSON **description, spisor_refusal *refused) {
    runtime_scope_manifest read;
    spisor_status status = runtime_read_scope_manifest(manifest, &read, refused);
    *description = NULL;
    if (status == SPISOR_OK) {
        runtime_config_request request = runtime_config_request_of(home, portable);
        request.plugin = read.id;
        request.config = read.config;
        request.settings = read.settings;
        status = runtime_check_scope_plugin(&request, manifest, refused);
    }
    if (status == SPISOR_OK && !runtime_read_ready_entries(read.manifest, manifest)) {
        status = SPISOR_OUT_OF_MEMORY;
    }
    if (status == SPISOR_OK) {
        *description = read.manifest;
        read.manifest = NULL;
    }
    runtime_scope_manifest_free(&read);
    return status;
}

/** Adds the plugin found and its description, which it owns from then on; 0 when memory runs out. */
static int add_plugin(cJSON *plugins, cJSON *descriptions, const cJSON *found, cJSON *description) {
    cJSON *plugin = cJSON_CreateObject();
    int added = plugin != NULL && cJSON_AddStringToObject(plugin, "id", runtime_json_text(found, "id")) != NULL &&
                cJSON_AddStringToObject(plugin, "version", runtime_json_text(found, "version")) != NULL &&
                cJSON_AddItemToArray(plugins, plugin);
    if (!added) {
        cJSON_Delete(plugin);
    }
    if (!added || !cJSON_AddItemToArray(descriptions, description)) {
        cJSON_Delete(description);
        return 0;
    }
    return 1;
}

/** Adds each problem cache.locate answered; 0 when memory runs out. */
static int add_located_problems(cJSON *problems, const cJSON *located) {
    const cJSON *problem;
    cJSON_ArrayForEach(problem, cJSON_GetObjectItemCaseSensitive(located, "problems")) {
        if (!add_problem(problems, runtime_json_text(problem, "id"), runtime_json_text(problem, "version"),
                         runtime_json_text(problem, "detail"), runtime_json_text(problem, "fix"))) {
            return 0;
        }
    }
    return 1;
}

/** Adds a plugin cache.locate found to plugins when its scope reads its manifest, else to problems; 0 on OOM. */
static int add_found(cJSON *plugins, cJSON *descriptions, cJSON *problems, const cJSON *found, const char *home,
                     const char *portable) {
    cJSON *description = NULL;
    spisor_refusal refused = SPISOR_INIT(spisor_refusal);
    spisor_status status =
        checked_description(runtime_json_text(found, "manifest"), home, portable, &description, &refused);
    int added = status == SPISOR_OK && add_plugin(plugins, descriptions, found, description);
    if (status == SPISOR_REFUSED) {
        added = add_problem(problems, runtime_json_text(found, "id"), runtime_json_text(found, "version"),
                            refused.detail, refused.fix == NULL ? MANIFEST_FIX : refused.fix);
    }
    spisor_refusal_release(&refused);
    return added;
}

/**
 * Adds to session each plugin of layers the cache locates and its scope reads, in id order, as `plugins` and its
 * checked description as `descriptions`, and each it cannot draw to `problems`; 0 when memory runs out.
 *
 * @implNote The host's run starts without a plugin it cannot locate, and the session draws the rest the same way, so
 * one unreadable plugin never blanks the home; it is listed under problems, since a plugin missing from the home
 * would otherwise read as one never enabled.
 */
static int add_plugins(cJSON *session, cJSON *problems, const runtime_loader_layers *layers, const char *cache,
                       const char *portable) {
    const char *home = runtime_json_text(layers->registration, "home");
    cJSON *plugins = cJSON_AddArrayToObject(session, "plugins");
    cJSON *descriptions = cJSON_AddArrayToObject(session, "descriptions");
    cJSON *located = plugins == NULL || descriptions == NULL ? NULL
                                                             : runtime_cache_locate_plugins(cache, layers->plugins);
    const cJSON *found;
    int added = located != NULL && add_located_problems(problems, located);
    const cJSON *found_plugins = added ? cJSON_GetObjectItemCaseSensitive(located, "located") : NULL;
    cJSON_ArrayForEach(found, found_plugins) {
        added = add_found(plugins, descriptions, problems, found, home, portable);
        if (!added) {
            break;
        }
    }
    cJSON_Delete(located);
    return added;
}

/** The version a plugin enabled with none installed would be fetched at, else its pin, else NULL. */
static const char *wanted_version(const cJSON *resolved, const cJSON *candidate) {
    const cJSON *fetch;
    const char *id = runtime_json_text(candidate, "id");
    cJSON_ArrayForEach(fetch, cJSON_GetObjectItemCaseSensitive(resolved, "fetch")) {
        if (strcmp(runtime_json_text(fetch, "id"), id) == 0) {
            return runtime_json_text(fetch, "version");
        }
    }
    return runtime_json_text(candidate, "pin");
}

/** Adds to problems each plugin the host's settings enable that has no version installed to run; 0 on OOM. */
static int add_uninstalled(cJSON *problems, const runtime_loader_layers *layers) {
    cJSON *candidates = runtime_plugin_candidates(layers->settings, NULL);
    const cJSON *candidate;
    int added = candidates != NULL;
    cJSON_ArrayForEach(candidate, candidates) {
        const char *id = runtime_json_text(candidate, "id");
        const char *parts[2] = {id, " is enabled but not installed"};
        char *detail = cJSON_HasObjectItem(layers->plugins, id) ? NULL : spisor_joined_text(parts, 2);
        added = cJSON_HasObjectItem(layers->plugins, id) ||
                (detail != NULL &&
                 add_problem(problems, id, wanted_version(layers->resolved, candidate), detail, NOT_INSTALLED_FIX));
        spisor_memory_release(detail);
        if (!added) {
            break;
        }
    }
    cJSON_Delete(candidates);
    return added;
}

static cJSON *row_of(const cJSON *rows, const char *id) {
    cJSON *row;
    cJSON_ArrayForEach(row, rows) {
        if (strcmp(runtime_json_text(row, "id"), id) == 0) {
            return row;
        }
    }
    return NULL;
}

/** Adds to the problem of id the name the catalog states for the plugin, if any; 0 when memory runs out. */
static int name_problem(cJSON *problems, const cJSON *catalog, const char *id) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(catalog, "items"), id);
    const char *name = runtime_json_nonempty_text(item, "displayName");
    return name == NULL || cJSON_AddStringToObject(row_of(problems, id), "displayName", name) != NULL;
}

/** Adds to problems each enabled plugin that is the front door of another application; 0 when memory runs out. */
static int add_left_out(cJSON *problems, const runtime_loader_layers *layers) {
    const cJSON *choice;
    cJSON_ArrayForEach(choice, cJSON_GetObjectItemCaseSensitive(layers->settings, "plugins")) {
        if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(choice, RUNTIME_LEFT_OUT))) {
            continue;
        }
        const char *parts[2] = {choice->string, " serves another application and runs only in its sessions"};
        char *detail = spisor_joined_text(parts, 2);
        int added = detail != NULL && add_problem(problems, choice->string, NULL, detail, LEFT_OUT_FIX) &&
                    name_problem(problems, layers->catalog, choice->string);
        spisor_memory_release(detail);
        if (!added) {
            return 0;
        }
    }
    return 1;
}

static const cJSON *items_of(const cJSON *catalog) {
    const cJSON *items = cJSON_GetObjectItemCaseSensitive(catalog, "items");
    return cJSON_IsObject(items) ? items->child : NULL;
}

static const char *newest_of(const cJSON *versions) {
    const char *newest = NULL;
    const cJSON *version;
    cJSON_ArrayForEach(version, versions) {
        if (cJSON_IsString(version) &&
            (newest == NULL || runtime_catalog_compare_versions(version->valuestring, newest) > 0)) {
            newest = version->valuestring;
        }
    }
    return newest;
}

/** Adds what is ready to pick in the plugin of the manifest at path, nothing when its file is wrong; 0 out of memory. */
static int add_ready(cJSON *row, cJSON *manifest, const char *path) {
    int is_read = manifest == NULL || runtime_read_ready_entries(manifest, path);
    cJSON *ready = is_read ? runtime_ready_list(manifest) : NULL;
    if (cJSON_GetArraySize(ready) > 0) {
        return runtime_add_owned(row, "ready", ready);
    }
    int is_whole = ready != NULL;
    cJSON_Delete(ready);
    return is_whole;
}

/** Adds a row of the installed plugin at version, with the name, what it provides and what is ready to pick in it. */
static cJSON *add_installed_row(cJSON *group, const char *cache, const char *id, const char *version) {
    static const char *const path[] = {"capabilities", "provides", NULL};
    cJSON *plugins = cJSON_CreateObject();
    cJSON *located = plugins == NULL || cJSON_AddStringToObject(plugins, id, version) == NULL
                         ? NULL
                         : runtime_cache_locate_plugins(cache, plugins);
    const cJSON *found = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(located, "located"), 0);
    int out_of_memory = located == NULL;
    cJSON *manifest = found == NULL ? NULL : runtime_read_node_json(runtime_json_text(found, "manifest"), &out_of_memory);
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(manifest, "displayName");
    const cJSON *provides = at(manifest, path);
    int added = !out_of_memory && add_row(group, id, version);
    cJSON *row = added ? row_of(group, id) : NULL;
    added = added && (name == NULL || runtime_add_owned(row, "displayName", cJSON_Duplicate(name, 1))) &&
            (provides == NULL || runtime_add_owned(row, "provides", cJSON_Duplicate(provides, 1))) &&
            add_ready(row, manifest, runtime_json_text(found, "manifest"));
    cJSON_Delete(manifest);
    cJSON_Delete(located);
    cJSON_Delete(plugins);
    return added ? row : NULL;
}

/**
 * Marks with switchedOff the rows of detected that the user switched off, adding the ones no catalog lists; 0 when memory
 * runs out.
 */
static int mark_switched_off(cJSON *detected, const cJSON *settings, const cJSON *cached, const char *cache) {
    const cJSON *choice;
    cJSON_ArrayForEach(choice, cJSON_GetObjectItemCaseSensitive(settings, "plugins")) {
        const cJSON *versions = cJSON_GetObjectItemCaseSensitive(cached, choice->string);
        const char *newest = runtime_is_switched_off(settings, choice->string) ? newest_of(versions) : NULL;
        cJSON *row = newest == NULL ? NULL : row_of(detected, choice->string);
        if (newest != NULL && row == NULL) {
            row = add_installed_row(detected, cache, choice->string, newest);
        }
        if (newest != NULL && (row == NULL || cJSON_AddTrueToObject(row, "switchedOff") == NULL)) {
            return 0;
        }
    }
    return 1;
}

/**
 * Adds the installed, detected and available groups to session, leaving out of the last two every plugin that runs
 * or is a problem; 0 when memory runs out.
 */
static int add_groups(cJSON *session, const cJSON *plugins, const cJSON *problems, const runtime_loader_layers *layers,
                      const char *cache) {
    cJSON *installed = cJSON_AddArrayToObject(session, "installed");
    cJSON *detected = cJSON_AddArrayToObject(session, "detected");
    cJSON *available = cJSON_AddArrayToObject(session, "available");
    int groups = installed != NULL && detected != NULL && available != NULL;
    cJSON *cached = groups ? runtime_active_versions(cache, layers->settings, layers->catalog) : NULL;
    const cJSON *plugin;
    const cJSON *item;
    int added = cached != NULL;
    for (plugin = added ? plugins->child : NULL; added && plugin != NULL; plugin = plugin->next) {
        added = add_row(installed, runtime_json_text(plugin, "id"), runtime_json_text(plugin, "version"));
    }
    for (item = added ? items_of(layers->catalog) : NULL; added && item != NULL; item = item->next) {
        const char *kind = runtime_json_text(item, "kind");
        const cJSON *versions = cJSON_GetObjectItemCaseSensitive(cached, item->string);
        if (kind != NULL && strcmp(kind, "plugin") == 0 && !is_listed(plugins, item->string) &&
            !is_listed(problems, item->string)) {
            cJSON *group = versions != NULL ? detected : available;
            added = add_row(group, item->string,
                            versions != NULL ? newest_of(versions) : runtime_json_text(item, "latest")) &&
                    describe_row(group, item);
        }
    }
    added = added && mark_switched_off(detected, layers->settings, cached, cache);
    cJSON_Delete(cached);
    return added;
}

/** The host's ui settings, an empty record for none or one that is not a record; NULL when memory runs out. */
static cJSON *ui_settings(const cJSON *settings) {
    const cJSON *ui = cJSON_GetObjectItemCaseSensitive(settings, "ui");
    return cJSON_IsObject(ui) ? cJSON_Duplicate(ui, 1) : cJSON_CreateObject();
}

/** Adds the problem of sources none of which yields a catalog, when none does; 0 when memory runs out. */
static int add_unyielding(cJSON *problems, const runtime_loader_layers *layers) {
    return layers->yielding > 0 ||
           add_problem(problems, CATALOG_PROBLEM_ID, NULL, CATALOG_DETAIL, CATALOG_FIX);
}

/** The manifest of the front door, the first plugin the standard requires, NULL when session holds none. */
static const cJSON *front_door_of(const cJSON *session, const cJSON *standard) {
    const char *front_door = cJSON_GetStringValue(
        cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(standard, "plugins"), 0));
    const cJSON *description;
    cJSON_ArrayForEach(description, cJSON_GetObjectItemCaseSensitive(session, "descriptions")) {
        if (front_door != NULL && strcmp(runtime_json_text(description, "id"), front_door) == 0) {
            return description;
        }
    }
    return NULL;
}

/** The setting the front door's manifest names as holding the model map, NULL when it names none. */
static const char *model_map_setting(const cJSON *front_door) {
    static const char *const path[] = {"frontDoor", "modelMap", NULL};
    const char *target = cJSON_GetStringValue(at(front_door, path));
    int names_setting = target != NULL && strncmp(target, SETTING_TARGET, sizeof SETTING_TARGET - 1) == 0;
    return names_setting ? target + sizeof SETTING_TARGET - 1 : NULL;
}

/**
 * Whether the front door takes the application's own login in its model map: the setting's declaration has to allow the
 * entry, as one that knows of none refuses it. -1 when memory runs out.
 */
static int takes_own_login(const cJSON *front_door) {
    const char *setting = model_map_setting(front_door);
    const cJSON *declaration =
        setting == NULL ? NULL
                        : cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(front_door, "settings"), setting);
    char path[64];
    spisor_shape_fault fault = {path, sizeof path, NULL, NULL};
    if (!cJSON_HasObjectItem(declaration, "shape")) {
        return 0;
    }
    cJSON *map = cJSON_CreateObject();
    cJSON *chain = cJSON_AddArrayToObject(map, "any");
    cJSON *own = cJSON_CreateObject();
    int built = chain != NULL && own != NULL && cJSON_AddTrueToObject(own, "ownLogin") != NULL;
    if (!built || !cJSON_AddItemToArray(chain, own)) {
        cJSON_Delete(own);
        cJSON_Delete(map);
        return -1;
    }
    int takes = runtime_setting_value_holds(declaration, map, &fault);
    cJSON_Delete(map);
    return takes;
}

/** What a provider provides: the capability the standard names, else the only one the front door consumes, or NULL. */
static const char *provider_capability(const cJSON *front_door, const cJSON *standard) {
    static const char *const named_path[] = {"application", "proxy", "providerCapability", NULL};
    static const char *const consumed_path[] = {"capabilities", "consumes", NULL};
    const char *named = cJSON_GetStringValue(at(standard, named_path));
    const cJSON *consumed = at(front_door, consumed_path);
    return named != NULL || cJSON_GetArraySize(consumed) != 1 ? named : cJSON_GetStringValue(consumed->child);
}

/** Adds frontDoor, modelMap and slots when the loader's application can have its models mapped; 0 out of memory. */
static int add_model_map(cJSON *loader, const cJSON *front_door, const cJSON *standard) {
    static const char *const tiers_path[] = {"application", "proxy", "modelVariables", "tiers", NULL};
    const char *setting = model_map_setting(front_door);
    const cJSON *tiers = at(standard, tiers_path);
    return setting == NULL || (cJSON_AddStringToObject(loader, "frontDoor", runtime_json_text(front_door, "id")) != NULL &&
                               cJSON_AddStringToObject(loader, "modelMap", setting) != NULL &&
                               (tiers == NULL || runtime_add_owned(loader, "slots", cJSON_Duplicate(tiers, 1))));
}

/**
 * Adds to problems why the settings holding the front door's model map cannot be read, nothing when they can; 0 out of memory.
 *
 * @implNote A page reads a file that is damaged as one that says nothing, which would show a choice that is there as none.
 */
static int add_unread_map(cJSON *problems, const cJSON *front_door, const char *home, const char *portable) {
    runtime_config_request request = runtime_config_request_of(home, portable);
    spisor_refusal doubt = SPISOR_INIT(spisor_refusal);
    cJSON *map = NULL;
    int seen = 0;
    request.key = model_map_setting(front_door);
    if (request.key == NULL) {
        return 1;
    }
    request.plugin = runtime_json_text(front_door, "id");
    request.config = cJSON_GetObjectItemCaseSensitive(front_door, "config");
    request.access = cJSON_GetObjectItemCaseSensitive(front_door, "access");
    spisor_status status = runtime_config_sure_value(&request, &seen, &map, &doubt);
    int added = status != SPISOR_OUT_OF_MEMORY &&
                (status == SPISOR_OK || add_problem(problems, request.plugin, runtime_json_text(front_door, "version"),
                                                    doubt.detail, doubt.fix));
    spisor_refusal_release(&doubt);
    cJSON_Delete(map);
    return added;
}

/** Adds the loader's own facts to session, nothing for a host that is none; 0 when memory runs out. */
static int add_loader(cJSON *session, const cJSON *standard) {
    static const char *const label_path[] = {"application", "label", NULL};
    static const char *const own_login_path[] = {"application", "proxy", "ownLogin", "label", NULL};
    static const char *const compaction_path[] = {"application", "proxy", "modelVariables", "window", "compaction", NULL};
    const char *label = cJSON_GetStringValue(at(standard, label_path));
    const cJSON *front_door = front_door_of(session, standard);
    const char *capability = provider_capability(front_door, standard);
    int takes_own = takes_own_login(front_door);
    const char *own_login = takes_own == 1 ? cJSON_GetStringValue(at(standard, own_login_path)) : NULL;
    cJSON *loader = label == NULL ? NULL : cJSON_AddObjectToObject(session, "loader");
    return label == NULL ||
           (loader != NULL && takes_own >= 0 && cJSON_AddStringToObject(loader, "application", label) != NULL &&
            (capability == NULL || cJSON_AddStringToObject(loader, "providerCapability", capability) != NULL) &&
            (own_login == NULL || cJSON_AddStringToObject(loader, "ownLogin", own_login) != NULL) &&
            cJSON_AddBoolToObject(loader, "isShortened", at(standard, compaction_path) != NULL) != NULL &&
            add_model_map(loader, front_door, standard));
}

/** The session over layers of the loader of standard; NULL when memory runs out. */
static cJSON *session_over(const runtime_loader_layers *layers, const cJSON *standard, const char *host_id,
                           const cJSON *places) {
    const char *cache = runtime_json_text(places, "cache");
    cJSON *session = cJSON_CreateObject();
    cJSON *problems = cJSON_CreateArray();
    int built = session != NULL && problems != NULL &&
                add_plugins(session, problems, layers, cache, runtime_json_text(places, "portable")) &&
                add_uninstalled(problems, layers) && add_left_out(problems, layers) &&
                cJSON_AddStringToObject(session, "host", host_id) != NULL &&
                cJSON_AddStringToObject(session, "home", runtime_json_text(layers->registration, "home")) != NULL &&
                runtime_add_owned(session, "places", cJSON_Duplicate(places, 1)) &&
                runtime_add_owned(session, "ui", ui_settings(layers->settings)) &&
                add_groups(session, cJSON_GetObjectItemCaseSensitive(session, "plugins"), problems, layers, cache) &&
                add_unyielding(problems, layers) && add_loader(session, standard) &&
                add_unread_map(problems, front_door_of(session, standard),
                               runtime_json_text(layers->registration, "home"), runtime_json_text(places, "portable")) &&
                runtime_add_owned(session, "sources", cJSON_Duplicate(layers->sources, 1));
    if (built) {
        built = runtime_add_owned(session, "problems", problems);
        problems = NULL;
    }
    cJSON_Delete(problems);
    if (!built) {
        cJSON_Delete(session);
        return NULL;
    }
    return session;
}

/** The session over layers; NULL when memory runs out. */
static cJSON *session_of(const runtime_loader_layers *layers, const char *host_id, const cJSON *places) {
    int out_of_memory = 0;
    cJSON *standard = runtime_loader_standard(runtime_json_text(places, "cache"), host_id,
                                              runtime_json_text(layers->registration, "version"), &out_of_memory);
    cJSON *session = out_of_memory ? NULL : session_over(layers, standard, host_id, places);
    cJSON_Delete(standard);
    return session;
}

int runtime_ui_is_catalog_problem(const cJSON *problem) {
    const char *detail = runtime_json_text(problem, "detail");
    return detail != NULL && strcmp(detail, CATALOG_DETAIL) == 0;
}

static int has_fix(const cJSON *problem, const char *expected) {
    const char *fix = runtime_json_text(problem, "fix");
    return fix != NULL && strcmp(fix, expected) == 0;
}

int runtime_ui_is_left_out_problem(const cJSON *problem) {
    return has_fix(problem, LEFT_OUT_FIX);
}

int runtime_ui_is_uninstalled_problem(const cJSON *problem) {
    return has_fix(problem, NOT_INSTALLED_FIX);
}

cJSON *runtime_ui_session(const cJSON *places, const char *host_id, cJSON **refusal) {
    runtime_loader_layers layers;
    cJSON *session;
    *refusal = NULL;
    if (!runtime_read_loader_layers(places, host_id, &layers, refusal)) {
        return NULL;
    }
    session = session_of(&layers, host_id, places);
    runtime_free_loader_layers(&layers);
    return session;
}
