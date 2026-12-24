#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#endif

#include "check.h"
#include "directory_tree.h"
#include "json_members.h"
#include "pause.h"
#include "scratch_directory.h"
#include "session_list.h"
#include "spisor/allocation.h"
#include "spisor/file.h"
#include "thread.h"

/** @file What keeps a session's list from being written or read as one: a folder in its place, and a list of nothing. */

#define PLACE RUNTIME_SCRATCH_PATH "/session-list"
#define LIST PLACE "/wire/acme-loader.plugins"
#define DOOR "{\"planned\": {\"door\": {\"language\": \"c\", \"provides\": []}}, \"missing\": {}}"

static int writes(const char *list_json, cJSON **refusal) {
    cJSON *list = cJSON_Parse(list_json);
    int written = runtime_write_session_list(PLACE, "acme-loader", list, refusal);
    cJSON_Delete(list);
    return written;
}

static int is_read_as_a_list(void) {
    int out_of_memory = 0;
    cJSON *list = runtime_session_list(PLACE, "acme-loader", &out_of_memory);
    int is_list = list != NULL;
    cJSON_Delete(list);
    return is_list;
}

static void a_list_that_plans_nothing_is_none(void) {
    cJSON *refusal = NULL;
    start_empty_directory(PLACE);
    CHECK(writes(DOOR, &refusal) && is_read_as_a_list());
    CHECK(writes("{\"planned\": {}, \"missing\": {}}", &refusal) && !is_read_as_a_list());
    CHECK(writes("{\"planned\": {}, \"missing\": {\"ghost\": true}}", &refusal) && !is_read_as_a_list());
}

/** Writes the message naming LIST as this system writes a path. */
static void write_message(char *message, size_t size) {
    snprintf(message, size, "what the session runs could not be written at " LIST);
#if defined(_WIN32)
    for (char *at = strstr(message, LIST); at != NULL && *at != '\0'; at++) {
        *at = *at == '/' ? '\\' : *at;
    }
#endif
}

static void a_folder_in_its_place_is_refused_saying_what_to_do(void) {
    char message[1024];
    cJSON *refusal = NULL;
    write_message(message, sizeof message);
    start_empty_directory(PLACE);
    CHECK(spisor_make_directories(LIST) == SPISOR_OK);
    CHECK(!writes(DOOR, &refusal));
    check_text(runtime_json_text(refusal, "message"), message, "the message");
    check_text(runtime_json_text(refusal, "fix"), "remove the folder that stands there, then try again", "the fix");
    cJSON_Delete(refusal);
}

static void clear_soon(void *unused) {
    (void)unused;
    runtime_pause_milliseconds(150);
    CHECK(runtime_remove_empty_directory(LIST) == RUNTIME_ENTRY_DONE);
}

static void what_stands_in_its_way_for_a_moment_is_waited_for(void) {
    cJSON *refusal = NULL;
    runtime_thread clearing;
    start_empty_directory(PLACE);
    CHECK(spisor_make_directories(LIST) == SPISOR_OK);
    CHECK(runtime_thread_start(&clearing, clear_soon, NULL));
    CHECK(writes(DOOR, &refusal) && is_read_as_a_list());
    runtime_thread_join(&clearing);
    cJSON_Delete(refusal);
}

#if defined(_WIN32)
/** One try waits by itself for a file another program has open, so the tries together must not take that many times over. */
static void a_list_held_open_is_refused_soon(void) {
    cJSON *refusal = NULL;
    start_empty_directory(PLACE);
    CHECK(writes(DOOR, &refusal));
    HANDLE held = CreateFileA(LIST, GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    CHECK(held != INVALID_HANDLE_VALUE);
    double started = runtime_clock_milliseconds();
    CHECK(!writes(DOOR, &refusal));
    double took = runtime_clock_milliseconds() - started;
    if (took > 4000) {
        fprintf(stderr, "a held list was refused after %.0f ms\n", took);
        check_failures++;
    }
    CloseHandle(held);
    cJSON_Delete(refusal);
}
#endif

int main(void) {
#if defined(_WIN32)
    a_list_held_open_is_refused_soon();
#endif
    a_list_that_plans_nothing_is_none();
    a_folder_in_its_place_is_refused_saying_what_to_do();
    what_stands_in_its_way_for_a_moment_is_waited_for();
    return check_summary("session_list_test");
}
