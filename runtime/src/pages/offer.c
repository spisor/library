#include "pages/offer.h"

#include <string.h>

#include "cache_install.h"
#include "cache_locate.h"
#include "hosts_layers.h"
#include "install_plugins.h"
#include "json_members.h"
#include "json_service.h"
#include "platform_key.h"
#include "plugin_choices.h"
#include "refusal_json.h"
#include "scope_manifest.h"
#include "spisor/allocation.h"
#include "spisor/definition.h"
#include "text_copy.h"

#define DAMAGED_FIX "install it again with spisor-host install"
#define CHANGED_FIX "choose it again to see what it wants now"
#define UNLISTED_FIX "check the catalog sources in spisor-host's settings, then try again"

typedef struct offer_work {
    const runtime_pages_run_place *place;
    char *plugin;
    /** What the user agreed to, NULL where nothing was asked yet. */
    cJSON *agreed;
} offer_work;

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static cJSON *refusal_about(const char *before, const char *plugin, const char *after, const char *fix) {
    const char *parts[] = {before, plugin, after};
    return spisor_refusal_json(parts, 3, fix);
}

/** The `access` of the manifest at path, as runtime_pages_access_of answers it. */
static cJSON *read_access(const char *path, cJSON **refusal) {
    runtime_scope_manifest read;
    spisor_refusal refused = SPISOR_INIT(spisor_refusal);
    memset(&read, 0, sizeof read);
    spisor_status status = runtime_read_scope_manifest(path, &read, &refused);
    const cJSON *stated = status == SPISOR_OK ? member(read.manifest, "access") : NULL;
    cJSON *access = NULL;
    if (status == SPISOR_OK) {
        access = cJSON_IsArray(stated) ? cJSON_Duplicate(stated, 1) : cJSON_CreateArray();
    } else if (status == SPISOR_REFUSED) {
        *refusal = runtime_refusal(refused.detail, refused.fix == NULL ? DAMAGED_FIX : refused.fix);
    }
    spisor_refusal_release(&refused);
    runtime_scope_manifest_free(&read);
    return access;
}

cJSON *runtime_pages_access_of(const cJSON *places, const char *plugin, const char *version, cJSON **refusal) {
    cJSON *versions = cJSON_CreateObject();
    cJSON *located = cJSON_AddStringToObject(versions, plugin, version) == NULL
                         ? NULL
                         : runtime_cache_locate_plugins(runtime_json_text(places, "cache"), versions);
    const char *manifest = runtime_json_text(cJSON_GetArrayItem(member(located, "located"), 0), "manifest");
    cJSON *access = NULL;
    *refusal = NULL;
    if (manifest != NULL) {
        access = read_access(manifest, refusal);
    } else if (located != NULL) {
        *refusal = refusal_about("the installed files of ", plugin, " are damaged", DAMAGED_FIX);
    }
    cJSON_Delete(located);
    cJSON_Delete(versions);
    return access;
}

/** The version an install would take: the one the settings pin, else the latest; NULL when memory runs out. */
static char *version_to_take(const runtime_loader_layers *layers, const cJSON *item, const char *plugin) {
    cJSON *ids = cJSON_CreateArray();
    cJSON *id = cJSON_CreateString(plugin);
    int is_added = id != NULL && cJSON_AddItemToArray(ids, id);
    if (!is_added) {
        cJSON_Delete(id);
    }
    cJSON *targets = is_added ? runtime_pinned_candidates(ids, layers->settings) : NULL;
    const char *pin = runtime_json_text(cJSON_GetArrayItem(targets, 0), "pin");
    const char *latest = runtime_json_text(item, "latest");
    char *version = targets == NULL || (pin == NULL && latest == NULL) ? NULL : spisor_copy_text(pin != NULL ? pin : latest);
    cJSON_Delete(targets);
    cJSON_Delete(ids);
    return version;
}

static cJSON *fetch_and_read(const offer_work *work, const runtime_loader_layers *layers, cJSON **refusal) {
    const cJSON *item = member(member(layers->catalog, "items"), work->plugin);
    if (item == NULL) {
        *refusal = refusal_about("the catalog lists no plugin ", work->plugin, "", UNLISTED_FIX);
        return NULL;
    }
    char *version = version_to_take(layers, item, work->plugin);
    cJSON *fetched = version == NULL ? NULL
                                     : runtime_cache_install_version(runtime_json_text(work->place->places, "cache"),
                                                                     work->plugin, item, version, runtime_platform_key(),
                                                                     NULL, refusal);
    cJSON *access = fetched == NULL ? NULL : runtime_pages_access_of(work->place->places, work->plugin, version, refusal);
    cJSON_Delete(fetched);
    spisor_memory_release(version);
    return access;
}

static cJSON *look(void *context, cJSON **refusal) {
    const offer_work *work = context;
    runtime_loader_layers layers;
    if (!runtime_read_loader_layers(work->place->places, work->place->host_id, &layers, refusal)) {
        return NULL;
    }
    cJSON *access = fetch_and_read(work, &layers, refusal);
    runtime_free_loader_layers(&layers);
    return access;
}

int runtime_pages_is_agreed(const cJSON *access, const cJSON *agreed, const char *plugin, cJSON **refusal) {
    int is_agreed = cJSON_Compare(access, agreed, 1);
    if (!is_agreed) {
        *refusal = refusal_about("what ", plugin, " wants to access changed since you were asked", CHANGED_FIX);
    }
    return is_agreed;
}

/** @implNote Looks again, since the catalog may list another version by the time the user said yes. */
static int is_still_agreed(offer_work *work, cJSON **refusal) {
    cJSON *access = look(work, refusal);
    int is_agreed = access != NULL && runtime_pages_is_agreed(access, work->agreed, work->plugin, refusal);
    cJSON_Delete(access);
    return is_agreed;
}

static cJSON *install(void *context, cJSON **refusal) {
    offer_work *work = context;
    if (!is_still_agreed(work, refusal)) {
        return NULL;
    }
    cJSON *plugins = cJSON_CreateArray();
    cJSON *id = cJSON_CreateString(work->plugin);
    if (id == NULL || !cJSON_AddItemToArray(plugins, id)) {
        cJSON_Delete(id);
        cJSON_Delete(plugins);
        return NULL;
    }
    runtime_install_plugins_request request = {work->place->places, work->place->environment, work->place->host_id, plugins, NULL, NULL};
    cJSON *report = runtime_install_plugins(&request, refusal);
    cJSON_Delete(plugins);
    return report;
}

static void release(void *context) {
    offer_work *work = context;
    if (work != NULL) {
        spisor_memory_release(work->plugin);
        cJSON_Delete(work->agreed);
        spisor_memory_release(work);
    }
}

/** @implNote Neither work has a stop: what it fetches has its own time limit, and half an install is worse than a late end. */
static runtime_pages_run *start(const runtime_pages_run_place *place, const char *plugin, const cJSON *agreed,
                                cJSON *(*perform)(void *context, cJSON **refusal)) {
    offer_work *context = spisor_memory_allocate_zeroed(1, sizeof *context);
    runtime_pages_work work = {context, perform, NULL, release};
    if (context != NULL) {
        context->place = place;
        context->plugin = spisor_copy_text(plugin);
        context->agreed = cJSON_Duplicate(agreed, 1);
    }
    if (context == NULL || context->plugin == NULL || (agreed != NULL && context->agreed == NULL)) {
        release(context);
        return NULL;
    }
    return runtime_pages_run_start(place->writer, &work);
}

runtime_pages_run *runtime_pages_look_run(const runtime_pages_run_place *place, const char *plugin) {
    return start(place, plugin, NULL, look);
}

runtime_pages_run *runtime_pages_install_run(const runtime_pages_run_place *place, const char *plugin,
                                             const cJSON *agreed) {
    return start(place, plugin, agreed, install);
}
