#include <stdio.h>
#include <string.h>

#include "check.h"
#include "scratch_directory.h"
#include "session_awaited.h"
#include "session_repairs.h"
#include "spisor/allocation.h"

/**
 * @file
 * A provider that is late joins a session that already runs, so what the launch settles without it says so: only a
 * provider is awaited, only while its layer is started again, and what it offered before counts.
 */

#define CACHE RUNTIME_SCRATCH_PATH "/session-awaited"
#define STANDARD                                                                                                  \
    "{\"application\": {\"proxy\": {\"providerCapability\": \"acme.provider\", \"modelVariables\": {\"window\": " \
    "{\"variable\": \"ACME_WINDOW\", \"member\": \"size\", \"assumed\": 60000}}}}}"

static void write_plugin(const char *id, const char *capability) {
    char folder[1024];
    char path[1200];
    char manifest[256];
    snprintf(folder, sizeof folder, CACHE "/bundles/%s/1.0.0", id);
    CHECK(spisor_make_directories(folder) == SPISOR_OK);
    snprintf(path, sizeof path, "%s/.installed.json", folder);
    CHECK(spisor_replace_file(path, (const uint8_t *)"{\"files\":{}}", 12) == SPISOR_OK);
    snprintf(manifest, sizeof manifest, "{\"version\": \"1.0.0\", \"capabilities\": {\"provides\": [\"%s\"]}}", capability);
    snprintf(path, sizeof path, "%s/plugin.json", folder);
    CHECK(spisor_replace_file(path, (const uint8_t *)manifest, strlen(manifest)) == SPISOR_OK);
}

static void expect_awaited(const cJSON *wire, const char *expected, int has_ready, const char *label) {
    host_context context;
    memset(&context, 0, sizeof context);
    context.cache = CACHE;
    cJSON *layers = cJSON_Parse("[{\"language\": \"front\", \"plugins\": {\"door\": true, \"near\": true}}, "
                                "{\"language\": \"slow\", \"plugins\": {\"far\": true, \"tool\": true, \"farther\": true}}]");
    loader_start loader;
    memset(&loader, 0, sizeof loader);
    loader.standard = cJSON_Parse(STANDARD);
    loader.plugins = cJSON_Parse("{\"door\": \"1.0.0\", \"near\": \"1.0.0\", \"far\": \"1.0.0\", \"tool\": \"1.0.0\", "
                                 "\"farther\": \"1.0.0\"}");
    launch_session session = {.context = &context, .loader_id = "acme-loader", .layers = layers};
    session_providers providers;
    CHECK(host_awaited_providers(&session, &loader, wire, &providers));
    check_text(providers.awaited == NULL ? "none" : providers.awaited, expected, label);
    CHECK(providers.has_ready == has_ready);
    spisor_memory_release(providers.awaited);
    cJSON_Delete(loader.plugins);
    cJSON_Delete(loader.standard);
    cJSON_Delete(layers);
}

static void a_provider_is_awaited_while_its_layer_is_started_again(void) {
    cJSON *wire = cJSON_CreateObject();
    start_empty_directory(CACHE);
    write_plugin("door", "acme.door");
    write_plugin("near", "acme.provider");
    write_plugin("far", "acme.provider");
    write_plugin("tool", "acme.tool");
    write_plugin("farther", "acme.provider");
    expect_awaited(NULL, "none", 1, "no session record");
    expect_awaited(wire, "none", 1, "everything there");
    CHECK(runtime_set_layer_again(wire, "slow", "endpoint", "slow came too late", 0));
    expect_awaited(wire, "far, farther", 1, "a layer that comes in later");
    CHECK(runtime_set_layer_away(wire, "slow", RUNTIME_ABSENT_GIVEN_UP, "slow was given up"));
    expect_awaited(wire, "none", 1, "a layer that stays away");
    write_plugin("near", "acme.door");
    expect_awaited(wire, "none", 0, "the only providers stay away");
    CHECK(runtime_set_layer_again(wire, "slow", "endpoint", "slow came too late", 0));
    expect_awaited(wire, "far, farther", 0, "every provider awaited");
    cJSON_Delete(wire);
}

static void expect_counted(const char *known_json, const char *fallback, const char *expected_ids, int assumes) {
    cJSON *listing = cJSON_Parse("{\"data\": [{\"id\": \"here\", \"size\": 200000}]}");
    cJSON *known = cJSON_Parse(known_json);
    cJSON *expected = cJSON_Parse(expected_ids);
    runtime_model_sizes sizes = {listing, known};
    session_models models = {cJSON_Parse("[\"here\"]"), fallback, 0, "far", 0, 0, 0, NULL, NULL};
    CHECK(host_count_awaited_models(&sizes, &models));
    CHECK(cJSON_Compare(models.ids, expected, 1));
    CHECK(models.assumes == assumes);
    cJSON_Delete(models.ids);
    cJSON_Delete(expected);
    cJSON_Delete(known);
    cJSON_Delete(listing);
}

static void what_an_awaited_provider_offered_before_counts_else_a_size_is_assumed(void) {
    expect_counted("{\"far-model\": {\"window\": 64000, \"output\": 0}, \"here\": {\"window\": 200000, \"output\": 0}}", NULL,
                   "[\"here\", \"far-model\"]", 0);
    expect_counted("{\"here\": {\"window\": 200000, \"output\": 0}}", NULL, "[\"here\"]", 1);
    expect_counted("{}", "here", "[\"here\"]", 0);
}

static void expect_line(session_models models, const char *window, const char *expected) {
    char environment_json[64];
    snprintf(environment_json, sizeof environment_json, "{\"ACME_WINDOW\": \"%s\"}", window);
    cJSON *environment = cJSON_Parse(environment_json);
    cJSON *standard = cJSON_Parse(STANDARD);
    cJSON *warnings = cJSON_Parse("[\"another\"]");
    session_facts facts = {&models, "the setting map of door", {NULL, NULL}, "http://127.0.0.1:9", 1, NULL, 0};
    CHECK(host_warn_of_awaited(environment, standard, &facts, warnings));
    CHECK(cJSON_GetArraySize(warnings) == (expected == NULL ? 1 : 2));
    check_text(cJSON_GetStringValue(cJSON_GetArrayItem(warnings, 0)), expected == NULL ? "another" : expected, window);
    cJSON_Delete(warnings);
    cJSON_Delete(standard);
    cJSON_Delete(environment);
}

static void the_user_is_told_what_is_decided_later_and_what_is_settled(void) {
    expect_line((session_models){NULL, NULL, 0, "far", 1, 0, 0, NULL, NULL}, "64000",
                "far may still join this session and nothing is mapped, so which model answers a tier is decided at every "
                "request, while the context counts as 64000 tokens throughout: to settle it, map a tier in the setting map of door");
    expect_line((session_models){NULL, NULL, 0, "far", 1, 0, 1, NULL, NULL}, "60000",
                "far may still join this session and nothing is mapped, so which model answers a tier is decided at every "
                "request, while the context counts as 60000 tokens throughout, assumed because the size of what far offers is "
                "not known yet: to settle it, map a tier in the setting map of door");
    expect_line((session_models){NULL, NULL, 0, "far", 1, 0, 1, NULL, NULL}, "50000",
                "far may still join this session and nothing is mapped, so which model answers a tier is decided at every "
                "request, while the context counts as 50000 tokens throughout: to settle it, map a tier in the setting map of door");
    expect_line((session_models){NULL, "mine", 0, "far", 0, 1, 0, NULL, NULL}, "64000",
                "far may still join this session, but each tier you did not map stays with the model that answers it now: to "
                "choose another, map it in the setting map of door");
    expect_line((session_models){NULL, NULL, 1, "far", 0, 0, 1, NULL, NULL}, "64000", NULL);
    expect_line((session_models){NULL, NULL, 0, NULL, 0, 0, 0, NULL, NULL}, "64000", NULL);
    cJSON *beside = cJSON_Parse("{\"opus\": [\"far-model\"]}");
    cJSON *alone = cJSON_Parse("{\"opus\": []}");
    expect_line((session_models){NULL, NULL, 1, "far", 0, 0, 0, beside, NULL}, "64000",
                "far is not there yet, so until it has joined your own login answers the models set to both: wait with your first "
                "prompt, or take the login out of the setting map of door");
    expect_line((session_models){NULL, NULL, 1, "far", 0, 0, 0, alone, NULL}, "64000", NULL);
    cJSON_Delete(alone);
    cJSON_Delete(beside);
}

int main(void) {
    a_provider_is_awaited_while_its_layer_is_started_again();
    what_an_awaited_provider_offered_before_counts_else_a_size_is_assumed();
    the_user_is_told_what_is_decided_later_and_what_is_settled();
    return check_summary("session_awaited_test");
}
