#include <stdio.h>
#include <string.h>

#include "active_set.h"
#include "check.h"
#include "recorded_hints.h"
#include "scratch_directory.h"
#include "session_list.h"
#include "session_look.h"
#include "session_vendor.h"

/**
 * @file
 * A window whose session lacks a provider the user enabled says where its prompts go or why they are refused, and what
 * it says cannot do anything to the terminal but be read.
 */

#define PLACE RUNTIME_SCRATCH_PATH "/session-vendor"
#define STANDARD "{\"application\": {\"label\": \"Acme\", \"proxy\": {\"providerCapability\": \"acme.provider\"}}}"

static void write_plugin(const char *id, const char *capability) {
    char folder[1024];
    char path[1200];
    char manifest[256];
    snprintf(folder, sizeof folder, PLACE "/bundles/%s/1.0.0", id);
    CHECK(spisor_make_directories(folder) == SPISOR_OK);
    snprintf(path, sizeof path, "%s/.stored.json", folder);
    CHECK(spisor_replace_file(path, (const uint8_t *)"{\"files\":{}}", 12) == SPISOR_OK);
    snprintf(manifest, sizeof manifest, "{\"version\": \"1.0.0\", \"language\": \"c\", \"capabilities\": {\"provides\": [\"%s\"]}}",
             capability);
    snprintf(path, sizeof path, "%s/plugin.json", folder);
    CHECK(spisor_replace_file(path, (const uint8_t *)manifest, strlen(manifest)) == SPISOR_OK);
    int out_of_memory = 0;
    cJSON *set = recorded_set(PLACE);
    CHECK(runtime_put_active_bundle(set, PLACE, id, "1.0.0", &out_of_memory));
    write_recorded_set(PLACE, set);
    cJSON_Delete(set);
}

static void expect_told_with(const char *list_json, const char *enabled, const char *settings_json, int is_mapped,
                             const char *expected, const char *label) {
    runtime_launch_place place;
    loader_start loader;
    cJSON *refusal = NULL;
    memset(&place, 0, sizeof place);
    memset(&loader, 0, sizeof loader);
    place.cache = PLACE;
    place.state = PLACE;
    loader.standard = cJSON_Parse(STANDARD);
    loader.plugins = cJSON_Parse(enabled);
    cJSON *list = cJSON_Parse(list_json);
    cJSON *warnings = cJSON_CreateArray();
    launch_session session = {.place = &place, .loader_id = "acme-loader"};
    CHECK(runtime_write_session_list(PLACE, "acme-loader", list, &refusal));
    cJSON *settings = cJSON_Parse(settings_json);
    CHECK(host_warn_of_vendor(&session, &loader, settings, is_mapped, warnings));
    cJSON_Delete(settings);
    const char *told = cJSON_GetStringValue(cJSON_GetArrayItem(warnings, 0));
    check_text(told == NULL ? "nothing" : told, expected, label);
    cJSON_Delete(warnings);
    cJSON_Delete(list);
    cJSON_Delete(loader.plugins);
    cJSON_Delete(loader.standard);
}

static void expect_told(const char *list_json, const char *enabled, int is_mapped, const char *expected, const char *label) {
    expect_told_with(list_json, enabled, "{}", is_mapped, expected, label);
}

#define BARE "{\"planned\": {\"door\": {\"language\": \"c\", \"provides\": [\"acme.door\"]}}, \"missing\": {}}"
#define NEAR_PROVIDER "{\"planned\": {\"near\": {\"language\": \"c\", \"provides\": [\"acme.provider\"]}}, \"missing\": {}}"
#define GHOST "{\"planned\": {\"door\": {\"language\": \"c\", \"provides\": [\"acme.door\"]}}, \"missing\": {\"ghost\": true}}"
#define DOOR "\"door\": \"1.0.0\""
#define ON(id) "{\"plugins\": {\"door\": {\"enabled\": true}, \"" id "\": {\"enabled\": true}}}"
#define OFF(id) "{\"plugins\": {\"door\": {\"enabled\": true}, \"" id "\": {\"enabled\": false}}}"

static void a_window_says_where_its_prompts_go(void) {
    const char *both = "{\"door\": \"1.0.0\", \"near\": \"1.0.0\", \"far\": \"1.0.0\"}";
    const char *installed_since = "ghost was installed only after this session began, so a prompt no other provider answers is "
                                  "refused: close every window of acme-loader and start again";
    start_empty_directory(PLACE);
    write_plugin("door", "acme.door");
    write_plugin("near", "acme.provider");
    write_plugin("far", "acme.provider");
    expect_told(BARE, "{\"door\": \"1.0.0\"}", 0, "nothing", "no provider enabled");
    expect_told(BARE, both, 0,
                "what you send goes to Acme's own service and not to far, near, enabled only after this session began: to change "
                "that, close every window of acme-loader and start again",
                "two enabled since");
    expect_told(BARE, both, 1, "nothing", "a model is mapped, so nothing goes there");
    expect_told(NEAR_PROVIDER, both, 0, "nothing", "the session has a provider");
    expect_told_with(GHOST, "{" DOOR "}", ON("ghost"), 0,
                "ghost is enabled and not installed, so a prompt no other provider answers is refused: install it or disable "
                "it, then close every window of acme-loader and start again",
                "one that is not installed");
    expect_told_with(GHOST, "{" DOOR "}", OFF("ghost"), 0, "nothing", "one that was disabled and never installed");
    write_plugin("ghost", "acme.provider");
    expect_told_with(GHOST, "{" DOOR ", \"ghost\": \"1.0.0\"}", ON("ghost"), 0,
                     installed_since, "one that was installed since");
    expect_told_with(GHOST, "{" DOOR "}", OFF("ghost"), 0, installed_since, "one that was installed and disabled since");
    expect_told_with(GHOST, "{" DOOR ", \"far\": \"1.0.0\"}", OFF("ghost"), 0, installed_since,
                     "the same with another enabled since, whose prompts do not go to the application's own service");
    expect_told_with("{\"planned\": {\"door\": {\"language\": \"c\", \"provides\": []}}, \"missing\": {\"one\": true, \"two\": true}}",
                     "{" DOOR "}", "{\"plugins\": {\"one\": {\"enabled\": true}, \"two\": {\"enabled\": true}}}", 0,
                     "one, two are enabled and not installed, so a prompt no other provider answers is refused: install them or "
                     "disable them, then close every window of acme-loader and start again",
                     "two that are not installed");
}

static void expect_own_login_told(const char *slots, const char *expected, const char *label) {
    cJSON *standard = cJSON_Parse(STANDARD);
    cJSON *own_login = cJSON_Parse(slots);
    cJSON *warnings = cJSON_CreateArray();
    CHECK(host_warn_of_missing_login(standard, own_login, warnings));
    const char *told = cJSON_GetStringValue(cJSON_GetArrayItem(warnings, 0));
    check_text(told == NULL ? "nothing" : told, expected, label);
    cJSON_Delete(warnings);
    cJSON_Delete(own_login);
    cJSON_Delete(standard);
}

static void a_window_says_that_the_login_a_model_is_set_to_is_missing(void) {
    expect_own_login_told("{\"prime\": true}",
                          "prime is set to your own login, but Acme has none: sign in to Acme itself, then start it again", "one");
    expect_own_login_told("{\"prime\": true, \"default\": true}",
                          "prime, default are set to your own login, but Acme has none: sign in to Acme itself, then start it again",
                          "two");
    expect_own_login_told("{}", "nothing", "no model set to it");
}

static void what_a_plugin_says_cannot_touch_the_terminal(void) {
    launch_session session = {.loader_id = "acme-loader", .told_before = cJSON_CreateArray()};
    const char *parts[2] = {"spisor: it refused, since ", "no\n\x1b[31mkey\xe2\x80\xae"};
    runtime_tell(&session, parts, 2);
    check_text(cJSON_GetStringValue(cJSON_GetArrayItem(session.told_before, 0)),
               "spisor: it refused, since no\\x0a\\x1b[31mkey\\u202e\n", "one line, everything in it visible");
    runtime_tell_with_fix(&session, parts, 1, "write\nit");
    check_text(cJSON_GetStringValue(cJSON_GetArrayItem(session.told_before, 1)),
               "spisor: it refused, since \nfix: write\\x0ait\n", "a fix is a line of its own, in the same entry");
    cJSON_Delete(session.told_before);
}

int main(void) {
    a_window_says_that_the_login_a_model_is_set_to_is_missing();
    a_window_says_where_its_prompts_go();
    what_a_plugin_says_cannot_touch_the_terminal();
    return check_summary("session_vendor_test");
}
