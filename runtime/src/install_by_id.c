#include "install_by_id.h"
#include "allocation.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cache_deploy.h"
#include "cache_install.h"
#include "catalog.h"
#include "catalog_read.h"
#include "catalog_semver.h"
#include "identity.h"
#include "identity_naula.h"
#include "json_service.h"
#include "naula/memory.h"
#include "naula/sha256.h"
#include "platform_key.h"
#include "spisor/file.h"
#include "naula/json.h"

#define INDEX_ASSET "weivel-index.json"
#define MESSAGE_SIZE 2048
#define CACHE_PROBLEM_SIZE 512

/** One install, and what kept the cache from holding naula's true tip, empty when nothing did. */
typedef struct install_request {
    const runtime_install_by_id_request *install;
    runtime_install_by_id_taker take;
    void *taken;
    char cache_problem[CACHE_PROBLEM_SIZE];
    int first_contact;
    int unwitnessed;
    int sole_offer;
} install_request;

/**
 * The admitted home a release is read from, its provider, host, number and owner/name as its provider answered, and
 * `name`, the name the repo.json at the true tip states.
 */
typedef struct release_home {
    const char *provider;
    const char *host;
    uint64_t number;
    const char *account;
    const char *repository_name;
    const char *name;
    char place[RUNTIME_PLACE_TEXT_SIZE];
} release_home;

typedef struct release_index {
    cJSON *catalog;
    const cJSON *item;
    char sha256[NAULA_SHA256_HEX_SIZE];
} release_index;

static cJSON *refuse(cJSON **refusal, const char *fix, const char *format, ...) {
    char message[MESSAGE_SIZE];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(message, sizeof message, format, arguments);
    va_end(arguments);
    *refusal = runtime_refusal(message, fix);
    return NULL;
}

static const char *text_of(const cJSON *object, const char *member) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, member);
    return cJSON_IsString(item) ? item->valuestring : NULL;
}

/** 1 for a text that is NULL or not empty; 0 with a refusal naming member for an empty one. */
static int check_optional_text(const char *text, const char *member, cJSON **refusal) {
    if (text != NULL && text[0] == '\0') {
        refuse(refusal, "pass each text as a non-empty string, or none", "%s is not usable text", member);
        return 0;
    }
    return 1;
}

static int check_required_text(const char *text, const char *member, cJSON **refusal) {
    if (!check_optional_text(text, member, refusal)) {
        return 0;
    }
    if (text == NULL) {
        refuse(refusal, "pass id, at, cache and plugin_directory and, when they are known, version",
               "the call carries no %s", member);
        return 0;
    }
    return 1;
}

static int check_texts(const runtime_install_by_id_request *install, cJSON **refusal) {
    return check_required_text(install->id, "id", refusal) && check_required_text(install->cache, "cache", refusal) &&
           check_required_text(install->plugin_directory, "plugin_directory", refusal) &&
           check_optional_text(install->version, "version", refusal) &&
           check_optional_text(install->accept_rewrite, "accept_rewrite", refusal) &&
           check_optional_text(install->accept_number, "accept_number", refusal);
}

/** 1 for an id of a home's repo; 0 with a refusal, or without one out of memory. */
static int check_id(const char *id, cJSON **refusal) {
    runtime_identity_kind kind = runtime_identity_kind_of(id);
    if (kind == RUNTIME_IDENTITY_NOT_AN_ID) {
        refuse(refusal, "send an id such as git:<root commit>", "the id is not valid");
    } else if (kind == RUNTIME_IDENTITY_LOCAL) {
        refuse(refusal, "a local plugin is deployed from its folder, not installed", "%s names no home to install from",
               id);
    }
    return kind == RUNTIME_IDENTITY_GIT;
}

static void refuse_naula(const naula_refusal *refused, cJSON **refusal) {
    char message[MESSAGE_SIZE];
    runtime_identity_refusal_text(refused, message, sizeof message);
    *refusal = runtime_refusal(message, runtime_identity_refusal_fix(refused));
}

static naula_refusal empty_refusal(void) {
    naula_refusal refused;
    memset(&refused, 0, sizeof refused);
    refused.size = sizeof refused;
    return refused;
}

static cJSON *catalog_around(const char *id, const cJSON *item) {
    cJSON *catalog = cJSON_CreateObject();
    int formatted = catalog != NULL && cJSON_AddNumberToObject(catalog, "format", RUNTIME_CATALOG_FORMAT) != NULL;
    cJSON *items = formatted ? cJSON_AddObjectToObject(catalog, "items") : NULL;
    cJSON *copy = items == NULL ? NULL : cJSON_Duplicate(item, 1);
    if (copy == NULL || !cJSON_AddItemToObject(items, id, copy)) {
        cJSON_Delete(copy);
        cJSON_Delete(catalog);
        catalog = NULL;
    }
    return catalog;
}

static void refuse_catalog(runtime_catalog_refusal *catalog_refusal, const char *url, cJSON **refusal) {
    char *message = runtime_catalog_refusal_message(catalog_refusal);
    refuse(refusal, catalog_refusal->fix == NULL ? "correct the release index" : catalog_refusal->fix, "%s is not a usable release index: %s",
           url, message == NULL ? "it is refused" : message);
    spisor_memory_release(message);
    runtime_catalog_free_refusal(catalog_refusal);
}

/** The index's one item, checked as a catalog item with its file urls resolved against the index's own url. */
static cJSON *read_catalog(const char *id, const char *url, const uint8_t *bytes, size_t length, cJSON **refusal) {
    int out_of_memory = 0;
    cJSON *item = NULL;
    out_of_memory = naula_json_parse_keeping_last_value(bytes, length, &item, &(const char *){NULL}) == NAULA_OUT_OF_MEMORY;
    cJSON *wrapped = cJSON_IsObject(item) ? catalog_around(id, item) : NULL;
    char *text = wrapped == NULL ? NULL : cJSON_PrintUnformatted(wrapped);
    runtime_catalog_refusal catalog_refusal;
    cJSON *catalog = NULL;
    spisor_status status =
        text == NULL ? SPISOR_OK : runtime_catalog_read_text(text, strlen(text), url, &catalog, &catalog_refusal);
    if (status == SPISOR_REFUSED) {
        refuse_catalog(&catalog_refusal, url, refusal);
    } else if (status == SPISOR_OUT_OF_MEMORY) {
        runtime_catalog_free_refusal(&catalog_refusal);
    } else if (text == NULL && item != NULL && !cJSON_IsObject(item)) {
        refuse(refusal, "publish the catalog item as a JSON object", "%s is not a JSON object", url);
    } else if (text == NULL && item == NULL && !out_of_memory) {
        refuse(refusal, "publish the catalog item as JSON", "%s is not JSON", url);
    }
    cJSON_free(text);
    cJSON_Delete(wrapped);
    cJSON_Delete(item);
    return catalog;
}

static void digest_of(const uint8_t *bytes, size_t length, char sha256[NAULA_SHA256_HEX_SIZE]) {
    naula_sha256 hash;
    naula_sha256_start(&hash);
    naula_sha256_add(&hash, bytes, length);
    naula_sha256_hex(&hash, sha256);
}

static int is_plugin_item(const cJSON *item, cJSON **refusal) {
    const char *kind = text_of(item, "kind");
    if (kind != NULL && strcmp(kind, "plugin") == 0) {
        return 1;
    }
    refuse(refusal, "install.byId installs plugins", "the release index describes an item of kind %s", kind == NULL ? "(none)" : kind);
    return 0;
}

/** Reads the asset of the home's latest release through its provider, by number; `refused` says why it did not. */
static naula_status read_index_asset(const release_home *home, naula_release_index *read, naula_refusal *refused) {
    naula_providers *providers = NULL;
    naula_status status = runtime_identity_providers(&providers);
    const naula_provider *provider =
        status == NAULA_OK ? naula_providers_find(providers, home->provider, refused) : NULL;
    if (status != NAULA_OK || provider == NULL) {
        return status != NAULA_OK ? status : NAULA_REFUSED;
    }
    return provider->release_index(provider->context, home->host, home->number, NULL, INDEX_ASSET, NULL, read,
                                   refused);
}

/** Checks the index read as the catalog of its one plugin item; 0 with a refusal, or without one out of memory. */
static int take_release_index(const install_request *request, const naula_release_index *read, release_index *index,
                              cJSON **refusal) {
    const char *id = request->install->id;
    index->catalog = read_catalog(id, read->url, read->bytes, read->length, refusal);
    digest_of(read->bytes, read->length, index->sha256);
    index->item = index->catalog == NULL
                      ? NULL
                      : cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(index->catalog, "items"), id);
    return index->item != NULL && is_plugin_item(index->item, refusal);
}

static int add_text(cJSON *answer, const char *member, const char *value) {
    return cJSON_AddStringToObject(answer, member, value == NULL ? "" : value) != NULL;
}

static int add_homes(cJSON *answer, const naula_resolution *resolution) {
    cJSON *homes = cJSON_AddArrayToObject(answer, "homes");
    for (size_t index = 0; homes != NULL && index < resolution->home_count; index++) {
        char text[RUNTIME_PLACE_TEXT_SIZE];
        cJSON *home = runtime_identity_place_text(&resolution->homes[index], text, sizeof text)
                          ? cJSON_CreateString(text)
                          : NULL;
        if (home == NULL || !cJSON_AddItemToArray(homes, home)) {
            cJSON_Delete(home);
            return 0;
        }
    }
    return homes != NULL;
}

static int add_verdict(cJSON *verdicts, const naula_verdict *verdict) {
    char home[RUNTIME_PLACE_TEXT_SIZE];
    cJSON *row = cJSON_CreateObject();
    if (row == NULL || !runtime_identity_place_text(&verdict->home, home, sizeof home) ||
        !add_text(row, "home", home) || cJSON_AddBoolToObject(row, "admitted", verdict->admitted) == NULL ||
        !add_text(row, "code", verdict->code) || !add_text(row, "detail", verdict->detail) ||
        !cJSON_AddItemToArray(verdicts, row)) {
        cJSON_Delete(row);
        return 0;
    }
    return 1;
}

static int add_verdicts(cJSON *answer, const naula_resolution *resolution) {
    cJSON *verdicts = cJSON_AddArrayToObject(answer, "verdicts");
    for (size_t index = 0; verdicts != NULL && index < resolution->verdict_count; index++) {
        if (!add_verdict(verdicts, &resolution->verdicts[index])) {
            return 0;
        }
    }
    return verdicts != NULL;
}

static int add_dispute(cJSON *disputes, const runtime_identity_disputed *disputed) {
    cJSON *row = cJSON_CreateObject();
    if (row == NULL || !add_text(row, "account", disputed->account) ||
        !add_text(row, "recordedNumber", disputed->recorded_number) ||
        !add_text(row, "offeredNumber", disputed->offered_number) || !add_text(row, "accept", disputed->accept) ||
        !cJSON_AddItemToArray(disputes, row)) {
        cJSON_Delete(row);
        return 0;
    }
    return 1;
}

static int add_disputes(cJSON *answer, const runtime_identity_acceptance *acceptance) {
    cJSON *disputes = cJSON_AddArrayToObject(answer, "disputes");
    for (size_t index = 0; disputes != NULL && index < acceptance->dispute_count; index++) {
        if (!add_dispute(disputes, &acceptance->disputes[index])) {
            return 0;
        }
    }
    return disputes != NULL;
}

static cJSON *acceptance_answer(const install_request *request, const runtime_identity_acceptance *acceptance) {
    cJSON *answer = cJSON_CreateObject();
    int built = answer != NULL && add_text(answer, "id", request->install->id);
    if (built && acceptance->rewrite_needed) {
        built = add_text(answer, "recordedTip", acceptance->recorded_tip) &&
                add_text(answer, "offeredTip", acceptance->offered_tip) &&
                cJSON_AddTrueToObject(answer, "needsRewriteAcceptance") != NULL;
    } else if (built) {
        built = add_disputes(answer, acceptance) && cJSON_AddTrueToObject(answer, "needsNumberAcceptance") != NULL;
    }
    if (!built) {
        cJSON_Delete(answer);
        answer = NULL;
    }
    return answer;
}

static const char *commit_of(const cJSON *item, const char *version) {
    return text_of(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(item, "versions"), version), "commit");
}

/** The home at `index` as a release is read from it; 0 when it serves no true tip or is no provider's repository. */
static int release_home_at(const naula_resolution *resolution, size_t index, release_home *home) {
    const naula_place *place = &resolution->homes[index];
    const naula_repository *repository = &resolution->repositories[index];
    memset(home, 0, sizeof *home);
    if (!runtime_identity_serves_the_true_tip(resolution, index) || place->kind != NAULA_HOME_PROVIDER ||
        repository->account == NULL || repository->name == NULL ||
        !runtime_identity_place_text(place, home->place, sizeof home->place)) {
        return 0;
    }
    home->provider = place->provider;
    home->host = place->host;
    home->number = place->number;
    home->account = repository->account;
    home->repository_name = repository->name;
    home->name = resolution->file.name;
    return 1;
}

/** Hands the answer to the request's taker, so the caller holds it before it is answered. */
static spisor_status take_answer(const install_request *request, const cJSON *answer) {
    return request->take == NULL ? SPISOR_OK : request->take(answer, request->taken);
}

/** Deploys the installed version, the install's last write; 0 with a refusal, or without one out of memory. */
static int deploy(const install_request *request, const release_home *home, const cJSON *installed,
                  cJSON **refusal) {
    const runtime_install_by_id_request *install = request->install;
    runtime_cache_deploy_request deployment = {text_of(installed, "directory"), install->plugin_directory, install->id,
                                               home->name, NULL};
    return deployment.directory != NULL && runtime_cache_deploy(&deployment, refusal);
}

/** One home serving the true tip with the release it offers: the index, the version chosen in it and that commit. */
typedef struct offered_release {
    release_home home;
    release_index index;
    const char *version;
    const char *commit;
} offered_release;

static cJSON *installed_answer(const install_request *request, const offered_release *offer,
                               const naula_resolution *resolution) {
    const release_home *home = &offer->home;
    char full_name[RUNTIME_PLACE_TEXT_SIZE];
    snprintf(full_name, sizeof full_name, "%s/%s", home->account, home->repository_name);
    cJSON *answer = cJSON_CreateObject();
    int built = answer != NULL && add_text(answer, "id", request->install->id) && add_text(answer, "name", home->name) &&
                add_text(answer, "fullName", full_name) && add_homes(answer, resolution) &&
                add_verdicts(answer, resolution) && add_text(answer, "releaseHome", home->place) &&
                add_text(answer, "trueTip", resolution->true_tip) &&
                add_text(answer, "version", offer->version) && add_text(answer, "commit", offer->commit) &&
                add_text(answer, "sha256", offer->index.sha256) &&
                (!request->sole_offer || cJSON_AddTrueToObject(answer, "soleOffer") != NULL) &&
                (!request->unwitnessed || cJSON_AddTrueToObject(answer, "unwitnessed") != NULL) &&
                (!request->first_contact || cJSON_AddTrueToObject(answer, "firstContact") != NULL) &&
                (request->cache_problem[0] == '\0' || add_text(answer, "cacheProblem", request->cache_problem));
    if (!built) {
        cJSON_Delete(answer);
        answer = NULL;
    }
    return answer;
}

/**
 * Installs the offered version into the cache, takes the answer and only then deploys, so no allocation can fail after
 * the deploy has written the plugin; NULL with a refusal, or without one out of memory.
 */
static cJSON *install_release(const install_request *request, const offered_release *offer,
                              const naula_resolution *resolution, cJSON **refusal) {
    const runtime_install_by_id_request *install = request->install;
    cJSON *installed = runtime_cache_install_version(install->cache, install->id, offer->index.item, offer->version,
                                                     runtime_platform_key(), refusal);
    cJSON *answer = installed == NULL ? NULL : installed_answer(request, offer, resolution);
    if (answer != NULL &&
        (take_answer(request, answer) != SPISOR_OK || !deploy(request, &offer->home, installed, refusal))) {
        cJSON_Delete(answer);
        answer = NULL;
    }
    cJSON_Delete(installed);
    return answer;
}

/** Every release index the homes serving the true tip offer, and why the first home that offered none did not. */
typedef struct offered_releases {
    offered_release *offers;
    size_t count;
    naula_refusal first_refused;
    int any_home;
} offered_releases;

static void release_offers(offered_releases *offered) {
    for (size_t index = 0; index < offered->count; index++) {
        cJSON_Delete(offered->offers[index].index.catalog);
    }
    spisor_memory_release(offered->offers);
}

/** Whether text is a whole commit: 40 or 64 lowercase hex digits. */
static int is_whole_commit(const char *text) {
    size_t length = text == NULL ? 0 : strspn(text, "0123456789abcdef");
    return text != NULL && text[length] == '\0' && (length == 40 || length == 64);
}

/** Whether `ref` holds `commit` on the home, asked through its provider: OK with `held`, or naula's refusal. */
static naula_status holds(const release_home *home, const char *ref, const char *commit, int *held,
                          naula_refusal *refused) {
    naula_providers *providers = NULL;
    *held = 0;
    naula_status status = runtime_identity_providers(&providers);
    const naula_provider *provider =
        status == NAULA_OK ? naula_providers_find(providers, home->provider, refused) : NULL;
    if (status != NAULA_OK || provider == NULL) {
        return status != NAULA_OK ? status : NAULA_REFUSED;
    }
    return provider->contains(provider->context, home->host, home->number, ref, commit, NULL, held, refused);
}

/**
 * Reads the release index of every home serving the true tip, in naula's order of the admitted homes. A home whose
 * provider offers no index is passed over, `first_refused` keeping why the first one offered none; an index that is
 * read but is no plugin's catalog refuses the install. 1 when every index read is one; 0 with a refusal, or without one
 * out of memory.
 */
static int read_offered_releases(const install_request *request, const naula_resolution *resolution,
                                 offered_releases *offered, cJSON **refusal) {
    offered->offers = spisor_memory_allocate((resolution->home_count == 0 ? 1 : resolution->home_count) *
                                             sizeof *offered->offers);
    if (offered->offers == NULL) {
        return 0;
    }
    for (size_t index = 0; index < resolution->home_count; index++) {
        offered_release *offer = &offered->offers[offered->count];
        memset(offer, 0, sizeof *offer);
        if (!release_home_at(resolution, index, &offer->home)) {
            continue;
        }
        naula_refusal refused = empty_refusal();
        naula_release_index read;
        memset(&read, 0, sizeof read);
        read.size = sizeof read;
        naula_status status = read_index_asset(&offer->home, &read, &refused);
        if (status == NAULA_OUT_OF_MEMORY) {
            naula_release_index_release(&read);
            return 0;
        }
        if (status != NAULA_OK) {
            offered->first_refused = offered->any_home ? offered->first_refused : refused;
            offered->any_home = 1;
            naula_release_index_release(&read);
            continue;
        }
        int taken = take_release_index(request, &read, &offer->index, refusal);
        naula_release_index_release(&read);
        offered->count++;
        if (!taken) {
            return 0;
        }
    }
    return 1;
}

/** The version to install: the one asked for, else the highest `latest` the indexes state; NULL with a refusal. */
static const char *version_to_install(const install_request *request, const offered_releases *offered,
                                      cJSON **refusal) {
    if (request->install->version != NULL) {
        return request->install->version;
    }
    const char *highest = NULL;
    for (size_t index = 0; index < offered->count; index++) {
        const char *latest = text_of(offered->offers[index].index.item, "latest");
        if (latest != NULL && (highest == NULL || runtime_catalog_compare_versions(latest, highest) > 0)) {
            highest = latest;
        }
    }
    if (highest == NULL) {
        refuse(refusal, "ask the owner to name a latest version in the release index",
               "no release index of %s names a latest version", request->install->id);
    }
    return highest;
}

static const cJSON *version_entry(const offered_release *offer, const char *version) {
    return cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(offer->index.item, "versions"), version);
}

/** Whether two versions list the same files with the same digests and sizes, wherever each is offered. */
static int files_agree(const cJSON *left, const cJSON *right) {
    const cJSON *left_files = cJSON_GetObjectItemCaseSensitive(left, "files");
    const cJSON *right_files = cJSON_GetObjectItemCaseSensitive(right, "files");
    if (cJSON_GetArraySize(left_files) != cJSON_GetArraySize(right_files)) {
        return 0;
    }
    const cJSON *file;
    cJSON_ArrayForEach(file, left_files) {
        const cJSON *other = cJSON_GetObjectItemCaseSensitive(right_files, file->string);
        const cJSON *sizes[2] = {cJSON_GetObjectItemCaseSensitive(file, "size"),
                                 cJSON_GetObjectItemCaseSensitive(other, "size")};
        const char *digest = text_of(file, "sha256");
        const char *other_digest = text_of(other, "sha256");
        if (other == NULL || digest == NULL || other_digest == NULL || strcmp(digest, other_digest) != 0 ||
            !cJSON_Compare(sizes[0], sizes[1], 1)) {
            return 0;
        }
    }
    return 1;
}

static void refuse_disagreeing(const install_request *request, const offered_release *left,
                               const offered_release *right, const char *why, cJSON **refusal) {
    refuse(refusal, "ask the repo's maintainers to publish one release on every home",
           "the releases %s and %s offer for %s %s %s (releases-disagree)", left->home.place, right->home.place,
           request->install->id, left->version, why);
}

/**
 * The offer to install: the first, in naula's order, whose index offers `version`. Every home offering it must state
 * one whole commit for it and list the same files; a home not offering it takes no part, so a lagging mirror neither
 * downgrades nor blocks a version. `sole_offer` is set when two or more homes publish an index and only one offers
 * the version. NULL with a refusal.
 */
static const offered_release *agreed_offer(install_request *request, offered_releases *offered, const char *version,
                                            cJSON **refusal) {
    const offered_release *chosen = NULL;
    size_t offerers = 0;
    for (size_t index = 0; index < offered->count; index++) {
        offered_release *offer = &offered->offers[index];
        if (version_entry(offer, version) == NULL) {
            continue;
        }
        offer->version = version;
        offer->commit = commit_of(offer->index.item, version);
        if (!is_whole_commit(offer->commit)) {
            refuse(refusal, "publish the release index with the whole commit each version was built from",
                   "the release index %s offers for %s %s states no whole commit, so it cannot be bound to the repo's "
                   "history", offer->home.place, request->install->id, version);
            return NULL;
        }
        if (chosen != NULL && strcmp(chosen->commit, offer->commit) != 0) {
            refuse_disagreeing(request, chosen, offer, "state different commits", refusal);
            return NULL;
        }
        if (chosen != NULL && !files_agree(version_entry(chosen, version), version_entry(offer, version))) {
            refuse_disagreeing(request, chosen, offer, "list different files", refusal);
            return NULL;
        }
        chosen = chosen == NULL ? offer : chosen;
        offerers++;
    }
    request->sole_offer = offered->count >= 2 && offerers == 1;
    if (chosen == NULL) {
        refuse(refusal, "install a version a home serving the true tip offers",
               "no home serving the true tip of %s offers version %s", request->install->id, version);
    }
    return chosen;
}

/**
 * Whether every home serving the true tip says the true tip holds the offer's commit. Only another home witnesses it,
 * since no home vouches for its own release (naula's custody, spec 5.3); the offering home is asked as well, which
 * catches an honest mistake such as an unmerged branch's build. With no other such home the install goes ahead and
 * `unwitnessed` is set. 1 when no home disagrees; 0 with a refusal naming the one that did, or without one out of
 * memory.
 */
static int is_witnessed(install_request *request, const naula_resolution *resolution, const offered_release *offer,
                        cJSON **refusal) {
    size_t witnesses = 0;
    for (size_t index = 0; index < resolution->home_count; index++) {
        release_home witness;
        if (!release_home_at(resolution, index, &witness)) {
            continue;
        }
        naula_refusal refused = empty_refusal();
        int held = 0;
        naula_status status = holds(&witness, resolution->true_tip, offer->commit, &held, &refused);
        if (status != NAULA_OK) {
            if (status != NAULA_OUT_OF_MEMORY) {
                refuse_naula(&refused, refusal);
            }
            return 0;
        }
        if (!held) {
            refuse(refusal, "publish releases only of commits on the repo's history",
                   "%s, which serves the true tip %s, does not hold commit %s, which the release %s offers for %s %s "
                   "states", witness.place, resolution->true_tip, offer->commit, offer->home.place,
                   request->install->id, offer->version);
            return 0;
        }
        witnesses += strcmp(witness.place, offer->home.place) != 0;
    }
    request->unwitnessed = witnesses == 0;
    return 1;
}

static cJSON *install_from_homes(install_request *request, const naula_resolution *resolution,
                                 cJSON **refusal) {
    if (resolution->state == NAULA_CURRENT && resolution->file.name == NULL) {
        refuse(refusal, "publish a repo.json that states the repo's name",
               "the repo.json at %s's true tip %s states no name", request->install->id, resolution->true_tip);
        return NULL;
    }
    offered_releases offered;
    memset(&offered, 0, sizeof offered);
    cJSON *answer = NULL;
    int read = read_offered_releases(request, resolution, &offered, refusal);
    if (read && offered.count > 0) {
        const char *version = version_to_install(request, &offered, refusal);
        const offered_release *chosen = version == NULL ? NULL : agreed_offer(request, &offered, version, refusal);
        answer = chosen != NULL && is_witnessed(request, resolution, chosen, refusal)
                     ? install_release(request, chosen, resolution, refusal)
                     : NULL;
    } else if (read && offered.any_home) {
        refuse_naula(&offered.first_refused, refusal);
    } else if (read) {
        refuse(refusal, "try again once a home serving its true tip can be heard",
               "no home of %s serving its true tip could be heard now, so no release can be read",
               request->install->id);
    }
    release_offers(&offered);
    return answer;
}

static cJSON *install_resolved(install_request *request, char *repo_id, cJSON **refusal) {
    const runtime_install_by_id_request *install = request->install;
    runtime_identity_request resolving = {repo_id, install->at, install->at_count, install->cache, NULL, NULL,
                                          install->accept_rewrite, install->accept_number};
    naula_resolution resolution;
    memset(&resolution, 0, sizeof resolution);
    resolution.size = sizeof resolution;
    runtime_identity_acceptance acceptance;
    naula_refusal refused = empty_refusal();
    naula_status status = runtime_identity_resolve(&resolving, &resolution, &acceptance, &request->first_contact,
                                                   &refused);
    cJSON *answer = NULL;
    if (request->cache_problem[0] == '\0' && resolution.cache_problem[0] != '\0') {
        snprintf(request->cache_problem, sizeof request->cache_problem, "%s", resolution.cache_problem);
    }
    if (runtime_identity_needs_the_user(status, &refused, &acceptance)) {
        answer = acceptance_answer(request, &acceptance);
    } else if (status == NAULA_OK) {
        answer = install_from_homes(request, &resolution, refusal);
    } else if (status != NAULA_OUT_OF_MEMORY) {
        refuse_naula(&refused, refusal);
    }
    naula_resolution_release(&resolution);
    return answer;
}

cJSON *runtime_install_by_id(const runtime_install_by_id_request *install, runtime_install_by_id_taker take,
                             void *taken, cJSON **refusal) {
    install_request request;
    memset(&request, 0, sizeof request);
    request.install = install;
    request.take = take;
    request.taken = taken;
    *refusal = NULL;
    if (!check_texts(install, refusal) || !check_id(install->id, refusal)) {
        return NULL;
    }
    spisor_status made = spisor_make_directories(install->cache);
    if (made == SPISOR_OUT_OF_MEMORY) {
        return NULL;
    }
    if (made != SPISOR_OK) {
        snprintf(request.cache_problem, sizeof request.cache_problem,
                 "the cache place %s could not be made, so naula keeps no true tip of this install", install->cache);
    }
    char *repo_id = runtime_identity_repo_of(install->id);
    cJSON *answer = repo_id == NULL ? NULL : install_resolved(&request, repo_id, refusal);
    spisor_memory_release(repo_id);
    return answer;
}
