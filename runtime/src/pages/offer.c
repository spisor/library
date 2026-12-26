#include "pages/offer.h"

#include <string.h>

#include "active_set.h"
#include "cache_install.h"
#include "cache_locate.h"
#include "cache_place.h"
#include "directory_tree.h"
#include "download/cancel.h"
#include "hosts_layers.h"
#include "install_holds.h"
#include "install_support.h"
#include "install_plugins.h"
#include "json_members.h"
#include "json_service.h"
#include "platform_key.h"
#include "plugin_choices.h"
#include "refusal_json.h"
#include "scope_manifest.h"
#include "spisor/allocation.h"
#include "spisor/definition.h"
#include "stopping.h"
#include "text_copy.h"

#define DAMAGED_FIX "install it again with spisor-host install"
#define CHANGED_FIX "choose it again to see what it wants now"
#define UNLISTED_FIX "check the catalog sources in spisor-host's settings, then try again"

typedef struct offer_work {
    const runtime_pages_run_place *place;
    char *plugin;
    /** What the user agreed to, NULL where nothing was asked yet. */
    cJSON *agreed;
    download_cancel *stop;
} offer_work;

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static cJSON *refusal_about(const char *before, const char *plugin, const char *after, const char *fix) {
    const char *parts[] = {before, plugin, after};
    return spisor_refusal_json(parts, 3, fix);
}

/** The `access` of the manifest at path, none of it an empty list; NULL as access_of. */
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

/** What the installed plugin at version wants to access; NULL with *refusal set, or with it NULL when memory runs out. */
static cJSON *access_of(const cJSON *places, const char *plugin, const char *version, cJSON **refusal) {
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

/**
 * What tells the installed files of plugin at version from any other, freed; NULL when it is not installed, or with
 * *out_of_memory set when memory runs out.
 */
static char *content_of(const cJSON *places, const char *plugin, const char *version, int *out_of_memory) {
    *out_of_memory = 0;
    char *directory = runtime_cache_bundle_directory(runtime_json_text(places, "cache"), plugin, version, out_of_memory);
    char *content = directory == NULL ? NULL : runtime_content_of(directory, out_of_memory);
    spisor_memory_release(directory);
    return content;
}

static int is_same_text(const char *left, const char *right) {
    return left != NULL && right != NULL && strcmp(left, right) == 0;
}

/** Whether plugin at version is installed with content still; 0 with *refusal set, or with it NULL when memory runs out. */
static int is_content(const cJSON *places, const char *plugin, const char *version, const char *content,
                      cJSON **refusal) {
    int out_of_memory = 0;
    char *found = content_of(places, plugin, version, &out_of_memory);
    int is_same = is_same_text(found, content);
    if (!is_same && !out_of_memory) {
        *refusal = refusal_about("the files of ", plugin, " you were asked about are gone or changed", CHANGED_FIX);
    }
    spisor_memory_release(found);
    return is_same;
}

/**
 * The offer of plugin at version as it is installed; NULL with *refusal set, or with it NULL when memory runs out.
 *
 * @implNote The content is told before the manifest is read and looked at once more after, so that the access is that of
 * the same files.
 */
static cJSON *offer_of(const cJSON *places, const char *plugin, const char *version, cJSON **refusal) {
    int out_of_memory = 0;
    char *content = content_of(places, plugin, version, &out_of_memory);
    cJSON *access = out_of_memory ? NULL : access_of(places, plugin, version, refusal);
    cJSON *offer = access == NULL ? NULL : cJSON_CreateObject();
    if (offer == NULL) {
        cJSON_Delete(access);
    }
    int is_built = offer != NULL && runtime_add_owned(offer, "access", access) &&
                   cJSON_AddStringToObject(offer, "version", version) != NULL &&
                   runtime_json_add_text(offer, "content", content);
    if (!is_built || !is_content(places, plugin, version, content, refusal)) {
        cJSON_Delete(offer);
        offer = NULL;
    }
    spisor_memory_release(content);
    return offer;
}

int runtime_pages_installed_offer(const runtime_pages_run_place *place, const char *plugin, cJSON **offer,
                                  cJSON **refusal) {
    runtime_loader_layers layers;
    char *version = NULL;
    *offer = NULL;
    if (!runtime_read_loader_layers(place->places, place->host_id, &layers, refusal)) {
        return 0;
    }
    int is_told = runtime_version_once_enabled(place->places, &layers, plugin, &version, refusal);
    if (is_told && version != NULL) {
        *offer = offer_of(place->places, plugin, version, refusal);
        is_told = *offer != NULL;
    }
    spisor_memory_release(version);
    runtime_free_loader_layers(&layers);
    return is_told;
}

int runtime_pages_is_agreed(const cJSON *offer, const cJSON *agreed, const char *plugin, cJSON **refusal) {
    int is_agreed = is_same_text(runtime_json_text(offer, "version"), runtime_json_text(agreed, "version")) &&
                    is_same_text(runtime_json_text(offer, "content"), runtime_json_text(agreed, "content"));
    if (!is_agreed) {
        *refusal = refusal_about("another version of ", plugin, " would run by now than the one you were asked about",
                                 CHANGED_FIX);
    }
    return is_agreed;
}

void runtime_pages_drop_offer(cJSON *offer) {
    const char *hold = runtime_json_text(offer, "hold");
    if (hold != NULL) {
        runtime_remove_file_entry(hold);
    }
    cJSON_Delete(offer);
}

/**
 * Keeps a sweep away from plugin at version, for as long as the offer lives that names the record, freed, in *hold; 0 when
 * memory runs out.
 */
static int hold_version(const cJSON *places, const char *plugin, const char *version, char **hold) {
    cJSON *versions = cJSON_CreateObject();
    *hold = runtime_hold_path(runtime_json_text(places, "state"));
    int is_held = *hold != NULL && cJSON_AddStringToObject(versions, plugin, version) != NULL &&
                  runtime_hold_versions(*hold, versions) != SPISOR_OUT_OF_MEMORY;
    cJSON_Delete(versions);
    return is_held;
}

/** Fetches plugin at version, held, and answers its offer; NULL as offer_of. */
static cJSON *fetch_offer(const offer_work *work, const cJSON *item, const char *version, const char *hold,
                          cJSON **refusal) {
    const cJSON *places = work->place->places;
    cJSON *fetched = runtime_cache_install_version(runtime_json_text(places, "cache"), work->plugin, item, version,
                                                   runtime_platform_key(), work->stop, refusal);
    cJSON *offer = fetched == NULL ? NULL : offer_of(places, work->plugin, version, refusal);
    cJSON_Delete(fetched);
    if (offer != NULL && cJSON_AddStringToObject(offer, "hold", hold) == NULL) {
        cJSON_Delete(offer);
        offer = NULL;
    }
    return offer;
}

static cJSON *hold_and_fetch(const offer_work *work, const runtime_loader_layers *layers, cJSON **refusal) {
    const cJSON *item = member(member(layers->catalog, "items"), work->plugin);
    if (item == NULL) {
        *refusal = refusal_about("the catalog lists no plugin ", work->plugin, "", UNLISTED_FIX);
        return NULL;
    }
    char *hold = NULL;
    char *version = version_to_take(layers, item, work->plugin);
    int is_held = version != NULL && hold_version(work->place->places, work->plugin, version, &hold);
    cJSON *offer = is_held ? fetch_offer(work, item, version, hold, refusal) : NULL;
    if (offer == NULL && hold != NULL) {
        runtime_remove_file_entry(hold);
    }
    spisor_memory_release(hold);
    spisor_memory_release(version);
    return offer;
}

/** answer, or for one that was refused after a stop {cancelled: true}; NULL as it was, or when memory runs out. */
static cJSON *answer_of_stopped(const offer_work *work, cJSON *answer, cJSON **refusal) {
    if (answer != NULL || *refusal == NULL || !runtime_is_stopped(work->stop)) {
        return answer;
    }
    cJSON_Delete(*refusal);
    *refusal = NULL;
    answer = cJSON_CreateObject();
    if (cJSON_AddTrueToObject(answer, "cancelled") == NULL) {
        cJSON_Delete(answer);
        return NULL;
    }
    return answer;
}

static cJSON *look(void *context, cJSON **refusal) {
    const offer_work *work = context;
    runtime_loader_layers layers;
    if (!runtime_read_loader_layers(work->place->places, work->place->host_id, &layers, refusal)) {
        return NULL;
    }
    cJSON *offer = hold_and_fetch(work, &layers, refusal);
    runtime_free_loader_layers(&layers);
    return answer_of_stopped(work, offer, refusal);
}

/** [plugin] in *plugins and {<plugin>: <what was agreed>} in *agreed; 0 when memory runs out. */
static int name_agreed(const offer_work *work, cJSON **plugins, cJSON **agreed) {
    *plugins = cJSON_CreateArray();
    *agreed = cJSON_CreateObject();
    return *plugins != NULL && *agreed != NULL && runtime_install_add_text(*plugins, work->plugin) &&
           runtime_add_owned(*agreed, work->plugin, cJSON_Duplicate(work->agreed, 1));
}

static cJSON *install(void *context, cJSON **refusal) {
    const offer_work *work = context;
    const runtime_pages_run_place *place = work->place;
    cJSON *plugins = NULL;
    cJSON *agreed = NULL;
    cJSON *report = NULL;
    if (is_content(place->places, work->plugin, runtime_json_text(work->agreed, "version"),
                   runtime_json_text(work->agreed, "content"), refusal) &&
        name_agreed(work, &plugins, &agreed)) {
        runtime_install_plugins_request request = {place->places, place->environment, place->host_id,
                                                   plugins,       agreed,             work->stop};
        report = runtime_install_plugins(&request, refusal);
    }
    cJSON_Delete(agreed);
    cJSON_Delete(plugins);
    return answer_of_stopped(work, report, refusal);
}

static void stop(void *context) {
    download_cancel_stop(((offer_work *)context)->stop);
}

static void release(void *context) {
    offer_work *work = context;
    if (work == NULL) {
        return;
    }
    if (work->stop != NULL) {
        download_cancel_release(work->stop);
    }
    spisor_memory_release(work->plugin);
    cJSON_Delete(work->agreed);
    spisor_memory_release(work);
}

static runtime_pages_run *start(const runtime_pages_run_place *place, const char *plugin, const cJSON *agreed,
                                cJSON *(*perform)(void *context, cJSON **refusal)) {
    offer_work *context = spisor_memory_allocate_zeroed(1, sizeof *context);
    runtime_pages_work work = {context, perform, stop, release};
    if (context != NULL) {
        context->place = place;
        context->plugin = spisor_copy_text(plugin);
        context->agreed = cJSON_Duplicate(agreed, 1);
        context->stop = download_cancel_create();
    }
    if (context == NULL || context->plugin == NULL || context->stop == NULL || (agreed != NULL && context->agreed == NULL)) {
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
