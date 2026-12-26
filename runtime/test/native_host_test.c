#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "catalog_call.h"
#include "check.h"
#include "native_host.h"
#include "spisor/allocation.h"
#include "spisor/file.h"
#include "service_scratch.h"
#include "json_members.h"

#define HOST_ID "quill-loader"
#define HOST_VERSION "2.0.0"
#define BUNDLE "bundles/" HOST_ID "/" HOST_VERSION

static const char WHOLE[] =
    "{\"kind\": \"host\", \"id\": \"quill-loader\", \"version\": \"2.0.0\", \"libraryForm\": 1,"
    " \"runtime\": \"native\", \"entry\": \"fixture-os/quill-loader\", \"label\": \"Quill\","
    " \"commands\": [\"quill\", \"Quill_2.x\"], \"frontDoor\": \"quill-proxy\", \"requires\": [\"quill-notes\"],"
    " \"libraries\": [\"runtime\", \"quill-library\"], \"pages\": \"quill-pages\","
    " \"closing\": \"close every Quill window\", \"servesInside\": true}";

static char cache[1024];

/** What the native host installed with json as its host.json is read as; *refusal what refused it. */
static cJSON *read_installed(const char *json, cJSON **refusal) {
    scratch_in(cache, sizeof cache, "native-host", "cache");
    make_directory_in(cache, BUNDLE);
    spisor_memory_release(touch_file(cache, BUNDLE "/host.json", json, 0644));
    return runtime_native_host(cache, HOST_ID, HOST_VERSION, refusal);
}

static void expect_contains(const char *text, const char *part, const char *label) {
    if (text == NULL || strstr(text, part) == NULL) {
        fprintf(stderr, "%s: expected to find \"%s\" in \"%s\"\n", label, part, text == NULL ? "(none)" : text);
        check_failures++;
    }
}

static void expect_text_refused(const char *json, const char *said, const char *fix) {
    cJSON *refusal = NULL;
    cJSON *manifest = read_installed(json, &refusal);
    CHECK(manifest == NULL);
    expect_contains(runtime_json_text(refusal, "message"), said, "the refusal");
    expect_contains(runtime_json_text(refusal, "message"), "host.json", "the file it is about");
    expect_contains(runtime_json_text(refusal, "fix"), fix, "what to do");
    cJSON_Delete(refusal);
    cJSON_Delete(manifest);
}

/** Expects the whole manifest to be refused once member is value_json, or gone when that is NULL. */
static void expect_refused_with(const char *member, const char *value_json, const char *said, const char *fix) {
    cJSON *manifest = parsed(WHOLE);
    cJSON_DeleteItemFromObjectCaseSensitive(manifest, member);
    if (value_json != NULL) {
        cJSON_AddItemToObject(manifest, member, parsed(value_json));
    }
    char *text = cJSON_PrintUnformatted(manifest);
    expect_text_refused(text, said, fix);
    cJSON_free(text);
    cJSON_Delete(manifest);
}

static void every_member_is_read(void) {
    cJSON *refusal = NULL;
    cJSON *manifest = read_installed(WHOLE, &refusal);
    cJSON *expected = parsed(WHOLE);
    CHECK(refusal == NULL && manifest != NULL && cJSON_Compare(manifest, expected, 1));
    cJSON_Delete(expected);
    cJSON_Delete(manifest);
    cJSON_Delete(refusal);
}

static void an_unknown_member_is_refused_by_its_name(void) {
    expect_refused_with("application", "{\"id\": \"quill\"}", "application, which no native host has", "take it out");
    expect_refused_with("libaries", "[\"runtime\"]", "libaries, which no native host has", "take it out");
}

static void a_command_that_is_no_portable_name_is_refused(void) {
    static const char *const LISTS[] = {
        "[\"quill\", \"bin/quill\"]", "[\"\"]", "[\".quill\"]", "[7]", "\"quill\"", "{}"};
    for (size_t index = 0; index < sizeof LISTS / sizeof LISTS[0]; index++) {
        expect_refused_with("commands", LISTS[index], "commands", "a letter or digit");
    }
    expect_refused_with("commands", "[\"quill\", \"quill\"]", "commands", "each once");
}

static void a_front_door_named_again_in_requires_is_refused(void) {
    expect_refused_with("requires", "[\"quill-notes\", \"quill-proxy\"]",
                        "names quill-proxy in frontDoor and again in requires", "take it out of requires");
}

static void pages_named_again_in_libraries_are_refused(void) {
    expect_refused_with("libraries", "[\"quill-pages\"]", "names quill-pages in pages and again in libraries",
                        "take it out of libraries");
}

static void a_host_without_libraries_is_whole(void) {
    cJSON *refusal = NULL;
    cJSON *manifest = read_installed("{\"kind\": \"host\", \"id\": \"quill-loader\", \"version\": \"2.0.0\","
                                     " \"libraryForm\": 1, \"runtime\": \"native\","
                                     " \"entry\": \"fixture-os/quill-loader\", \"label\": \"Quill\"}",
                                     &refusal);
    CHECK(manifest != NULL && refusal == NULL);
    cJSON_Delete(manifest);
    cJSON_Delete(refusal);
}

/** The host.json CONTENT.md shows, freed: the first block of JSON after the words that introduce it. */
static char *documented_example(void) {
    static const char FENCE[] = "```json";
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    char *document = (char *)spisor_read_file_reporting(RUNTIME_CONTENT_PATH, &length, &outcome);
    char *said = document == NULL ? NULL : strstr(document, "**A native host is a program of its own");
    char *start = said == NULL ? NULL : strstr(said, FENCE);
    char *end = start == NULL ? NULL : strstr(start + sizeof FENCE, "```");
    CHECK(end != NULL);
    char *example = end == NULL ? NULL : spisor_memory_allocate_zeroed((size_t)(end - start), 1);
    if (example != NULL) {
        memcpy(example, start + strlen(FENCE), (size_t)(end - start) - strlen(FENCE));
    }
    spisor_memory_release(document);
    return example;
}

/** Whoever copies the example, and has stage-bundle add what it adds, has a native host. */
static void the_example_the_documentation_shows_is_taken(void) {
    char *example = documented_example();
    cJSON *manifest = parsed(example);
    cJSON_AddStringToObject(manifest, "kind", "host");
    cJSON_AddNumberToObject(manifest, "libraryForm", 1);
    cJSON_AddStringToObject(manifest, "runtime", "native");
    cJSON_AddStringToObject(manifest, "entry", "fixture-os/quill-loader");
    char *text = cJSON_PrintUnformatted(manifest);
    cJSON *refusal = NULL;
    cJSON *taken = read_installed(text, &refusal);
    if (taken == NULL) {
        fprintf(stderr, "the example of CONTENT.md is refused: %s\n", runtime_json_text(refusal, "message"));
        check_failures++;
    }
    cJSON_Delete(refusal);
    cJSON_Delete(taken);
    cJSON_free(text);
    cJSON_Delete(manifest);
    spisor_memory_release(example);
}

static void a_member_of_another_shape_is_refused(void) {
    expect_refused_with("label", NULL, "label", "what the user knows");
    expect_refused_with("label", "\"\"", "label", "what the user knows");
    expect_refused_with("frontDoor", "[\"quill-proxy\"]", "frontDoor", "the id of one plugin");
    expect_refused_with("requires", "[\"Quill Notes\"]", "requires", "ids of plugins");
    expect_refused_with("libraries", "[\"runtime\", \"runtime\"]", "libraries", "each once");
    expect_refused_with("pages", "7", "pages", "the name of one library");
    expect_refused_with("closing", "\"\"", "closing", "what the user has to do");
    expect_refused_with("servesInside", "\"no\"", "servesInside", "write true or false");
}

static void what_was_not_staged_as_a_program_is_refused(void) {
    expect_refused_with("runtime", "\"javascript\"", "runtime", "stage-bundle native-host");
    expect_refused_with("entry", NULL, "entry", "stage-bundle native-host");
    expect_refused_with("kind", "\"interface\"", "kind", "stage-bundle native-host");
    expect_refused_with("libraryForm", NULL, "libraryForm", "stage-bundle native-host");
}

static void a_bundle_of_another_host_or_version_is_refused(void) {
    expect_refused_with("id", "\"other-loader\"", "id", "install it again");
    expect_refused_with("version", "\"2.0.1\"", "version", "install it again");
}

static void a_file_that_is_no_json_or_missing_is_refused(void) {
    expect_text_refused("{", "could not be read", "install it again");
    expect_text_refused("[]", "could not be read", "install it again");
    cJSON *refusal = NULL;
    CHECK(runtime_native_host(cache, HOST_ID, "3.0.0", &refusal) == NULL);
    expect_contains(runtime_json_text(refusal, "message"), "could not be read", "a missing file");
    cJSON_Delete(refusal);
}

static void only_a_native_host_is_described_as_one(void) {
    static const char *const OTHERS[] = {
        "{\"id\": \"spisor-host\", \"version\": \"1.0.0\", \"runtime\": \"native\", \"entry\": \"a/b\"}",
        "{\"application\": {\"label\": \"Quill\"}, \"plugins\": [], \"background\": []}"};
    static const char *const NATIVE[] = {"{\"label\": \"Quill\"}", "{\"commands\": []}", "{\"libraries\": []}",
                                         "{\"frontDoor\": \"a\"}", "{\"requires\": []}", "{\"pages\": \"a\"}"};
    for (size_t index = 0; index < sizeof OTHERS / sizeof OTHERS[0]; index++) {
        cJSON *manifest = parsed(OTHERS[index]);
        CHECK(!runtime_describes_native_host(manifest));
        cJSON_Delete(manifest);
    }
    for (size_t index = 0; index < sizeof NATIVE / sizeof NATIVE[0]; index++) {
        cJSON *manifest = parsed(NATIVE[index]);
        CHECK(runtime_describes_native_host(manifest));
        cJSON_Delete(manifest);
    }
}

int main(void) {
    every_member_is_read();
    an_unknown_member_is_refused_by_its_name();
    a_command_that_is_no_portable_name_is_refused();
    a_front_door_named_again_in_requires_is_refused();
    pages_named_again_in_libraries_are_refused();
    a_host_without_libraries_is_whole();
    the_example_the_documentation_shows_is_taken();
    a_member_of_another_shape_is_refused();
    what_was_not_staged_as_a_program_is_refused();
    a_bundle_of_another_host_or_version_is_refused();
    a_file_that_is_no_json_or_missing_is_refused();
    only_a_native_host_is_described_as_one();
    return check_summary("native_host_test");
}
