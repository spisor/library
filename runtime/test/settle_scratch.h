#ifndef RUNTIME_TEST_SETTLE_SCRATCH_H
#define RUNTIME_TEST_SETTLE_SCRATCH_H

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#define CURRENT_PROCESS_ID _getpid()
#else
#include <unistd.h>
#define CURRENT_PROCESS_ID getpid()
#endif

#include "cJSON.h"
#include "changes_call.h"
#include "check.h"
#include "directory_tree.h"
#include "host_provenance.h"
#include "registry_call.h"
#include "scratch_directory.h"
#include "spisor/allocation.h"
#include "spisor/file.h"

/**
 * @file
 * A registered host in a scratch place, and the changes and settles a test writes for it. Test code only.
 */

#define HOST "quill-loader"

/** A registered host with an entry folder of its own below the state place and an application's home beside it. */
typedef struct scratch {
    char directory[1024];
    char state[1100];
    char root[2048];
    char home[1100];
} scratch;

static inline void make_folder(const char *path) {
    CHECK(spisor_make_directories(path) == SPISOR_OK);
}

static inline void register_host(const scratch *place) {
    cJSON *request = cJSON_CreateObject();
    cJSON *places = cJSON_AddObjectToObject(request, "places");
    cJSON_AddStringToObject(places, "state", place->state);
    cJSON_AddStringToObject(places, "cache", place->state);
    cJSON *registration = cJSON_AddObjectToObject(request, "registration");
    cJSON_AddStringToObject(registration, "id", HOST);
    cJSON_AddStringToObject(registration, "kind", "host");
    cJSON_AddStringToObject(registration, "version", "1.0.0");
    cJSON_AddStringToObject(registration, "home", place->home);
    add_host_provenance(registration, "npm", "1.0.0", place->home);
    cJSON_AddBoolToObject(registration, "requiresCommand", 0);
    registry_result registered = registry_call(REGISTRY_REGISTER, request);
    CHECK(registered.status == SPISOR_OK);
    cJSON_Delete(registered.tree);
}

static inline void start_scratch(scratch *place, const char *label) {
    static int sequence = 0;
    snprintf(place->directory, sizeof place->directory, RUNTIME_SCRATCH_PATH "/settle-%d-%d-%s",
             (int)CURRENT_PROCESS_ID, sequence++, label);
    snprintf(place->state, sizeof place->state, "%s/state", place->directory);
    snprintf(place->root, sizeof place->root, "%s/entries/" HOST, place->state);
    snprintf(place->home, sizeof place->home, "%s/home", place->directory);
    start_empty_directory(place->directory);
    make_folder(place->root);
    make_folder(place->home);
    register_host(place);
}

static inline void finish_scratch(const scratch *place) {
    CHECK(runtime_remove_tree(place->directory) == SPISOR_OK);
}

static inline void path_below(const char *folder, const char *relative, char path[2048]) {
    CHECK(snprintf(path, 2048, "%s/%s", folder, relative) < 2048);
}

static inline void write_text(const char *path, const char *text) {
    CHECK(spisor_replace_file(path, (const uint8_t *)text, strlen(text)) == SPISOR_OK);
}

static inline char *read_text(const char *path) {
    size_t length = 0;
    return (char *)spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
}

static inline int file_is(const char *folder, const char *relative, const char *expected) {
    char path[2048];
    path_below(folder, relative, path);
    char *actual = read_text(path);
    int same = check_text(actual, expected, relative);
    spisor_memory_release(actual);
    return same;
}

static inline int is_there(const char *folder, const char *relative) {
    char path[2048];
    path_below(folder, relative, path);
    return runtime_probe_entry(path) != RUNTIME_ENTRY_MISSING;
}

static inline void add_folder(cJSON *entry, const char *folder, const char *relative) {
    char path[2048];
    path_below(folder, relative, path);
    cJSON *change = cJSON_CreateObject();
    cJSON_AddStringToObject(change, "kind", "directory");
    cJSON_AddStringToObject(change, "path", path);
    cJSON_AddItemToArray(entry, change);
}

static inline void add_file(cJSON *entry, const char *folder, const char *relative, const char *content) {
    char path[2048];
    path_below(folder, relative, path);
    cJSON *change = cJSON_CreateObject();
    cJSON_AddStringToObject(change, "kind", "file");
    cJSON_AddStringToObject(change, "path", path);
    cJSON_AddStringToObject(change, "content", content);
    cJSON_AddItemToArray(entry, change);
}

static inline void add_setting(cJSON *entry, const char *folder, const char *relative, const char *key) {
    char path[2048];
    path_below(folder, relative, path);
    cJSON *change = cJSON_CreateObject();
    cJSON_AddStringToObject(change, "kind", "json-key");
    cJSON_AddStringToObject(change, "file", path);
    cJSON_AddItemToArray(cJSON_AddArrayToObject(change, "key"), cJSON_CreateString(key));
    cJSON_AddStringToObject(change, "value", "quill");
    cJSON_AddTrueToObject(change, "create");
    cJSON_AddItemToArray(entry, change);
}

static inline void add_line(cJSON *entry, const char *folder, const char *relative, const char *line) {
    char path[2048];
    path_below(folder, relative, path);
    cJSON *change = cJSON_CreateObject();
    cJSON_AddStringToObject(change, "kind", "profile-line");
    cJSON_AddStringToObject(change, "file", path);
    cJSON_AddStringToObject(change, "line", line);
    cJSON_AddTrueToObject(change, "create");
    cJSON_AddItemToArray(entry, change);
}

static inline changes_result settle(const scratch *place, cJSON *entry) {
    return changes_settle_call(place->state, HOST, place->root, entry);
}

static inline char *stored_registration(const scratch *place) {
    char path[2048];
    path_below(place->state, "hosts/" HOST ".json", path);
    return read_text(path);
}

static inline void settle_whole(const scratch *place, cJSON *entry) {
    changes_result settled = settle(place, entry);
    CHECK(settled.status == SPISOR_OK);
    CHECK(settled.status != SPISOR_OK || cJSON_GetArraySize(settled.tree) == 0);
    cJSON_Delete(settled.tree);
}

#endif
