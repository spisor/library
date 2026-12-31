#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cache.h"
#include "spisor/allocation.h"
#include "cache_call.h"
#include "catalog_call.h"
#include "catalog_url.h"
#include "check.h"
#include "fake_forge.h"
#include "install_call.h"
#include "paths.h"
#include "proxy_environment.h"
#include "service_scratch.h"
#include "sha256_file.h"
#include "hooks.h"

#define PLUGIN_MANIFEST "{\"importName\":\"greeter\",\"language\":\"typescript\",\"version\":\"1.0.0\",\"entry\":\"dist/index.js\"}"
#define PLUGIN_ENTRY "export default {};"
#define FOLDER "git+" FAKE_ROOT
#define OTHER_ROOT "1000000000000000000000000000000000000001"
#define THIRD_ROOT "2000000000000000000000000000000000000002"

static char scratch[1024];
static char *index_good;
static char *index_tampered;
static char *index_good_url;
static char *index_tampered_url;

static char *in_scratch(const char *relative) {
    return joined_path(scratch, relative);
}

static void write_in_scratch(const char *relative, const char *text) {
    char *path = in_scratch(relative);
    char *parent = joined_path(path, "..");
    CHECK(spisor_make_directories(parent) == SPISOR_OK);
    CHECK(spisor_replace_file(path, (const uint8_t *)text, strlen(text)) == SPISOR_OK);
    spisor_memory_release(parent);
    spisor_memory_release(path);
}

static void sha256_of(const char *text, char hex[DOWNLOAD_SHA256_HEX_SIZE]) {
    download_sha256 hash;
    download_sha256_start(&hash);
    download_sha256_add(&hash, (const uint8_t *)text, strlen(text));
    download_sha256_hex(&hash, hex);
}

/** The digest of `index` as a home serving `tip` offers it, the fake's mark standing for that commit. */
static void offered_digest(const char *index, const char *tip, char hex[DOWNLOAD_SHA256_HEX_SIZE]) {
    const char *mark = strstr(index, FAKE_TIP_MARK);
    download_sha256 hash;
    download_sha256_start(&hash);
    download_sha256_add(&hash, (const uint8_t *)index, mark == NULL ? strlen(index) : (size_t)(mark - index));
    if (mark != NULL) {
        download_sha256_add(&hash, (const uint8_t *)tip, strlen(tip));
        download_sha256_add(&hash, (const uint8_t *)mark + strlen(FAKE_TIP_MARK), strlen(mark + strlen(FAKE_TIP_MARK)));
    }
    download_sha256_hex(&hash, hex);
}

static void add_file_reference(cJSON *files, const char *key, const char *url_prefix, const char *file_name,
                               const char *text) {
    char digest[DOWNLOAD_SHA256_HEX_SIZE];
    sha256_of(text, digest);
    char url[1600];
    snprintf(url, sizeof url, "%s%s%s", url_prefix == NULL ? "" : url_prefix, url_prefix == NULL ? "" : "/", file_name);
    cJSON *reference = cJSON_AddObjectToObject(files, key);
    cJSON_AddStringToObject(reference, "url", url);
    cJSON_AddStringToObject(reference, "sha256", digest);
    cJSON_AddNumberToObject(reference, "size", (double)strlen(text));
}

/** The catalog item a release publishes; its file urls are file_name beside the index when url_prefix is NULL. */
static cJSON *release_item_of(const char *url_prefix, const char *entry_digest_text, const char *commit,
                              const char *version_name) {
    cJSON *item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "kind", "plugin");
    cJSON_AddStringToObject(item, "language", "typescript");
    cJSON_AddStringToObject(item, "latest", version_name);
    cJSON *version = cJSON_AddObjectToObject(cJSON_AddObjectToObject(item, "versions"), version_name);
    cJSON_AddStringToObject(version, "commit", commit);
    cJSON *files = cJSON_AddObjectToObject(version, "files");
    add_file_reference(files, "plugin.json", url_prefix, "plugin.json", PLUGIN_MANIFEST);
    add_file_reference(files, "dist/index.js", url_prefix, "index.js", entry_digest_text);
    return item;
}

static cJSON *release_item(const char *url_prefix, const char *entry_digest_text, const char *commit) {
    return release_item_of(url_prefix, entry_digest_text, commit, "1.0.0");
}

static void write_release_of(const char *directory, const char *entry_digest_text, const char *commit,
                             const char *version) {
    char relative[128];
    snprintf(relative, sizeof relative, "%s/plugin.json", directory);
    write_in_scratch(relative, PLUGIN_MANIFEST);
    snprintf(relative, sizeof relative, "%s/index.js", directory);
    write_in_scratch(relative, PLUGIN_ENTRY);
    cJSON *item = release_item_of(NULL, entry_digest_text, commit, version);
    char *index = cJSON_PrintUnformatted(item);
    snprintf(relative, sizeof relative, "%s/weivel-index.json", directory);
    write_in_scratch(relative, index);
    cJSON_free(index);
    cJSON_Delete(item);
}

static void write_release(const char *directory, const char *entry_digest_text, const char *commit) {
    write_release_of(directory, entry_digest_text, commit, "1.0.0");
}

static char *read_scratch(const char *relative);

/** The file: url the release index in directory is offered at, freed. */
static char *index_url_of(const char *directory) {
    char *index_path = in_scratch(directory);
    char *index_file = joined_path(index_path, "weivel-index.json");
    char *url = NULL;
    runtime_catalog_file_url_of_path(RUNTIME_HOST_IS_WINDOWS, index_file, &url);
    CHECK(url != NULL);
    spisor_memory_release(index_file);
    spisor_memory_release(index_path);
    return url;
}

static void prepare_releases(void) {
    scratch_in(scratch, sizeof scratch, "install-by-id", "world");
    write_release("release", PLUGIN_ENTRY, FAKE_TIP_MARK);
    write_release("release-tampered", "export default 1;;", FAKE_TIP_MARK);
    index_good = read_scratch("release/weivel-index.json");
    index_tampered = read_scratch("release-tampered/weivel-index.json");
    index_good_url = index_url_of("release");
    index_tampered_url = index_url_of("release-tampered");
}

/** Adds a repo whose latest release offers the good index. */
static fake_repo *add_released(uint64_t number, const char *account, const char *file) {
    fake_repo *repo = fake_forge_add(number, account, "greeter", file);
    repo->index = index_good;
    repo->index_url = index_good_url;
    return repo;
}

/** What one install is asked: under the label's own cache and plugin folder, from the places of at. */
typedef struct install_order {
    const char *label;
    const char *id;
    const char *const *at;
    const char *extra_json;
} install_order;

static catalog_answer install_as(const install_order *order) {
    char relative[256];
    snprintf(relative, sizeof relative, "%s/cache", order->label);
    char *cache = in_scratch(relative);
    snprintf(relative, sizeof relative, "%s/plugins", order->label);
    char *plugins = in_scratch(relative);
    cJSON *argument = order->extra_json == NULL ? cJSON_CreateObject() : parsed(order->extra_json);
    cJSON_AddStringToObject(argument, "id", order->id);
    cJSON *at = cJSON_AddArrayToObject(argument, "at");
    for (size_t index = 0; order->at != NULL && order->at[index] != NULL; index++) {
        cJSON_AddItemToArray(at, cJSON_CreateString(order->at[index]));
    }
    cJSON_AddStringToObject(argument, "cache", cache);
    cJSON_AddStringToObject(argument, "pluginDir", plugins);
    spisor_memory_release(plugins);
    spisor_memory_release(cache);
    return install_call(INSTALL_BY_ID, argument);
}

static catalog_answer install_with(const char *label, const char *id, const char *place, const char *extra_json) {
    const char *at[] = {place, NULL};
    install_order order = {label, id, at, extra_json};
    return install_as(&order);
}

static int succeeded(const catalog_answer answer, const char *label) {
    int matched = answer.status == SPISOR_OK && !cJSON_HasObjectItem(answer.tree, "needsRewriteAcceptance") &&
                  !cJSON_HasObjectItem(answer.tree, "needsNumberAcceptance");
    if (!matched) {
        const char *message = text_at(answer.tree, "message");
        fprintf(stderr, "%s: expected an install, got status %d and \"%s\"\n", label, (int)answer.status,
                message == NULL ? "(none)" : message);
        check_failures++;
    }
    return matched;
}

static int exists_in_scratch(const char *relative) {
    char *path = in_scratch(relative);
    int exists = spisor_probe_file(path) == SPISOR_FILE_PRESENT;
    spisor_memory_release(path);
    return exists;
}

static char *read_scratch(const char *relative) {
    char *path = in_scratch(relative);
    size_t length = 0;
    char *text = (char *)spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    spisor_memory_release(path);
    return text;
}

static int homes_are(const catalog_answer answer, const char *expected) {
    const cJSON *homes = cJSON_GetObjectItemCaseSensitive(answer.tree, "homes");
    char *printed = cJSON_IsArray(homes) ? cJSON_PrintUnformatted(homes) : NULL;
    int matched = printed != NULL && strcmp(printed, expected) == 0;
    if (!matched) {
        fprintf(stderr, "expected homes %s, got %s\n", expected, printed == NULL ? "(none)" : printed);
        check_failures++;
    }
    cJSON_free(printed);
    return matched;
}

/** The code of naula's verdict on `home` in an install answer, NULL when it carries none. */
static const char *verdict_code(const catalog_answer answer, const char *home) {
    const cJSON *verdict;
    cJSON_ArrayForEach(verdict, cJSON_GetObjectItemCaseSensitive(answer.tree, "verdicts")) {
        const char *place = text_at(verdict, "home");
        if (place != NULL && strcmp(place, home) == 0) {
            return text_at(verdict, "code");
        }
    }
    return NULL;
}

static int is_flagged(const catalog_answer answer, const char *member) {
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(answer.tree, member));
}

static void installs_from_a_home_serving_the_true_tip(void) {
    fake_forge_reset();
    const char *file = fake_forge_file("greeter", FAKE_HOME("alpha") "," FAKE_HOME("bee"));
    add_released(5, "alpha", file);
    fake_repo *bee = add_released(6, "bee", file);
    catalog_answer answer = install_with("confirmed", FAKE_ID, "forge:6", NULL);
    if (succeeded(answer, "from a home at the true tip")) {
        check_text(text_at(answer.tree, "id"), FAKE_ID, "id");
        check_text(text_at(answer.tree, "name"), "greeter", "name");
        check_text(text_at(answer.tree, "fullName"), "bee/greeter", "the release home's owner and name");
        check_text(text_at(answer.tree, "releaseHome"), "forge:6", "the release home");
        check_text(text_at(answer.tree, "trueTip"), fake_forge_tip(bee), "the true tip");
        CHECK(homes_are(answer, "[\"forge:6\",\"forge:5\"]"));
        check_text(verdict_code(answer, "forge:6"), "admitted", "the verdict on bee");
        check_text(verdict_code(answer, "forge:5"), "admitted", "the verdict on alpha");
        check_text(text_at(answer.tree, "version"), "1.0.0", "version");
        check_text(text_at(answer.tree, "commit"), fake_forge_tip(bee), "the commit the release is bound to");
        char index_digest[DOWNLOAD_SHA256_HEX_SIZE];
        offered_digest(index_good, fake_forge_tip(bee), index_digest);
        check_text(text_at(answer.tree, "sha256"), index_digest, "digest of the index");
    }
    CHECK(exists_in_scratch("confirmed/cache/bundles/" FOLDER "/1.0.0/plugin.json"));
    CHECK(exists_in_scratch("confirmed/cache/bundles/" FOLDER "/1.0.0/dist/index.js"));
    CHECK(exists_in_scratch("confirmed/plugins/greeter.json"));
    CHECK(exists_in_scratch("confirmed/plugins/greeter.js"));
    char *identity = read_scratch("confirmed/plugins/greeter_identity.json");
    CHECK(identity != NULL && strstr(identity, FAKE_ID) != NULL);
    spisor_memory_release(identity);
    cJSON_Delete(answer.tree);
}

/** The repo's file names other repos in every shape a place has: by number, by domain and by its address alone. */
static void installs_a_repo_whose_file_gives_every_place_its_address(void) {
    static const char file[] =
        "{\"format\":4,\"name\":\"greeter\",\"homes\":[" FAKE_HOME("alpha") "],\"implements\":[{\"id\":\"git:" OTHER_ROOT
        "\",\"at\":[{\"url\":\"https://forge.example/acme/rules.git\",\"number\":\"forge:7\"}],"
        "\"standards\":[{\"name\":\"naming\",\"version\":1}]}],\"dependencies\":[{\"id\":\"git:" THIRD_ROOT
        "\",\"at\":[{\"url\":\"https://forge.example/acme/base.git\",\"number\":\"forge:8\"},"
        "{\"url\":\"https://base.example/base.git\",\"domain\":\"base.example\"},"
        "{\"url\":\"ssh://git@mirror.example/base.git\"}],\"commit\":\"" OTHER_ROOT "\",\"path\":\"siblings/base\"}]}";
    fake_forge_reset();
    fake_repo *alpha = add_released(5, "alpha", file);
    catalog_answer answer = install_with("addresses", FAKE_ID, "forge:5", NULL);
    if (succeeded(answer, "a repo file whose places have addresses")) {
        check_text(text_at(answer.tree, "name"), "greeter", "the name the file states");
        check_text(text_at(answer.tree, "trueTip"), fake_forge_tip(alpha), "the true tip");
    }
    CHECK(exists_in_scratch("addresses/plugins/greeter.json"));
    cJSON_Delete(answer.tree);
}

static void a_folder_id_installs_at_its_folder(void) {
    fake_forge_reset();
    add_released(5, "alpha", fake_forge_file("greeter", FAKE_HOME("alpha")));
    catalog_answer answer = install_with("folder", FAKE_ID "/kernel", "forge:5", NULL);
    CHECK(succeeded(answer, "a folder id"));
    check_text(text_at(answer.tree, "id"), FAKE_ID "/kernel", "id");
    CHECK(exists_in_scratch("folder/cache/bundles/" FOLDER "=kernel/1.0.0/plugin.json"));
    char *identity = read_scratch("folder/plugins/greeter_identity.json");
    CHECK(identity != NULL && strstr(identity, FAKE_ID "/kernel") != NULL);
    spisor_memory_release(identity);
    cJSON_Delete(answer.tree);
}

static void an_id_key_lands_in_its_folder_on_windows_paths(void) {
    char *cache = in_scratch("folder-key/cache");
    char *directory_url = NULL;
    runtime_catalog_file_url_of_path(RUNTIME_HOST_IS_WINDOWS, scratch, &directory_url);
    char url_prefix[1600];
    snprintf(url_prefix, sizeof url_prefix, "%s/release", directory_url);
    cJSON *item = release_item(url_prefix, PLUGIN_ENTRY, FAKE_ROOT);
    cJSON *argument = cJSON_CreateObject();
    cJSON_AddStringToObject(argument, "cache", cache);
    cJSON_AddStringToObject(argument, "id", FAKE_ID "/kernel");
    cJSON_AddItemToObject(argument, "item", item);
    cJSON_AddStringToObject(argument, "version", "1.0.0");
    catalog_answer answer = cache_call(CACHE_INSTALL, argument);
    CHECK(answer.status == SPISOR_OK);
    const char *directory = text_at(answer.tree, "directory");
    CHECK(directory != NULL && strncmp(directory, cache, strlen(cache)) == 0);
    CHECK(directory != NULL && strchr(directory + strlen(cache), ':') == NULL);
    CHECK(directory != NULL && strstr(directory, FOLDER "=kernel") != NULL);
    cJSON_Delete(answer.tree);
    spisor_memory_release(directory_url);
    spisor_memory_release(cache);
}

static void a_copy_naula_refuses_is_the_install_refusal(void) {
    fake_forge_reset();
    add_released(30, "alpha", fake_forge_file("greeter", FAKE_HOME("alpha")));
    fake_repo *fork = add_released(31, "mallory", fake_forge_file("greeter", FAKE_HOME("mallory") "," FAKE_HOME("alpha")));
    fork->fork_parent = 30;
    catalog_answer answer = install_with("copy", FAKE_ID, "forge:31", NULL);
    CHECK(expect_cache_refusal_refused(answer, "copy-of", "a fork"));
    CHECK(!exists_in_scratch("copy/cache/bundles"));
    CHECK(!exists_in_scratch("copy/plugins"));
    cJSON_Delete(answer.tree);
}

static void a_tampered_file_is_refused_and_nothing_is_deployed(void) {
    fake_forge_reset();
    fake_repo *ten = fake_forge_add(10, "ten", "greeter", fake_forge_file("greeter", FAKE_HOME("ten")));
    ten->index = index_tampered;
    ten->index_url = index_tampered_url;
    catalog_answer answer = install_with("tampered", FAKE_ID, "forge:10", NULL);
    CHECK(expect_cache_refusal_refused(answer, "index.js", "a tampered file"));
    CHECK(!exists_in_scratch("tampered/cache/bundles/" FOLDER "/1.0.0/.stored.json"));
    CHECK(!exists_in_scratch("tampered/plugins"));
    cJSON_Delete(answer.tree);
}

static void a_release_without_an_index_is_refused_naming_it(void) {
    fake_forge_reset();
    fake_forge_add(8, "eight", "greeter", fake_forge_file("greeter", FAKE_HOME("eight")));
    catalog_answer answer = install_with("no-index", FAKE_ID, "forge:8", NULL);
    CHECK(expect_cache_refusal_refused(answer, "no_index_asset", "no index asset"));
    cJSON_Delete(answer.tree);
}

/** A home that cannot be heard leaves naula only its record, a STALE answer, and no release is read from one. */
static void a_stale_answer_installs_nothing(void) {
    fake_forge_reset();
    fake_repo *alpha = add_released(5, "alpha", fake_forge_file("greeter", FAKE_HOME("alpha")));
    catalog_answer first = install_with("stale", FAKE_ID, "forge:5", NULL);
    CHECK(succeeded(first, "while the home answers"));
    cJSON_Delete(first.tree);
    alpha->times_out = 1;
    catalog_answer stale = install_with("stale", FAKE_ID, "forge:5", NULL);
    CHECK(expect_cache_refusal_refused(stale, "serving its true tip could be heard", "a stale answer"));
    cJSON_Delete(stale.tree);
}

/**
 * alpha, the place of at, still serves the version bee extended, and offers a tampered release; bee serves the true
 * tip and offers a good one. Every home is equal, so the release comes from bee, never from a home behind the true tip.
 */
static void a_release_is_read_from_a_home_at_the_true_tip_never_a_stale_one(void) {
    fake_forge_reset();
    const char *file = fake_forge_file("greeter", FAKE_HOME("alpha") "," FAKE_HOME("bee"));
    const char *first = fake_forge_grow("first", NULL, file);
    const char *second = fake_forge_grow("second", first, file);
    fake_repo *alpha = fake_forge_add(5, "alpha", "greeter", NULL);
    alpha->tip = first;
    alpha->index = index_tampered;
    alpha->index_url = index_tampered_url;
    add_released(6, "bee", NULL)->tip = second;
    catalog_answer answer = install_with("true-tip", FAKE_ID, "forge:5", NULL);
    if (succeeded(answer, "from the home at the true tip")) {
        check_text(text_at(answer.tree, "releaseHome"), "forge:6", "the home at the true tip");
        check_text(text_at(answer.tree, "fullName"), "bee/greeter", "its owner and name");
        check_text(text_at(answer.tree, "trueTip"), second, "the true tip");
    }
    cJSON_Delete(answer.tree);
}

/** The host still calls the repo greeter-old while the true tip names it greeter: it deploys as greeter. */
static void a_pending_rename_deploys_under_the_name_the_true_tip_states(void) {
    fake_forge_reset();
    fake_repo *alpha = fake_forge_add(5, "alpha", "greeter-old", fake_forge_file("greeter", FAKE_HOME("alpha")));
    alpha->index = index_good;
    alpha->index_url = index_good_url;
    catalog_answer answer = install_with("rename", FAKE_ID, "forge:5", NULL);
    if (succeeded(answer, "a pending rename")) {
        check_text(text_at(answer.tree, "name"), "greeter", "the true tip's name");
        check_text(text_at(answer.tree, "fullName"), "alpha/greeter-old", "the host's own owner and name");
    }
    CHECK(exists_in_scratch("rename/plugins/greeter.json"));
    cJSON_Delete(answer.tree);
}

/** alpha served `before`, which the cache kept; then its history is force pushed to `after`, which lacks it. */
static void a_rewritten_history_installs_nothing_until_the_user_accepts_it(void) {
    fake_forge_reset();
    const char *file = fake_forge_file("greeter", FAKE_HOME("alpha"));
    const char *before = fake_forge_grow("before", NULL, file);
    const char *after = fake_forge_grow("after", NULL, file);
    fake_repo *alpha = add_released(12, "alpha", NULL);
    alpha->tip = before;
    catalog_answer first = install_with("rewritten", FAKE_ID, "forge:12", NULL);
    CHECK(succeeded(first, "before the rewrite"));
    cJSON_Delete(first.tree);
    alpha->tip = after;
    catalog_answer asked = install_with("rewritten", FAKE_ID, "forge:12", NULL);
    CHECK(asked.status == SPISOR_OK && is_flagged(asked, "needsRewriteAcceptance"));
    check_text(text_at(asked.tree, "recordedTip"), before, "recorded tip");
    check_text(text_at(asked.tree, "offeredTip"), after, "offered tip");
    CHECK(!cJSON_HasObjectItem(asked.tree, "version"));
    cJSON_Delete(asked.tree);
    char accepting[128];
    snprintf(accepting, sizeof accepting, "{\"acceptRewrite\":\"%s\"}", before);
    catalog_answer wrong = install_with("rewritten", FAKE_ID, "forge:12", accepting);
    CHECK(wrong.status == SPISOR_OK && is_flagged(wrong, "needsRewriteAcceptance"));
    cJSON_Delete(wrong.tree);
    snprintf(accepting, sizeof accepting, "{\"acceptRewrite\":\"%s\"}", after);
    catalog_answer accepted = install_with("rewritten", FAKE_ID, "forge:12", accepting);
    if (succeeded(accepted, "accepted rewrite")) {
        check_text(text_at(accepted.tree, "trueTip"), after, "installed at the accepted tip");
    }
    cJSON_Delete(accepted.tree);
    catalog_answer again = install_with("rewritten", FAKE_ID, "forge:12", NULL);
    CHECK(succeeded(again, "after acceptance"));
    cJSON_Delete(again.tree);
}

/**
 * One consumer admitted bee at 20; bee is deleted and re-registered at 21, and another consumer installed through
 * it. A third consumer whose at names both of their places reads both records, which disagree on bee's number.
 */
static void a_disputed_number_installs_nothing_until_the_user_accepts_it(void) {
    fake_forge_reset();
    const char *file = fake_forge_file("greeter", FAKE_HOME("alpha") "," FAKE_HOME("bee") "," FAKE_HOME("gamma"));
    add_released(10, "alpha", file);
    fake_repo *bee = add_released(20, "bee", file);
    add_released(30, "gamma", file);
    catalog_answer victim = install_with("number", FAKE_ID, "forge:10", NULL);
    CHECK(succeeded(victim, "the victim"));
    cJSON_Delete(victim.tree);
    bee->gone = 1;
    add_released(21, "bee", file);
    const char *first_contact[] = {"forge:21", "forge:30", NULL};
    install_order contact = {"number", FAKE_ID, first_contact, NULL};
    catalog_answer contacted = install_as(&contact);
    cJSON_Delete(contacted.tree);
    const char *both[] = {"forge:10", "forge:30", NULL};
    install_order asking = {"number", FAKE_ID, both, NULL};
    catalog_answer asked = install_as(&asking);
    CHECK(asked.status == SPISOR_OK && is_flagged(asked, "needsNumberAcceptance"));
    const cJSON *dispute = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(asked.tree, "disputes"), 0);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(asked.tree, "disputes")) == 1);
    check_text(text_at(dispute, "account"), "forge:bee", "disputed account");
    check_text(text_at(dispute, "recordedNumber"), "forge:20", "recorded number");
    check_text(text_at(dispute, "offeredNumber"), "forge:21", "offered number");
    check_text(text_at(dispute, "accept"), "forge:bee=21", "how to accept it");
    CHECK(!cJSON_HasObjectItem(asked.tree, "version"));
    cJSON_Delete(asked.tree);
    install_order other_account = {"number", FAKE_ID, both, "{\"acceptNumber\":\"forge:gamma=21\"}"};
    catalog_answer not_this_account = install_as(&other_account);
    CHECK(not_this_account.status == SPISOR_OK && is_flagged(not_this_account, "needsNumberAcceptance"));
    cJSON_Delete(not_this_account.tree);
    install_order accepting = {"number", FAKE_ID, both, "{\"acceptNumber\":\"forge:bee=21\"}"};
    catalog_answer accepted = install_as(&accepting);
    CHECK(succeeded(accepted, "accepted number"));
    cJSON_Delete(accepted.tree);
}

static void refuses_a_local_id_and_a_missing_argument(void) {
    catalog_answer answer = install_with("local", "local:greeter", "forge:5", NULL);
    CHECK(expect_cache_refusal_refused(answer, "no home to install from", "local id"));
    cJSON_Delete(answer.tree);
    answer = install_with("old-id", "forge:5", "forge:5", NULL);
    CHECK(expect_cache_refusal_malformed(answer, "id", "an id of the old grammar"));
    cJSON_Delete(answer.tree);
    cJSON *argument = cJSON_CreateObject();
    cJSON_AddStringToObject(argument, "id", FAKE_ID);
    answer = install_call(INSTALL_BY_ID, argument);
    CHECK(expect_cache_refusal_malformed(answer, "cache", "no cache"));
    cJSON_Delete(answer.tree);
}

/** A cache whose identities folder is a file keeps no confirmation; the install still happens and says so. */
static void a_cache_naula_cannot_keep_records_in_is_a_warning(void) {
    fake_forge_reset();
    add_released(5, "alpha", fake_forge_file("greeter", FAKE_HOME("alpha")));
    write_in_scratch("unkept/cache/identities", "not a folder");
    catalog_answer answer = install_with("unkept", FAKE_ID, "forge:5", NULL);
    CHECK(succeeded(answer, "with a cache that keeps no record"));
    CHECK(text_at(answer.tree, "cacheProblem") != NULL);
    cJSON_Delete(answer.tree);
}

#define OWNED_LIMIT 16

/** Texts a case wrote for its repos, freed when the case ends. */
static char *owned[OWNED_LIMIT];
static size_t owned_count;

static void forget_owned(void) {
    for (size_t index = 0; index < owned_count; index++) {
        spisor_memory_release(owned[index]);
    }
    owned_count = 0;
}

static const char *own(char *text) {
    CHECK(owned_count < OWNED_LIMIT);
    owned[owned_count++] = text;
    return text;
}

/** Gives the repo a release of `version` written under `directory`, stating `commit`, its entry `entry_text`. */
static fake_repo *offer_version(fake_repo *repo, const char *directory, const char *entry_text, const char *commit,
                                const char *version) {
    char relative[160];
    write_release_of(directory, entry_text, commit, version);
    snprintf(relative, sizeof relative, "%s/weivel-index.json", directory);
    repo->index = own(read_scratch(relative));
    repo->index_url = own(index_url_of(directory));
    return repo;
}

static fake_repo *offer_release(fake_repo *repo, const char *directory, const char *entry_text, const char *commit) {
    return offer_version(repo, directory, entry_text, commit, "1.0.0");
}

/**
 * 2.0.0 is released from the main line on alpha, and 1.4.1 from a maintenance line merged into it on bee, so neither
 * commit holds the other. The highest latest wins, and a pinned version installs the one offering it.
 */
static void a_maintenance_release_on_a_merged_line_beside_the_newest_installs_by_version(void) {
    fake_forge_reset();
    const char *file = fake_forge_file("greeter", FAKE_HOME("alpha") "," FAKE_HOME("bee"));
    const char *base = fake_forge_grow("base", NULL, file);
    const char *main_line = fake_forge_grow("two-oh", base, file);
    const char *maintenance = fake_forge_grow("one-four-one", base, file);
    const char *tip = fake_forge_merge("merged", main_line, maintenance, file);
    fake_repo *alpha = fake_forge_add(5, "alpha", "greeter", NULL);
    alpha->tip = tip;
    offer_version(alpha, "release-two", PLUGIN_ENTRY, main_line, "2.0.0");
    fake_repo *bee = fake_forge_add(6, "bee", "greeter", NULL);
    bee->tip = tip;
    offer_version(bee, "release-one-four", PLUGIN_ENTRY, maintenance, "1.4.1");
    catalog_answer newest = install_with("versions", FAKE_ID, "forge:6", NULL);
    if (succeeded(newest, "the highest latest")) {
        check_text(text_at(newest.tree, "version"), "2.0.0", "the highest latest");
        check_text(text_at(newest.tree, "releaseHome"), "forge:5", "the home offering it");
    }
    cJSON_Delete(newest.tree);
    catalog_answer pinned = install_with("versions", FAKE_ID, "forge:6", "{\"version\":\"1.4.1\"}");
    if (succeeded(pinned, "a pinned maintenance version")) {
        check_text(text_at(pinned.tree, "version"), "1.4.1", "the pinned version");
        check_text(text_at(pinned.tree, "commit"), maintenance, "its commit on the merged line");
    }
    cJSON_Delete(pinned.tree);
    forget_owned();
}

/** alpha, the place of at, lags at 1.0.0; bee offers 1.1.0. Pinned or not, alpha takes no part. */
static void a_lagging_mirror_lacking_the_version_is_ignored(void) {
    fake_forge_reset();
    const char *file = fake_forge_file("greeter", FAKE_HOME("alpha") "," FAKE_HOME("bee"));
    const char *first = fake_forge_grow("first", NULL, file);
    const char *second = fake_forge_grow("second", first, file);
    fake_repo *alpha = fake_forge_add(5, "alpha", "greeter", NULL);
    alpha->tip = second;
    offer_version(alpha, "release-lagging", PLUGIN_ENTRY, first, "1.0.0");
    fake_repo *bee = fake_forge_add(6, "bee", "greeter", NULL);
    bee->tip = second;
    offer_version(bee, "release-current", PLUGIN_ENTRY, second, "1.1.0");
    catalog_answer latest = install_with("lagging", FAKE_ID, "forge:5", NULL);
    if (succeeded(latest, "past a lagging mirror")) {
        check_text(text_at(latest.tree, "version"), "1.1.0", "the version the mirror lacks");
        check_text(text_at(latest.tree, "releaseHome"), "forge:6", "the home offering it");
    }
    cJSON_Delete(latest.tree);
    catalog_answer pinned = install_with("lagging", FAKE_ID, "forge:5", "{\"version\":\"1.1.0\"}");
    CHECK(succeeded(pinned, "a pinned version the mirror lacks"));
    cJSON_Delete(pinned.tree);
    catalog_answer missing = install_with("lagging", FAKE_ID, "forge:5", "{\"version\":\"9.9.9\"}");
    CHECK(expect_cache_refusal_refused(missing, "offers version 9.9.9", "a version no home offers"));
    cJSON_Delete(missing.tree);
    forget_owned();
}

/** alpha's index names its version by an abbreviated commit, which no history can be checked against. */
static void an_index_stating_no_whole_commit_is_refused(void) {
    fake_forge_reset();
    fake_repo *alpha = fake_forge_add(5, "alpha", "greeter", fake_forge_file("greeter", FAKE_HOME("alpha")));
    offer_release(alpha, "release-abbreviated", PLUGIN_ENTRY, "abc123");
    catalog_answer answer = install_with("abbreviated", FAKE_ID, "forge:5", NULL);
    CHECK(expect_cache_refusal_refused(answer, "states no whole commit", "an abbreviated commit"));
    CHECK(!exists_in_scratch("abbreviated/plugins"));
    cJSON_Delete(answer.tree);
    forget_owned();
}

/** alpha's index names a commit on a line its true tip does not hold, as a build from elsewhere would. */
static void a_lying_offerer_is_refused_when_another_serving_home_says_no(void) {
    fake_forge_reset();
    const char *file = fake_forge_file("greeter", FAKE_HOME("alpha") "," FAKE_HOME("bee"));
    const char *elsewhere = fake_forge_grow("elsewhere", NULL, file);
    fake_repo *alpha = fake_forge_add(5, "alpha", "greeter", file);
    alpha->contains_lies = 1;
    offer_release(alpha, "release-elsewhere", PLUGIN_ENTRY, elsewhere);
    fake_forge_add(6, "bee", "greeter", file);
    catalog_answer answer = install_with("elsewhere", FAKE_ID, "forge:5", NULL);
    CHECK(expect_cache_refusal_refused(answer, "forge:6, which serves the true tip", "a lying offerer"));
    CHECK(!exists_in_scratch("elsewhere/plugins"));
    cJSON_Delete(answer.tree);
    forget_owned();
}

/** alpha is the only home serving the true tip: no other home can witness its commit, so the answer says so. */
static void a_lone_serving_home_installs_unwitnessed(void) {
    fake_forge_reset();
    add_released(5, "alpha", fake_forge_file("greeter", FAKE_HOME("alpha")));
    catalog_answer answer = install_with("lone", FAKE_ID, "forge:5", NULL);
    if (succeeded(answer, "a lone serving home")) {
        CHECK(is_flagged(answer, "unwitnessed"));
    }
    cJSON_Delete(answer.tree);
}

/** alpha alone serves the true tip and publishes a build of a commit off it, as from an unmerged branch. */
static void a_lone_serving_home_is_asked_about_its_own_release(void) {
    fake_forge_reset();
    const char *file = fake_forge_file("greeter", FAKE_HOME("alpha"));
    const char *unmerged = fake_forge_grow("unmerged", NULL, file);
    fake_repo *alpha = fake_forge_add(5, "alpha", "greeter", file);
    offer_release(alpha, "release-unmerged", PLUGIN_ENTRY, unmerged);
    catalog_answer answer = install_with("lone-unmerged", FAKE_ID, "forge:5", NULL);
    CHECK(expect_cache_refusal_refused(answer, "forge:5, which serves the true tip", "an unmerged branch's build"));
    CHECK(!exists_in_scratch("lone-unmerged/plugins"));
    cJSON_Delete(answer.tree);
    forget_owned();
}

/**
 * alpha and bee both publish a release index, and only bee offers the highest latest. It is installed, and the answer
 * says only one home offers it, whether the version was asked for or not; offered by both, it says nothing.
 */
static void a_version_only_one_publishing_home_offers_is_flagged(void) {
    fake_forge_reset();
    const char *file = fake_forge_file("greeter", FAKE_HOME("alpha") "," FAKE_HOME("bee"));
    const char *tip = fake_forge_grow("tip", NULL, file);
    fake_repo *alpha = fake_forge_add(5, "alpha", "greeter", NULL);
    alpha->tip = tip;
    offer_version(alpha, "release-one", PLUGIN_ENTRY, tip, "1.0.0");
    fake_repo *bee = fake_forge_add(6, "bee", "greeter", NULL);
    bee->tip = tip;
    offer_version(bee, "release-ninety-nine", PLUGIN_ENTRY, tip, "99.0.0");
    catalog_answer highest = install_with("sole", FAKE_ID, "forge:5", NULL);
    if (succeeded(highest, "a version one home offers")) {
        check_text(text_at(highest.tree, "version"), "99.0.0", "the highest latest");
        check_text(text_at(highest.tree, "releaseHome"), "forge:6", "the one home offering it");
        CHECK(is_flagged(highest, "soleOffer"));
    }
    cJSON_Delete(highest.tree);
    catalog_answer pinned = install_with("sole", FAKE_ID, "forge:5", "{\"version\":\"99.0.0\"}");
    if (succeeded(pinned, "a pinned version one home offers")) {
        CHECK(is_flagged(pinned, "soleOffer"));
    }
    cJSON_Delete(pinned.tree);
    offer_version(alpha, "release-ninety-nine-too", PLUGIN_ENTRY, tip, "99.0.0");
    catalog_answer both = install_with("sole", FAKE_ID, "forge:5", NULL);
    if (succeeded(both, "a version both homes offer")) {
        CHECK(!cJSON_HasObjectItem(both.tree, "soleOffer"));
    }
    cJSON_Delete(both.tree);
    forget_owned();
}

/** alpha and bee both offer 1.0.0, each stating another commit of the true tip's line: neither is installed. */
static void offerers_of_one_version_stating_different_commits_are_refused(void) {
    fake_forge_reset();
    const char *file = fake_forge_file("greeter", FAKE_HOME("alpha") "," FAKE_HOME("bee"));
    const char *first = fake_forge_grow("first", NULL, file);
    const char *second = fake_forge_grow("second", first, file);
    fake_repo *alpha = fake_forge_add(5, "alpha", "greeter", NULL);
    alpha->tip = second;
    offer_release(alpha, "release-of-first", PLUGIN_ENTRY, first);
    fake_repo *bee = fake_forge_add(6, "bee", "greeter", NULL);
    bee->tip = second;
    offer_release(bee, "release-of-second", PLUGIN_ENTRY, second);
    catalog_answer answer = install_with("two-commits", FAKE_ID, "forge:5", NULL);
    CHECK(expect_cache_refusal_refused(answer, "state different commits (releases-disagree)", "two commits for 1.0.0"));
    CHECK(!exists_in_scratch("two-commits/plugins"));
    cJSON_Delete(answer.tree);
    forget_owned();
}

/** bee serves the true tip but cannot be heard on whether it holds alpha's commit: the install is refused. */
static void a_witness_that_cannot_answer_refuses_the_install(void) {
    fake_forge_reset();
    const char *file = fake_forge_file("greeter", FAKE_HOME("alpha") "," FAKE_HOME("bee"));
    const char *first = fake_forge_grow("first", NULL, file);
    const char *second = fake_forge_grow("second", first, file);
    fake_repo *alpha = fake_forge_add(5, "alpha", "greeter", NULL);
    alpha->tip = second;
    offer_release(alpha, "release-witnessed", PLUGIN_ENTRY, first);
    fake_repo *bee = fake_forge_add(6, "bee", "greeter", NULL);
    bee->tip = second;
    bee->contains_times_out_for = first;
    catalog_answer answer = install_with("unheard-witness", FAKE_ID, "forge:5", NULL);
    CHECK(expect_cache_refusal_refused(answer, "timed_out", "a witness that cannot answer"));
    CHECK(!exists_in_scratch("unheard-witness/plugins"));
    cJSON_Delete(answer.tree);
    forget_owned();
}

/** alpha and bee both serve the true tip, so bee witnesses alpha's commit. */
static void a_witnessed_release_says_nothing_of_witnesses(void) {
    fake_forge_reset();
    const char *file = fake_forge_file("greeter", FAKE_HOME("alpha") "," FAKE_HOME("bee"));
    add_released(5, "alpha", file);
    fake_forge_add(6, "bee", "greeter", file);
    catalog_answer answer = install_with("witnessed", FAKE_ID, "forge:5", NULL);
    if (succeeded(answer, "a witnessed release")) {
        CHECK(!cJSON_HasObjectItem(answer.tree, "unwitnessed"));
    }
    cJSON_Delete(answer.tree);
}

/** alpha and bee offer one commit's release with different files: neither is installed. */
static void two_releases_of_one_commit_with_different_files_are_refused(void) {
    fake_forge_reset();
    const char *file = fake_forge_file("greeter", FAKE_HOME("alpha") "," FAKE_HOME("bee"));
    const char *first = fake_forge_grow("first", NULL, file);
    fake_repo *alpha = fake_forge_add(5, "alpha", "greeter", NULL);
    alpha->tip = first;
    offer_release(alpha, "release-agreed", PLUGIN_ENTRY, first);
    fake_repo *bee = fake_forge_add(6, "bee", "greeter", NULL);
    bee->tip = first;
    offer_release(bee, "release-disagreeing", "export default 2;", first);
    catalog_answer answer = install_with("disagree", FAKE_ID, "forge:5", NULL);
    CHECK(expect_cache_refusal_refused(answer, "releases-disagree", "two releases of one commit"));
    CHECK(!exists_in_scratch("disagree/plugins"));
    cJSON_Delete(answer.tree);
    forget_owned();
}

/** gamma is admitted but serves a side line that does not hold the true tip: its release is never read. */
static void a_home_not_in_history_is_never_read_for_a_release(void) {
    fake_forge_reset();
    const char *file = fake_forge_file("greeter", FAKE_HOME("alpha") "," FAKE_HOME("bee") "," FAKE_HOME("gamma"));
    const char *first = fake_forge_grow("first", NULL, file);
    const char *second = fake_forge_grow("second", first, file);
    add_released(5, "alpha", NULL)->tip = second;
    add_released(6, "bee", NULL)->tip = second;
    fake_repo *gamma = add_released(7, "gamma", NULL);
    gamma->tip = fake_forge_grow("side", NULL, file);
    catalog_answer answer = install_with("side-line", FAKE_ID, "forge:5", NULL);
    CHECK(succeeded(answer, "beside a home off the line"));
    CHECK(gamma->release_reads == 0);
    cJSON_Delete(answer.tree);
}

/**
 * alpha, bee and gamma served `first`, which the cache kept; then alpha and bee were each extended while the other was
 * down, so they diverge at `first`, which gamma still serves. Only gamma's release is read.
 */
static void diverged_homes_are_never_read_for_a_release(void) {
    fake_forge_reset();
    const char *file = fake_forge_file("greeter", FAKE_HOME("alpha") "," FAKE_HOME("bee") "," FAKE_HOME("gamma"));
    const char *first = fake_forge_grow("first", NULL, file);
    fake_repo *alpha = add_released(5, "alpha", NULL);
    fake_repo *bee = add_released(6, "bee", NULL);
    fake_repo *gamma = add_released(7, "gamma", NULL);
    alpha->tip = bee->tip = gamma->tip = first;
    catalog_answer before = install_with("diverged", FAKE_ID, "forge:5", NULL);
    CHECK(succeeded(before, "before the homes diverge"));
    cJSON_Delete(before.tree);
    alpha->tip = fake_forge_grow("alpha-only", first, file);
    bee->tip = fake_forge_grow("bee-only", first, file);
    alpha->release_reads = bee->release_reads = 0;
    catalog_answer answer = install_with("diverged", FAKE_ID, "forge:5", NULL);
    if (succeeded(answer, "beside diverged homes")) {
        check_text(text_at(answer.tree, "releaseHome"), "forge:7", "the home at the merge base");
        check_text(text_at(answer.tree, "trueTip"), first, "the merge base");
        check_text(verdict_code(answer, "forge:5"), "homes-diverged", "alpha diverged");
        check_text(verdict_code(answer, "forge:6"), "homes-diverged", "bee diverged");
        check_text(verdict_code(answer, "forge:7"), "admitted", "gamma at the merge base");
    }
    CHECK(alpha->release_reads == 0 && bee->release_reads == 0);
    cJSON_Delete(answer.tree);
}

/** alpha, the first home serving the true tip, offers no release, so bee's is installed. */
static void a_home_offering_no_release_is_passed_over(void) {
    fake_forge_reset();
    const char *file = fake_forge_file("greeter", FAKE_HOME("alpha") "," FAKE_HOME("bee"));
    add_released(5, "alpha", file)->release_refused_with = "missing_release";
    add_released(6, "bee", file);
    catalog_answer answer = install_with("passed-over", FAKE_ID, "forge:5", NULL);
    if (succeeded(answer, "past a home with no release")) {
        check_text(text_at(answer.tree, "releaseHome"), "forge:6", "the home that offers one");
    }
    cJSON_Delete(answer.tree);
}

/** Neither home offers a release: the refusal is the first home's, in naula's order. */
static void with_no_release_anywhere_the_first_homes_refusal_is_reported(void) {
    fake_forge_reset();
    const char *file = fake_forge_file("greeter", FAKE_HOME("alpha") "," FAKE_HOME("bee"));
    add_released(5, "alpha", file)->release_refused_with = "missing_release";
    fake_forge_add(6, "bee", "greeter", file);
    catalog_answer answer = install_with("nowhere", FAKE_ID, "forge:5", NULL);
    CHECK(expect_cache_refusal_refused(answer, "missing_release", "no release on any home"));
    cJSON_Delete(answer.tree);
}

static int trust_started_at(const catalog_answer answer, const char *label, const char *expected) {
    const char *start = text_at(answer.tree, "trustStart");
    if (start == NULL || strcmp(start, expected) != 0) {
        fprintf(stderr, "%s: trust started at %s, expected %s\n", label, start == NULL ? "(none)" : start, expected);
        check_failures++;
        return 0;
    }
    return 1;
}

/**
 * The answer carries naula's own word for where its trust started: first contact with no record, the record after it,
 * and the lineage for places that share one with a recorded set.
 */
static void an_install_says_where_naulas_trust_started(void) {
    fake_forge_reset();
    const char *file = fake_forge_file("greeter", FAKE_HOME("alpha") "," FAKE_HOME("bee"));
    add_released(5, "alpha", file);
    add_released(6, "bee", file);
    catalog_answer first = install_with("trust-start", FAKE_ID, "forge:5", NULL);
    CHECK(succeeded(first, "the first install") && trust_started_at(first, "the first install", "first-contact"));
    cJSON_Delete(first.tree);
    catalog_answer again = install_with("trust-start", FAKE_ID, "forge:5", NULL);
    CHECK(succeeded(again, "the install after it") && trust_started_at(again, "the install after it", "record"));
    cJSON_Delete(again.tree);
    const char *both[] = {"forge:5", "forge:6", NULL};
    install_order grown = {"trust-start", FAKE_ID, both, NULL};
    catalog_answer lineage = install_as(&grown);
    CHECK(succeeded(lineage, "places grown from the record") &&
          trust_started_at(lineage, "places grown from the record", "lineage"));
    cJSON_Delete(lineage.tree);
}

static void run_against_the_forge(void) {
    a_cache_naula_cannot_keep_records_in_is_a_warning();
    installs_from_a_home_serving_the_true_tip();
    installs_a_repo_whose_file_gives_every_place_its_address();
    a_release_is_read_from_a_home_at_the_true_tip_never_a_stale_one();
    a_pending_rename_deploys_under_the_name_the_true_tip_states();
    a_folder_id_installs_at_its_folder();
    an_id_key_lands_in_its_folder_on_windows_paths();
    a_copy_naula_refuses_is_the_install_refusal();
    a_tampered_file_is_refused_and_nothing_is_deployed();
    a_release_without_an_index_is_refused_naming_it();
    an_index_stating_no_whole_commit_is_refused();
    a_lying_offerer_is_refused_when_another_serving_home_says_no();
    a_lone_serving_home_installs_unwitnessed();
    a_lone_serving_home_is_asked_about_its_own_release();
    a_version_only_one_publishing_home_offers_is_flagged();
    offerers_of_one_version_stating_different_commits_are_refused();
    a_witness_that_cannot_answer_refuses_the_install();
    a_witnessed_release_says_nothing_of_witnesses();
    a_maintenance_release_on_a_merged_line_beside_the_newest_installs_by_version();
    a_lagging_mirror_lacking_the_version_is_ignored();
    two_releases_of_one_commit_with_different_files_are_refused();
    an_install_says_where_naulas_trust_started();
    a_home_not_in_history_is_never_read_for_a_release();
    diverged_homes_are_never_read_for_a_release();
    a_home_offering_no_release_is_passed_over();
    with_no_release_anywhere_the_first_homes_refusal_is_reported();
    a_stale_answer_installs_nothing();
    a_rewritten_history_installs_nothing_until_the_user_accepts_it();
    a_disputed_number_installs_nothing_until_the_user_accepts_it();
    refuses_a_local_id_and_a_missing_argument();
}

int main(void) {
    clear_proxy_environment();
    download_allow_plain_http(1);
    fake_forge_install();
    prepare_releases();
    run_against_the_forge();
    spisor_memory_release(index_good);
    spisor_memory_release(index_tampered);
    spisor_memory_release(index_good_url);
    spisor_memory_release(index_tampered_url);
    return check_summary("install_by_id_test");
}
