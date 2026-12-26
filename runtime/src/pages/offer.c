#include "pages/offer.h"

#include <string.h>

#include "active_set.h"
#include "cache_install.h"
#include "cache_locate.h"
#include "cache_place.h"
#include "directory_tree.h"
#include "download/cancel.h"
#include "host_path.h"
#include "hosts_layers.h"
#include "install_holds.h"
#include "install_support.h"
#include "install_plugins.h"
#include "json_members.h"
#include "json_service.h"
#include "platform_key.h"
#include "plugin_choices.h"
#include "refusal_json.h"
#include "required_plugins.h"
#include "scope_manifest.h"
#include "spisor/allocation.h"
#include "spisor/definition.h"
#include "stopping.h"
#include "text_copy.h"

#define DAMAGED_FIX "install it again with spisor-host install"
#define CHANGED_FIX "choose it again to see what it wants now"
#define MISNAMED_FIX "ask the publisher of the catalog to correct the plugin"
#define UNLISTED_FIX "check the catalog sources in spisor-host's settings, then try again"

typedef struct offer_work {
    const runtime_pages_run_place *place;
    char *plugin;
    /** The offer the user agreed to, NULL where nothing was asked yet. */
    cJSON *agreed;
    download_cancel *stop;
} offer_work;

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int is_same_text(const char *left, const char *right) {
    return left != NULL && right != NULL && strcmp(left, right) == 0;
}

static cJSON *refusal_about(const char *before, const char *plugin, const char *after, const char *fix) {
    const char *parts[] = {before, plugin, after};
    return spisor_refusal_json(parts, 3, fix);
}

/** The `access` that the manifest at path states for version, none of it an empty list; NULL as access_of. */
static cJSON *read_access(const char *path, const char *version, cJSON **refusal) {
    runtime_scope_manifest read;
    spisor_refusal refused = SPISOR_INIT(spisor_refusal);
    memset(&read, 0, sizeof read);
    spisor_status status = runtime_read_scope_manifest(path, &read, &refused);
    const cJSON *stated = status == SPISOR_OK ? member(read.manifest, "access") : NULL;
    cJSON *access = NULL;
    if (status == SPISOR_OK && !is_same_text(runtime_json_text(read.manifest, "version"), version)) {
        const char *parts[] = {path, " does not name the version it is listed under, ", version};
        *refusal = spisor_refusal_json(parts, 3, MISNAMED_FIX);
    } else if (status == SPISOR_OK) {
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
        access = read_access(manifest, version, refusal);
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

/** {version, content, access}, access taken over; NULL when memory runs out. */
static cJSON *new_offer(const char *version, const char *content, cJSON *access) {
    cJSON *offer = cJSON_CreateObject();
    if (offer == NULL) {
        cJSON_Delete(access);
        return NULL;
    }
    if (!runtime_add_owned(offer, "access", access) || cJSON_AddStringToObject(offer, "version", version) == NULL ||
        !runtime_json_add_text(offer, "content", content)) {
        cJSON_Delete(offer);
        return NULL;
    }
    return offer;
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
    cJSON *offer = access == NULL ? NULL : new_offer(version, content, access);
    if (offer != NULL && !is_content(places, plugin, version, content, refusal)) {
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

/** Lets a sweep have what offer held. */
static void let_go(cJSON *offer) {
    const char *hold = runtime_json_text(offer, "hold");
    if (hold != NULL) {
        runtime_remove_file_entry(hold);
        cJSON_DeleteItemFromObjectCaseSensitive(offer, "hold");
    }
}

void runtime_pages_free_offer(cJSON *offer) {
    let_go(offer);
    cJSON_Delete(offer);
}

int runtime_pages_take_back(const cJSON *offer, const runtime_lock_wait *wait) {
    const cJSON *stored = member(offer, "stored");
    return stored == NULL || runtime_cache_take_back(runtime_json_text(stored, "cache"),
                                                     runtime_json_text(stored, "directory"), member(stored, "fetched"),
                                                     wait);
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

/** Has offer say what was stored for it, to be marked after a yes and taken back after a no; 0 when memory runs out. */
static int add_stored(cJSON *offer, const char *cache, const char *plugin,
                      const runtime_cache_installation *installation) {
    const cJSON *answer = runtime_cache_installation_answer(installation);
    cJSON *stored = cJSON_AddObjectToObject(offer, "stored");
    return stored != NULL && cJSON_AddStringToObject(stored, "cache", cache) != NULL &&
           cJSON_AddStringToObject(stored, "plugin", plugin) != NULL &&
           runtime_add_owned(stored, "directory", cJSON_Duplicate(member(answer, "directory"), 1)) &&
           runtime_add_owned(stored, "fetched", cJSON_Duplicate(member(answer, "fetched"), 1)) &&
           runtime_add_owned(stored, "hashes", cJSON_Duplicate(runtime_cache_installation_hashes(installation), 1)) &&
           runtime_add_owned(stored, "sizes", cJSON_Duplicate(runtime_cache_installation_sizes(installation), 1));
}

/** The offer of what installation stored; NULL as offer_of. */
static cJSON *offer_of_stored(const char *cache, const char *plugin, const char *version,
                              const runtime_cache_installation *installation, const char *hold, cJSON **refusal) {
    const char *const segments[] = {runtime_json_text(runtime_cache_installation_answer(installation), "directory"),
                                    RUNTIME_PLUGIN_MANIFEST};
    char *manifest = runtime_joined_segments(segments, 2);
    char *content = runtime_content_of_hashes(runtime_cache_installation_hashes(installation));
    cJSON *access = manifest == NULL || content == NULL ? NULL : read_access(manifest, version, refusal);
    cJSON *offer = access == NULL ? NULL : new_offer(version, content, access);
    if (offer != NULL &&
        (!add_stored(offer, cache, plugin, installation) || cJSON_AddStringToObject(offer, "hold", hold) == NULL)) {
        cJSON_Delete(offer);
        offer = NULL;
    }
    spisor_memory_release(content);
    spisor_memory_release(manifest);
    return offer;
}

/**
 * Fetches plugin at version, held, and answers its offer; NULL as offer_of, having left nothing it fetched.
 *
 * @implNote Its completion marker waits for the yes, since a host that has the plugin on runs whatever is marked.
 */
static cJSON *fetch_offer(const offer_work *work, const cJSON *item, const char *version, const char *hold,
                          cJSON **refusal) {
    const char *cache = runtime_json_text(work->place->places, "cache");
    runtime_cache_installation *installation = runtime_cache_store_version(cache, work->plugin, item, version,
                                                                           runtime_platform_key(), work->stop, refusal);
    if (installation == NULL) {
        return NULL;
    }
    cJSON *offer = offer_of_stored(cache, work->plugin, version, installation, hold, refusal);
    if (offer == NULL) {
        const cJSON *answer = runtime_cache_installation_answer(installation);
        const runtime_lock_wait wait = runtime_wait_for_locks(NULL);
        runtime_cache_take_back(cache, runtime_json_text(answer, "directory"), member(answer, "fetched"), &wait);
    }
    runtime_cache_free_installation(installation);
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
    cJSON *runs = cJSON_DetachItemFromObjectCaseSensitive(*refusal, "runs");
    cJSON_Delete(*refusal);
    *refusal = NULL;
    answer = cJSON_CreateObject();
    int is_built = runs == NULL || runtime_add_owned(answer, "runs", runs);
    if (!is_built || cJSON_AddTrueToObject(answer, "cancelled") == NULL) {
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

/** Marks what was fetched for the question as installed, unless it is by now; 0 as runtime_cache_mark_stored. */
static int complete_stored(const offer_work *work, cJSON **refusal) {
    const cJSON *stored = member(work->agreed, "stored");
    const char *version = runtime_json_text(work->agreed, "version");
    const runtime_cache_stored_version files = {runtime_json_text(stored, "cache"),
                                                runtime_json_text(stored, "directory"),
                                                work->plugin,
                                                version,
                                                member(stored, "hashes"),
                                                member(stored, "sizes")};
    int out_of_memory = 0;
    char *installed = content_of(work->place->places, work->plugin, version, &out_of_memory);
    int is_installed = installed != NULL;
    spisor_memory_release(installed);
    if (runtime_is_stopped(work->stop)) {
        *refusal = runtime_refusal("the install was stopped before it changed anything", "start it again");
        return 0;
    }
    return !out_of_memory && (is_installed || runtime_cache_mark_stored(&files, work->stop, refusal));
}

/** Whether the host of the work has its plugin on; 0 also when that cannot be told, *out_of_memory set when memory ran out. */
static int is_on(const offer_work *work, int *out_of_memory) {
    runtime_loader_layers layers;
    cJSON *refusal = NULL;
    if (!runtime_read_loader_layers(work->place->places, work->place->host_id, &layers, &refusal)) {
        *out_of_memory = refusal == NULL;
        cJSON_Delete(refusal);
        return 0;
    }
    int is_enabled = runtime_plugin_enabled(layers.settings, work->plugin);
    runtime_free_loader_layers(&layers);
    return is_enabled;
}

/** Whether a start would run what was agreed to; 0 and *out_of_memory as is_on. */
static int runs_anyway(const offer_work *work, int *out_of_memory) {
    cJSON *offer = NULL;
    cJSON *refusal = NULL;
    if (!is_on(work, out_of_memory)) {
        return 0;
    }
    int is_told = runtime_pages_installed_offer(work->place, work->plugin, &offer, &refusal);
    int runs = is_told && offer != NULL && runtime_pages_is_agreed(offer, work->agreed, work->plugin, &refusal);
    *out_of_memory = !runs && refusal == NULL && !(is_told && offer == NULL);
    cJSON_Delete(refusal);
    cJSON_Delete(offer);
    return runs;
}

/** ended, naming what a start runs all the same; NULL, having freed it, when memory runs out. */
static cJSON *with_what_runs(const offer_work *work, cJSON *ended) {
    int out_of_memory = 0;
    int runs = ended != NULL && runs_anyway(work, &out_of_memory);
    if (out_of_memory || (runs && cJSON_AddStringToObject(ended, "runs",
                                                          runtime_json_text(work->agreed, "version")) == NULL)) {
        cJSON_Delete(ended);
        return NULL;
    }
    return ended;
}

/** Takes back what was fetched for the offer of the work unless it is marked, or has ended, NULL for none, say that it is owed. */
static void take_back_agreed(offer_work *work, cJSON *ended) {
    const runtime_lock_wait wait = runtime_wait_for_locks(NULL);
    if (runtime_pages_take_back(work->agreed, &wait) || ended == NULL) {
        return;
    }
    let_go(work->agreed);
    if (cJSON_AddItemToObject(ended, "owed", work->agreed)) {
        work->agreed = NULL;
    }
}

static cJSON *take_back(void *context, cJSON **refusal) {
    cJSON *answer = cJSON_CreateObject();
    (void)refusal;
    take_back_agreed(context, answer);
    return answer;
}

static cJSON *install(void *context, cJSON **refusal) {
    offer_work *work = context;
    const runtime_pages_run_place *place = work->place;
    cJSON *plugins = NULL;
    cJSON *agreed = NULL;
    cJSON *report = NULL;
    if (complete_stored(work, refusal) &&
        is_content(place->places, work->plugin, runtime_json_text(work->agreed, "version"),
                   runtime_json_text(work->agreed, "content"), refusal) &&
        name_agreed(work, &plugins, &agreed)) {
        runtime_install_plugins_request request = {place->places, place->environment, place->host_id,
                                                   plugins,       agreed,             work->stop};
        report = runtime_install_plugins(&request, refusal);
    }
    cJSON_Delete(agreed);
    cJSON_Delete(plugins);
    if (report == NULL) {
        *refusal = with_what_runs(work, *refusal);
    }
    cJSON *answer = answer_of_stopped(work, report, refusal);
    take_back_agreed(work, answer != NULL ? answer : *refusal);
    return answer;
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
    runtime_pages_free_offer(work->agreed);
    spisor_memory_release(work);
}

static runtime_pages_run *start(const runtime_pages_run_place *place, const char *plugin, cJSON *agreed,
                                cJSON *(*perform)(void *context, cJSON **refusal)) {
    offer_work *context = spisor_memory_allocate_zeroed(1, sizeof *context);
    runtime_pages_work work = {context, perform, stop, release};
    if (context == NULL) {
        runtime_pages_free_offer(agreed);
    } else {
        context->place = place;
        context->plugin = spisor_copy_text(plugin);
        context->agreed = agreed;
        context->stop = download_cancel_create();
    }
    if (context == NULL || context->plugin == NULL || context->stop == NULL) {
        release(context);
        return NULL;
    }
    return runtime_pages_run_start(place->writer, &work);
}

runtime_pages_run *runtime_pages_take_back_run(const runtime_pages_run_place *place, cJSON *offer) {
    return start(place, "", offer, take_back);
}

runtime_pages_run *runtime_pages_look_run(const runtime_pages_run_place *place, const char *plugin) {
    return start(place, plugin, NULL, look);
}

runtime_pages_run *runtime_pages_install_run(const runtime_pages_run_place *place, const char *plugin,
                                             cJSON *agreed) {
    return start(place, plugin, agreed, install);
}
