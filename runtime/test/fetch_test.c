#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "spisor/allocation.h"
#include "definition_fixture.h"
#include "directory_listing.h"
#include "directory_tree.h"
#include "http_fixture.h"
#include "download/sha256.h"
#include "fetch_file.h"
#include "fetch_many.h"
#include "fetch_repeat.h"
#include "fetch_stoppable.h"
#include "file_times.h"
#include "pause.h"
#include "runtime/fetch.h"
#include "scratch_directory.h"
#include "sha256_file.h"
#include "thread.h"
#include "spisor/file.h"
#include "hooks.h"
#include "json_members.h"

#if defined(_WIN32)
#include <process.h>
#include <windows.h>
#define current_process_id() _getpid()
#else
#include <pthread.h>
#include <unistd.h>
#define current_process_id() getpid()
#endif

#define BODY_LENGTH 100000
#define CUT_BODY_LENGTH 500
#define ETAG "\"one\""
#define LAST_MODIFIED "Wed, 21 Oct 2015 07:28:00 GMT"
#define WRONG_SHA256 "0000000000000000000000000000000000000000000000000000000000000000"

/** One get's status, answer and refusal; each check below releases what it was given. */
typedef struct answer {
    spisor_status status;
    runtime_fetch_get_answer answer;
    spisor_refusal refusal;
} answer;

static char body[BODY_LENGTH];
static char body_sha256[DOWNLOAD_SHA256_HEX_SIZE];
static char scratch[1024];
static char destination[1200];
static unsigned short server_port;

static void prepare_body(void) {
    for (size_t index = 0; index < BODY_LENGTH; index++) {
        body[index] = (char)('a' + index % 26);
    }
    download_sha256 hash;
    download_sha256_start(&hash);
    download_sha256_add(&hash, (const uint8_t *)body, BODY_LENGTH);
    download_sha256_hex(&hash, body_sha256);
}

static void start_scratch(void) {
    snprintf(scratch, sizeof scratch, "%s/fetch-J\xc3\xb6rg-%d", RUNTIME_SCRATCH_PATH, (int)current_process_id());
    start_empty_directory(scratch);
    snprintf(destination, sizeof destination, "%s/cache/bundles/file.bin", scratch);
}

static char *http_url(const char *path) {
    char *url = spisor_memory_allocate(256);
    snprintf(url, 256, "http://127.0.0.1:%u%s", (unsigned)server_port, path);
    return url;
}

static cJSON *request_for(const char *url) {
    cJSON *request = cJSON_CreateObject();
    cJSON_AddStringToObject(request, "url", url);
    cJSON_AddStringToObject(request, "destination", destination);
    return request;
}

static cJSON *request_for_path(const char *path) {
    char *url = http_url(path);
    cJSON *request = request_for(url);
    spisor_memory_release(url);
    return request;
}

/** Gets what a request, written as a test's JSON, describes, deleting the request. */
static answer get(cJSON *request) {
    const runtime_fetch_definition *fetch = runtime_fetch_definition_of();
    runtime_fetch_get_argument argument = SPISOR_INIT(runtime_fetch_get_argument);
    const cJSON *max_bytes = cJSON_GetObjectItemCaseSensitive(request, "maxBytes");
    const cJSON *timeout = cJSON_GetObjectItemCaseSensitive(request, "timeoutSeconds");
    answer result = {SPISOR_OK, SPISOR_INIT(runtime_fetch_get_answer), SPISOR_INIT(spisor_refusal)};
    argument.url = runtime_json_text(request, "url");
    argument.destination = runtime_json_text(request, "destination");
    argument.sha256 = runtime_json_text(request, "sha256");
    argument.etag = runtime_json_text(request, "etag");
    argument.last_modified = runtime_json_text(request, "lastModified");
    argument.limited = max_bytes != NULL ? 1 : 0;
    argument.max_bytes = max_bytes != NULL ? (uint64_t)max_bytes->valuedouble : 0;
    argument.timeout_seconds = timeout != NULL ? timeout->valuedouble : 0;
    result.status = fetch->get(fetch->context, &argument, &result.answer, &result.refusal);
    cJSON_Delete(request);
    return result;
}

static void release(answer *result) {
    const runtime_fetch_definition *fetch = runtime_fetch_definition_of();
    fetch->release_answer(fetch->context, &result->answer);
    fetch->release_refusal(fetch->context, &result->refusal);
}

static int has_no_partial_file(void) {
    char parent[1200];
    snprintf(parent, sizeof parent, "%s/cache/bundles", scratch);
    spisor_directory_listing listing;
    if (spisor_list_directory(parent, &listing) != SPISOR_OK) {
        return 0;
    }
    int clean = 1;
    for (size_t index = 0; index < listing.count; index++) {
        if (strstr(listing.entries[index].name, ".partial") != NULL) {
            fprintf(stderr, "left behind: %s\n", listing.entries[index].name);
            clean = 0;
        }
    }
    spisor_free_directory_listing(&listing);
    return clean;
}

static void expect_nothing_stored(const char *label) {
    if (spisor_probe_file(destination) == SPISOR_FILE_PRESENT) {
        fprintf(stderr, "%s: the destination exists\n", label);
        check_failures++;
    }
    if (!has_no_partial_file()) {
        fprintf(stderr, "%s: a partial file is left\n", label);
        check_failures++;
    }
}

static void expect_refused_as(answer result, spisor_status expected, const char *fragment, const char *label) {
    check_refused(result.status, expected, &result.refusal, fragment, label);
    CHECK(result.answer.storage == NULL && result.answer.outcome == 0);
    release(&result);
}

static void expect_refused(answer result, const char *fragment, const char *label) {
    expect_refused_as(result, SPISOR_REFUSED, fragment, label);
}

static void expect_malformed(answer result, const char *fragment, const char *label) {
    expect_refused_as(result, SPISOR_MALFORMED, fragment, label);
}

static void expect_stored_body(answer result, const char *label) {
    CHECK(result.status == SPISOR_OK);
    CHECK(result.answer.outcome == RUNTIME_FETCH_GET_STORED);
    check_text(result.answer.sha256, body_sha256, label);
    CHECK(result.answer.bytes == BODY_LENGTH);
    char stored_sha256[DOWNLOAD_SHA256_HEX_SIZE] = "";
    CHECK(spisor_sha256_file(destination, stored_sha256) == SPISOR_OK);
    check_text(stored_sha256, body_sha256, label);
    CHECK(has_no_partial_file());
    release(&result);
}

static void remove_destination(void) {
    CHECK(runtime_remove_file_entry(destination) == RUNTIME_ENTRY_DONE);
}

static void a_200_stores_the_file_with_its_hash_and_validators(void) {
    cJSON *request = request_for_path("/file");
    cJSON_AddStringToObject(request, "sha256", body_sha256);
    answer result = get(request);
    check_text(result.answer.etag, ETAG, "etag");
    check_text(result.answer.last_modified, LAST_MODIFIED, "last_modified");
    expect_stored_body(result, "200");
    remove_destination();
}

static void a_stored_file_replaces_what_stood_at_the_destination(void) {
    expect_stored_body(get(request_for_path("/file")), "first");
    CHECK(spisor_replace_file(destination, (const uint8_t *)"old", 3) == SPISOR_OK);
    expect_stored_body(get(request_for_path("/file")), "replacing");
    remove_destination();
}

static void a_304_against_the_sent_etag_stores_nothing(void) {
    cJSON *request = request_for_path("/file");
    cJSON_AddStringToObject(request, "etag", ETAG);
    answer result = get(request);
    CHECK(result.status == SPISOR_OK);
    CHECK(result.answer.outcome == RUNTIME_FETCH_GET_NOT_MODIFIED);
    CHECK(result.answer.sha256 == NULL && result.answer.bytes == 0 && result.answer.etag == NULL &&
          result.answer.last_modified == NULL);
    release(&result);
    expect_nothing_stored("304 etag");
}

static void a_304_against_the_sent_last_modified_stores_nothing(void) {
    cJSON *request = request_for_path("/file");
    cJSON_AddStringToObject(request, "lastModified", LAST_MODIFIED);
    answer result = get(request);
    CHECK(result.status == SPISOR_OK);
    CHECK(result.answer.outcome == RUNTIME_FETCH_GET_NOT_MODIFIED);
    release(&result);
    expect_nothing_stored("304 last modified");
}

static void a_304_to_a_request_with_no_validator_is_refused(void) {
    expect_refused(get(request_for_path("/always-304")), "answered 304", "unasked 304");
    expect_nothing_stored("unasked 304");
}

static void a_mismatched_sha256_is_refused_and_leaves_nothing(void) {
    cJSON *request = request_for_path("/file");
    cJSON_AddStringToObject(request, "sha256", WRONG_SHA256);
    expect_refused(get(request), body_sha256, "mismatch");
    expect_nothing_stored("mismatch");
}

static void a_body_cut_off_mid_stream_is_refused_and_leaves_nothing(void) {
    expect_refused(get(request_for_path("/cut")), "ended after 500 of the 1000 bytes", "cut without hash");
    expect_nothing_stored("cut without hash");
    cJSON *request = request_for_path("/cut");
    cJSON_AddStringToObject(request, "sha256", body_sha256);
    expect_refused(get(request), "ended after 500 of the 1000 bytes", "cut with hash");
    expect_nothing_stored("cut with hash");
}

static void a_declared_length_over_max_bytes_is_refused(void) {
    cJSON *request = request_for_path("/file");
    cJSON_AddNumberToObject(request, "maxBytes", BODY_LENGTH - 1);
    expect_refused(get(request), "served more than the 99999 bytes", "declared over");
    expect_nothing_stored("declared over");
    request = request_for_path("/cut");
    cJSON_AddNumberToObject(request, "maxBytes", 999);
    expect_refused(get(request), "served more than the 999 bytes", "declared over, refused before the body");
    expect_nothing_stored("declared over, refused before the body");
}

static void an_undeclared_body_over_max_bytes_is_refused(void) {
    cJSON *request = request_for_path("/streamed");
    cJSON_AddNumberToObject(request, "maxBytes", 1000);
    expect_refused(get(request), "served more than the 1000 bytes", "streamed over");
    expect_nothing_stored("streamed over");
}

static void a_body_of_exactly_max_bytes_is_stored(void) {
    cJSON *request = request_for_path("/streamed");
    cJSON_AddNumberToObject(request, "maxBytes", BODY_LENGTH);
    expect_stored_body(get(request), "exactly max");
    remove_destination();
}

static void another_status_is_refused_naming_it(void) {
    expect_refused(get(request_for_path("/missing")), "answered HTTP 404", "404");
    expect_nothing_stored("404");
}

static void a_fetch_outliving_its_timeout_is_refused(void) {
    cJSON *request = request_for_path("/stall");
    cJSON_AddNumberToObject(request, "timeoutSeconds", 1);
    expect_refused(get(request), "did not finish within 1000 ms", "timeoutSeconds");
    expect_nothing_stored("timeoutSeconds");
    cJSON *unusable = request_for_path("/stall");
    cJSON_AddNumberToObject(unusable, "timeoutSeconds", -1);
    expect_malformed(get(unusable), "timeout_seconds", "a negative timeout");
    unusable = request_for_path("/stall");
    cJSON_AddNumberToObject(unusable, "timeoutSeconds", 86401);
    expect_malformed(get(unusable), "timeout_seconds", "a timeout over a day");
}

static void a_relative_redirect_is_followed(void) {
    expect_stored_body(get(request_for_path("/moved")), "redirect");
    remove_destination();
}

static size_t occurrences(const char *text, const char *needle) {
    size_t count = 0;
    for (const char *found = strstr(text, needle); found != NULL; found = strstr(found + 1, needle)) {
        count++;
    }
    return count;
}

static void a_redirect_loop_is_refused(void) {
    http_route loop = {"/loop", 302, "Location: /loop\r\n", "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    http_fixture *fixture = http_fixture_start(&loop, 1);
    CHECK(fixture != NULL);
    char url[256];
    snprintf(url, sizeof url, "http://127.0.0.1:%u/loop", (unsigned)http_fixture_port(fixture));
    expect_refused(get(request_for(url)), "redirected more than 5 times", "loop");
    char *log = http_fixture_stop(fixture);
    CHECK(log != NULL && occurrences(log, "GET /loop ") <= 6);
    spisor_memory_release(log);
    expect_nothing_stored("loop");
}

#if defined(_WIN32)
static void a_destination_held_open_with_the_same_bytes_is_accepted(void) {
    expect_stored_body(get(request_for_path("/file")), "before holding");
    wchar_t wide[1300];
    CHECK(MultiByteToWideChar(CP_UTF8, 0, destination, -1, wide, 1300) > 0);
    HANDLE held = CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    CHECK(held != INVALID_HANDLE_VALUE);
    expect_stored_body(get(request_for_path("/file")), "held open");
    CloseHandle(held);
    remove_destination();
}
#endif

static void stop_after_a_while(void *stop) {
    runtime_pause_milliseconds(300);
    download_cancel_stop(stop);
}

/** Fetches from a server that holds back what it owes for ten seconds, stopped from another thread meanwhile. */
static void expect_stopped_at_once(http_fixture *server, const char *label) {
    char url[256];
    snprintf(url, sizeof url, "http://127.0.0.1:%u/file", (unsigned)http_fixture_port(server));
    runtime_fetch_get_argument argument = SPISOR_INIT(runtime_fetch_get_argument);
    answer result = {SPISOR_OK, SPISOR_INIT(runtime_fetch_get_answer), SPISOR_INIT(spisor_refusal)};
    download_cancel *stop = download_cancel_create();
    runtime_thread stopper;
    argument.url = url;
    argument.destination = destination;
    double started = runtime_now_milliseconds();
    CHECK(stop != NULL && runtime_thread_start(&stopper, stop_after_a_while, stop));
    result.status = runtime_fetch_stoppable(&argument, stop, &result.answer, &result.refusal);
    CHECK(runtime_now_milliseconds() - started < 2000);
    runtime_thread_join(&stopper);
    download_cancel_release(stop);
    expect_refused(result, "was stopped", label);
    expect_nothing_stored(label);
    spisor_memory_release(http_fixture_stop(server));
}

static void a_stop_ends_a_fetch_a_server_holds_up(void) {
    const http_route route = {"/file", 200, NULL, body, BODY_LENGTH, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    expect_stopped_at_once(http_fixture_start_holding_head(&route, 1), "stopped before the head");
    expect_stopped_at_once(http_fixture_start_holding_body(&route, 1), "stopped in the body");
}

typedef struct concurrent_fetch {
    answer result;
} concurrent_fetch;

static void fetch_slowly(concurrent_fetch *fetch) {
    fetch->result = get(request_for_path("/slow"));
}

#if defined(_WIN32)
static DWORD WINAPI fetching_entry(LPVOID argument) {
    fetch_slowly(argument);
    return 0;
}
#else
static void *fetching_entry(void *argument) {
    fetch_slowly(argument);
    return NULL;
}
#endif

static void two_threads_fetching_one_destination_both_store_it(void) {
    concurrent_fetch fetches[2];
    memset(fetches, 0, sizeof fetches);
#if defined(_WIN32)
    HANDLE threads[2];
    threads[0] = CreateThread(NULL, 0, fetching_entry, &fetches[0], 0, NULL);
    threads[1] = CreateThread(NULL, 0, fetching_entry, &fetches[1], 0, NULL);
    CHECK(threads[0] != NULL && threads[1] != NULL);
    WaitForMultipleObjects(2, threads, TRUE, INFINITE);
    CloseHandle(threads[0]);
    CloseHandle(threads[1]);
#else
    pthread_t threads[2];
    CHECK(pthread_create(&threads[0], NULL, fetching_entry, &fetches[0]) == 0);
    CHECK(pthread_create(&threads[1], NULL, fetching_entry, &fetches[1]) == 0);
    pthread_join(threads[0], NULL);
    pthread_join(threads[1], NULL);
#endif
    expect_stored_body(fetches[0].result, "first thread");
    expect_stored_body(fetches[1].result, "second thread");
    remove_destination();
}

static void a_redirect_to_a_file_url_is_refused(void) {
    expect_refused(get(request_for_path("/to-file")), "redirected to a url it may not follow", "redirect to file");
    expect_nothing_stored("redirect to file");
}

static void append_percent_encoded(char *url, size_t capacity, const char *path) {
    size_t length = strlen(url);
    for (const unsigned char *at = (const unsigned char *)path; *at != 0 && length + 4 < capacity; at++) {
        unsigned char character = *at == '\\' ? '/' : *at;
        int plain = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
                    (character >= '0' && character <= '9') || strchr("/-._~:", character) != NULL;
        length += (size_t)(plain ? snprintf(url + length, capacity - length, "%c", character)
                                 : snprintf(url + length, capacity - length, "%%%02X", character));
    }
}

static void file_url_of(const char *path, char *url, size_t capacity) {
    snprintf(url, capacity, path[0] == '/' ? "file://" : "file:///");
    append_percent_encoded(url, capacity, path);
}

static void a_file_url_is_copied_through_the_same_verification(void) {
    char source[1200];
    snprintf(source, sizeof source, "%s/local catalog.bin", scratch);
    CHECK(spisor_replace_file(source, (const uint8_t *)body, BODY_LENGTH) == SPISOR_OK);
    char url[2400];
    file_url_of(source, url, sizeof url);
    cJSON *request = request_for(url);
    cJSON_AddStringToObject(request, "sha256", body_sha256);
    answer result = get(request);
    CHECK(result.answer.etag == NULL);
    expect_stored_body(result, "file url");
    remove_destination();
    request = request_for(url);
    cJSON_AddStringToObject(request, "sha256", WRONG_SHA256);
    expect_refused(get(request), body_sha256, "file url mismatch");
    expect_nothing_stored("file url mismatch");
    request = request_for(url);
    cJSON_AddNumberToObject(request, "maxBytes", 10);
    expect_refused(get(request), "served more than the 10 bytes", "file url over");
    expect_nothing_stored("file url over");
}

/** Plants a link at link naming target: 1 when planted, 0 when this system refuses an unprivileged link. */
static int plant_link(const char *link, const char *target) {
#if defined(_WIN32)
    wchar_t wide_link[1200];
    wchar_t wide_target[1200];
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, link, -1, wide_link, 1200) == 0 ||
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, target, -1, wide_target, 1200) == 0) {
        return 0;
    }
    for (wchar_t *at = wide_target; *at != 0; at++) {
        *at = *at == L'/' ? L'\\' : *at;
    }
    return CreateSymbolicLinkW(wide_link, wide_target, SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) != 0;
#else
    return symlink(target, link) == 0;
#endif
}

/**
 * Something planted at the staging name of a file: copy is never written through: a link there would carry the copy
 * into whatever file it names, and a plain file there would be overwritten. The copy is refused as unwritable and
 * both stay as they were.
 */
static void something_planted_at_the_staging_name_is_never_written_through(void) {
    char source[1200];
    char victim[1200];
    char planted[1200];
    snprintf(source, sizeof source, "%s/local catalog.bin", scratch);
    snprintf(victim, sizeof victim, "%s/victim.txt", scratch);
    snprintf(planted, sizeof planted, "%s/cache/bundles/.fetch-planted.partial", scratch);
    CHECK(spisor_replace_file(source, (const uint8_t *)body, BODY_LENGTH) == SPISOR_OK);
    CHECK(spisor_replace_file(victim, (const uint8_t *)"precious contents", 17) == SPISOR_OK);
    char bundles[1200];
    snprintf(bundles, sizeof bundles, "%s/cache/bundles", scratch);
    CHECK(spisor_make_directories(bundles) == SPISOR_OK);
    int linked = plant_link(planted, victim);
    if (!linked) {
        fprintf(stderr, "this system refuses an unprivileged link, so a plain file is planted instead\n");
        CHECK(spisor_replace_file(planted, (const uint8_t *)"planted contents", 16) == SPISOR_OK);
    }
    char url[2400];
    file_url_of(source, url, sizeof url);
    runtime_fetch_use_staging_part("planted");
    expect_refused(get(request_for(url)), "could not be written", "a planted staging name");
    runtime_fetch_use_staging_part(NULL);
    size_t length = 0;
    uint8_t *read = spisor_read_file_reporting(linked ? victim : planted, &length,
                                               &(spisor_read_outcome){SPISOR_READ_FAILED});
    CHECK(read != NULL && length == (linked ? 17u : 16u) &&
          memcmp(read, linked ? "precious contents" : "planted contents", length) == 0);
    spisor_memory_release(read);
    CHECK(spisor_probe_file(destination) != SPISOR_FILE_PRESENT);
    CHECK(runtime_remove_file_entry(planted) == RUNTIME_ENTRY_DONE);
}

static void a_file_url_that_cannot_be_read_is_refused(void) {
    char source[1200];
    char url[2400];
    snprintf(source, sizeof source, "%s/absent.bin", scratch);
    file_url_of(source, url, sizeof url);
    expect_refused(get(request_for(url)), "could not be read", "absent file url");
    expect_nothing_stored("absent file url");
}

static void a_file_url_with_an_encoded_separator_is_refused(void) {
    expect_refused(get(request_for("file:///tmp/a%2Fb")), "encoded path separator", "encoded slash");
    expect_refused(get(request_for("file:///tmp/a%2fb")), "encoded path separator", "encoded lowercase slash");
#if defined(_WIN32)
    expect_refused(get(request_for("file:///C:/a%5Cb")), "encoded path separator", "encoded backslash");
#endif
    expect_nothing_stored("encoded separator");
}

static void a_file_url_naming_a_host_is_refused(void) {
    expect_refused(get(request_for("file://server/share/file.bin")), "names the host server", "file host");
    expect_nothing_stored("file host");
}

static void any_other_scheme_is_refused(void) {
    expect_refused(get(request_for("ftp://example.com/file.bin")), "uses the scheme ftp:", "ftp");
    expect_refused(get(request_for("no scheme at all")), "uses the scheme (none)", "no scheme");
    download_allow_plain_http(0);
    expect_refused(get(request_for_path("/file")), "uses the scheme http:", "plain http");
    download_allow_plain_http(1);
    expect_nothing_stored("other scheme");
}

static void an_unusable_argument_is_refused(void) {
    cJSON *request = cJSON_CreateObject();
    cJSON_AddStringToObject(request, "destination", destination);
    expect_malformed(get(request), "url", "no url");
    request = cJSON_CreateObject();
    cJSON_AddStringToObject(request, "url", "https://example.com/x");
    cJSON_AddStringToObject(request, "destination", "relative/file.bin");
    expect_malformed(get(request), "destination", "relative destination");
    request = request_for_path("/file");
    cJSON_AddStringToObject(request, "sha256", "ABC");
    expect_malformed(get(request), "sha256", "bad sha256");
    request = request_for_path("/file");
    cJSON_AddStringToObject(request, "etag", "\"one\"\r\nX-Injected: 1");
    expect_malformed(get(request), "etag", "etag with a line break");
    request = request_for_path("/file");
    cJSON_AddStringToObject(request, "lastModified", "Wed\n");
    expect_malformed(get(request), "last_modified", "last_modified with a line break");
    expect_nothing_stored("unusable argument");
}

#if !defined(_WIN32)
static void clear_proxy_environment(void) {
    const char *names[] = {"http_proxy", "HTTP_PROXY", "https_proxy", "HTTPS_PROXY", "all_proxy",
                           "ALL_PROXY",  "no_proxy",   "NO_PROXY"};
    for (size_t index = 0; index < sizeof names / sizeof names[0]; index++) {
        unsetenv(names[index]);
    }
}
#endif

/** Fetches /file under its pin into at, the destination of this one call, expecting it stored there whole. */
static void expect_stored_at(const char *at, const char *label) {
    char kept[sizeof destination];
    memcpy(kept, destination, sizeof kept);
    snprintf(destination, sizeof destination, "%s", at);
    cJSON *request = request_for_path("/file");
    cJSON_AddStringToObject(request, "sha256", body_sha256);
    answer result = get(request);
    if (result.status != SPISOR_OK) {
        fprintf(stderr, "%s: %s\n", label, result.refusal.detail == NULL ? "(no detail)" : result.refusal.detail);
    }
    expect_stored_body(result, label);
    remove_destination();
    memcpy(destination, kept, sizeof kept);
}

/**
 * A destination whose path passes MAX_PATH is stored: on Windows the staging file and download's partial file beside
 * it are longer still, and each is reached only with the extended-length prefix.
 */
static void a_destination_past_260_characters_is_stored(void) {
    char deep[1100];
    snprintf(deep, sizeof deep, "%s/cache/bundles", scratch);
    while (strlen(deep) < 300) {
        strcat(deep, "/a-folder-with-a-long-enough-name");
    }
    char at[1200];
    snprintf(at, sizeof at, "%s/file.bin", deep);
    expect_stored_at(at, "a destination past 260 characters");
}

/** A destination named near the 255 a file name may hold is stored: neither staging name grows with it. */
static void a_destination_named_near_the_name_limit_is_stored(void) {
    char name[256];
    memset(name, 'n', 240);
    memcpy(name + 240, ".bin", 5);
    char at[sizeof scratch + sizeof name + 32];
    snprintf(at, sizeof at, "%s/cache/bundles/%s", scratch, name);
    expect_stored_at(at, "a name near the limit");
}

static void run_against_the_server(void) {
    char cut_body[CUT_BODY_LENGTH];
    memset(cut_body, 'c', sizeof cut_body);
    const http_route routes[] = {
        {"/file", 200, NULL, body, BODY_LENGTH, HTTP_ROUTE_BODY_LENGTH, ETAG, LAST_MODIFIED, 0, 0},
        {"/always-304", 304, NULL, "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0},
        {"/cut", 200, NULL, cut_body, CUT_BODY_LENGTH, 1000, NULL, NULL, 0, 0},
        {"/streamed", 200, NULL, body, BODY_LENGTH, HTTP_ROUTE_UNTIL_CLOSE, NULL, NULL, 0, 0},
        {"/stall", 200, NULL, body, BODY_LENGTH, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 1500, 0},
        {"/slow", 200, NULL, body, BODY_LENGTH, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 300, 0},
        {"/moved", 302, "Location: /file\r\n", "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0},
        {"/to-file", 302, "Location: file:///etc/hosts\r\n", "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0},
    };
    http_fixture *server = http_fixture_start(routes, sizeof routes / sizeof routes[0]);
    CHECK(server != NULL);
    if (server == NULL) {
        return;
    }
    server_port = http_fixture_port(server);
    a_200_stores_the_file_with_its_hash_and_validators();
    a_stored_file_replaces_what_stood_at_the_destination();
    a_304_against_the_sent_etag_stores_nothing();
    a_304_against_the_sent_last_modified_stores_nothing();
    a_304_to_a_request_with_no_validator_is_refused();
    a_mismatched_sha256_is_refused_and_leaves_nothing();
    a_body_cut_off_mid_stream_is_refused_and_leaves_nothing();
    a_declared_length_over_max_bytes_is_refused();
    an_undeclared_body_over_max_bytes_is_refused();
    a_body_of_exactly_max_bytes_is_stored();
    another_status_is_refused_naming_it();
    a_fetch_outliving_its_timeout_is_refused();
    a_relative_redirect_is_followed();
    a_redirect_to_a_file_url_is_refused();
#if defined(_WIN32)
    a_destination_held_open_with_the_same_bytes_is_accepted();
#endif
    two_threads_fetching_one_destination_both_store_it();
    a_destination_past_260_characters_is_stored();
    a_destination_named_near_the_name_limit_is_stored();
    any_other_scheme_is_refused();
    an_unusable_argument_is_refused();
    spisor_memory_release(http_fixture_stop(server));
}

typedef struct told_waits {
    unsigned count;
    unsigned longest_seconds;
    char detail[512];
} told_waits;

static told_waits told;

static void hear_wait(const char *detail, unsigned seconds) {
    told.count++;
    told.longest_seconds = seconds > told.longest_seconds ? seconds : told.longest_seconds;
    snprintf(told.detail, sizeof told.detail, "%s", detail);
}

static http_fixture *start_repeating_server(const http_route *routes, size_t count) {
    http_fixture *fixture = http_fixture_start(routes, count);
    CHECK(fixture != NULL);
    server_port = http_fixture_port(fixture);
    memset(&told, 0, sizeof told);
    return fixture;
}

static void expect_requests(http_fixture *fixture, size_t expected, const char *label) {
    char *log = http_fixture_stop(fixture);
    size_t requests = log == NULL ? 0 : occurrences(log, "GET ");
    if (requests != expected) {
        fprintf(stderr, "%s: %u requests, expected %u\n", label, (unsigned)requests, (unsigned)expected);
        check_failures++;
    }
    spisor_memory_release(log);
}

static cJSON *pinned_request(const char *path) {
    cJSON *request = request_for_path(path);
    cJSON_AddStringToObject(request, "sha256", body_sha256);
    return request;
}

static void a_server_that_fails_for_a_moment_is_asked_again(void) {
    static const int STATUSES[] = {429, 500, 502, 503, 504};
    for (size_t index = 0; index < sizeof STATUSES / sizeof STATUSES[0]; index++) {
        const http_route routes[] = {
            {"/file", STATUSES[index], NULL, "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 2},
            {"/file", 200, NULL, body, BODY_LENGTH, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0},
        };
        char status[32];
        snprintf(status, sizeof status, "answered HTTP %d", STATUSES[index]);
        http_fixture *server = start_repeating_server(routes, 2);
        expect_stored_body(get(pinned_request("/file")), status);
        CHECK(told.count == 2 && strstr(told.detail, status) != NULL);
        expect_requests(server, 3, status);
        remove_destination();
    }
}

static void a_connection_cut_mid_body_is_made_again(void) {
    const http_route routes[] = {
        {"/file", 200, NULL, body, CUT_BODY_LENGTH, BODY_LENGTH, NULL, NULL, 0, 1},
        {"/file", 200, NULL, body, BODY_LENGTH, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0},
    };
    http_fixture *server = start_repeating_server(routes, 2);
    expect_stored_body(get(pinned_request("/file")), "cut once");
    CHECK(told.count == 1 && strstr(told.detail, "ended after 500 of the 100000 bytes") != NULL);
    expect_requests(server, 2, "cut once");
    remove_destination();
}

static void a_refused_connection_is_tried_again_and_then_refused(void) {
    http_fixture *server = start_repeating_server(NULL, 0);
    spisor_memory_release(http_fixture_stop(server));
    expect_refused(get(pinned_request("/file")), "asked 5 times", "nobody listens");
    CHECK(told.count == 4);
    expect_nothing_stored("nobody listens");
}

static void a_server_that_keeps_failing_is_asked_five_times(void) {
    const http_route failing = {"/file", 503, NULL, "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    http_fixture *server = start_repeating_server(&failing, 1);
    answer result = get(pinned_request("/file"));
    CHECK(result.refusal.fix != NULL && strstr(result.refusal.fix, "later") != NULL);
    expect_refused(result, "answered HTTP 503, asked 5 times", "always failing");
    CHECK(told.count == 4);
    expect_requests(server, 5, "always failing");
    expect_nothing_stored("always failing");
}

static void what_asking_again_cannot_change_is_asked_for_once(void) {
    static const int STATUSES[] = {400, 403, 404, 408, 410, 501, 505};
    for (size_t index = 0; index < sizeof STATUSES / sizeof STATUSES[0]; index++) {
        const http_route route = {"/file", STATUSES[index], NULL, "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
        char status[32];
        snprintf(status, sizeof status, "answered HTTP %d", STATUSES[index]);
        http_fixture *server = start_repeating_server(&route, 1);
        expect_refused(get(pinned_request("/file")), status, status);
        expect_requests(server, 1, status);
    }
    const http_route other = {"/file", 200, NULL, "other", 5, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    http_fixture *server = start_repeating_server(&other, 1);
    expect_refused(get(pinned_request("/file")), "has SHA-256", "a wrong digest");
    expect_requests(server, 1, "a wrong digest");
    CHECK(told.count == 0);
    expect_nothing_stored("asked once");
}

static void the_wait_a_server_asks_for_is_kept(void) {
    const http_route routes[] = {
        {"/file", 429, "Retry-After: 1\r\n", "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 1},
        {"/file", 200, NULL, body, BODY_LENGTH, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0},
    };
    http_fixture *server = start_repeating_server(routes, 2);
    double started = runtime_clock_milliseconds();
    expect_stored_body(get(pinned_request("/file")), "Retry-After");
    CHECK(runtime_clock_milliseconds() - started >= 950);
    CHECK(told.count == 1 && told.longest_seconds == 1);
    expect_requests(server, 2, "Retry-After");
    remove_destination();
}

static void a_wait_past_the_time_of_the_call_is_not_begun(void) {
    const http_route route = {"/file", 503, "Retry-After: 30\r\n", "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    http_fixture *server = start_repeating_server(&route, 1);
    cJSON *request = pinned_request("/file");
    cJSON_AddNumberToObject(request, "timeoutSeconds", 5);
    double started = runtime_clock_milliseconds();
    answer result = get(request);
    CHECK(runtime_clock_milliseconds() - started < 4000);
    CHECK(result.refusal.fix != NULL && strstr(result.refusal.fix, "30 seconds") != NULL);
    expect_refused(result, "answered HTTP 503", "a long wait");
    CHECK(told.count == 0);
    expect_requests(server, 1, "a long wait");
}

static void a_wait_past_a_day_is_told_as_later(void) {
    static const char *const HEADERS[] = {"Retry-After: 86401\r\n", "Retry-After: 99999999999999999999999999\r\n"};
    for (size_t index = 0; index < sizeof HEADERS / sizeof HEADERS[0]; index++) {
        const http_route route = {"/file", 503, HEADERS[index], "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
        http_fixture *server = start_repeating_server(&route, 1);
        answer result = get(pinned_request("/file"));
        check_text(result.refusal.fix, "the server is busy: try again later", HEADERS[index]);
        expect_refused(result, "answered HTTP 503", HEADERS[index]);
        expect_requests(server, 1, HEADERS[index]);
    }
}

static void expect_refused_of_many(const char *url, download_cancel *stop, runtime_failing_servers *servers,
                                   const char *expected) {
    const runtime_fetch_definition *fetch = runtime_fetch_definition_of();
    runtime_fetch_get_argument argument = SPISOR_INIT(runtime_fetch_get_argument);
    runtime_fetch_get_answer answered = SPISOR_INIT(runtime_fetch_get_answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    argument.url = url;
    argument.destination = destination;
    CHECK(runtime_fetch_one_of_many(&argument, stop, servers, &answered, &refusal) == SPISOR_REFUSED);
    if (refusal.detail == NULL || strstr(refusal.detail, expected) == NULL) {
        fprintf(stderr, "expected a refusal with %s, got %s\n", expected, refusal.detail == NULL ? "(none)" : refusal.detail);
        check_failures++;
    }
    fetch->release_answer(fetch->context, &answered);
    fetch->release_refusal(fetch->context, &refusal);
}

static void a_server_that_used_up_its_tries_is_asked_once_for_each_further_file(void) {
    const http_route routes[] = {
        {"/file", 503, NULL, "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0},
        {"/other", 503, NULL, "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0},
    };
    runtime_failing_servers servers = {0};
    char file[128];
    char other[128];
    http_fixture *server = start_repeating_server(routes, 2);
    snprintf(file, sizeof file, "http://127.0.0.1:%u/file", (unsigned)http_fixture_port(server));
    snprintf(other, sizeof other, "http://127.0.0.1:%u/other", (unsigned)http_fixture_port(server));
    expect_refused_of_many(file, NULL, &servers, "asked 5 times");
    expect_refused_of_many(other, NULL, &servers, "/other answered HTTP 503");
    CHECK(told.count == 4);
    CHECK(runtime_is_failing_server(&servers, other) && !runtime_is_failing_server(&servers, "http://127.0.0.2/file"));
    expect_requests(server, 6, "one server, two files");
}

static void a_server_that_answers_again_has_its_tries_back(void) {
    const http_route routes[] = {
        {"/file", 503, NULL, "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0},
        {"/absent", 404, NULL, "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0},
    };
    runtime_failing_servers servers = {0};
    char file[128];
    char absent[128];
    http_fixture *server = start_repeating_server(routes, 2);
    snprintf(file, sizeof file, "http://127.0.0.1:%u/file", (unsigned)http_fixture_port(server));
    snprintf(absent, sizeof absent, "http://127.0.0.1:%u/absent", (unsigned)http_fixture_port(server));
    expect_refused_of_many(file, NULL, &servers, "asked 5 times");
    expect_refused_of_many(absent, NULL, &servers, "answered HTTP 404");
    CHECK(!runtime_is_failing_server(&servers, file));
    expect_refused_of_many(file, NULL, &servers, "asked 5 times");
    expect_requests(server, 11, "a server that answered in between");
}

static void stop_soon(void *stop) {
    runtime_pause_milliseconds(300);
    download_cancel_stop(stop);
}

static void a_stop_ends_the_wait_before_a_file_is_asked_for_again(void) {
    const http_route failing = {"/file", 503, "Retry-After: 20\r\n", "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 0, 0};
    runtime_failing_servers servers = {0};
    download_cancel *stop = download_cancel_create();
    runtime_thread stopper;
    char url[128];
    http_fixture *server = start_repeating_server(&failing, 1);
    snprintf(url, sizeof url, "http://127.0.0.1:%u/file", (unsigned)http_fixture_port(server));
    double started = runtime_clock_milliseconds();
    CHECK(stop != NULL && runtime_thread_start(&stopper, stop_soon, stop));
    expect_refused_of_many(url, stop, &servers, "was stopped");
    CHECK(runtime_clock_milliseconds() - started < 5000);
    runtime_thread_join(&stopper);
    expect_refused_of_many(url, stop, &servers, "was stopped");
    CHECK(!runtime_is_failing_server(&servers, url));
    download_cancel_release(stop);
    expect_requests(server, 1, "stopped");
}

static void every_request_shares_the_time_of_the_call(void) {
    const http_route route = {"/file", 503, NULL, "", 0, HTTP_ROUTE_BODY_LENGTH, NULL, NULL, 400, 0};
    http_fixture *server = start_repeating_server(&route, 1);
    cJSON *request = pinned_request("/file");
    cJSON_AddNumberToObject(request, "timeoutSeconds", 1);
    double started = runtime_clock_milliseconds();
    expect_refused(get(request), "asked ", "one deadline");
    CHECK(runtime_clock_milliseconds() - started < 1900);
    spisor_memory_release(http_fixture_stop(server));
    expect_nothing_stored("one deadline");
}

static double wait_for(const char *retry_after, unsigned requests, double now) {
    download_answer failed;
    char value[64];
    char *values[1] = {value};
    memset(&failed, 0, sizeof failed);
    snprintf(value, sizeof value, "%s", retry_after == NULL ? "" : retry_after);
    failed.header_values = values;
    failed.header_count = retry_after == NULL ? 0 : 1;
    return runtime_fetch_wait_before_repeat(&failed, requests, now);
}

static void pauses_grow_and_retry_after_is_read_as_seconds_or_a_date(void) {
    static const double BEFORE_THE_DATE = 1445412480000.0 - 20000.0;
    runtime_fetch_use_first_pause(0);
    CHECK(wait_for(NULL, 1, 0) == 1000 && wait_for(NULL, 2, 0) == 2000);
    CHECK(wait_for(NULL, 3, 0) == 4000 && wait_for(NULL, 4, 0) == 8000);
    CHECK(wait_for("20", 1, 0) == 20000 && wait_for("0", 2, 0) == 2000);
    CHECK(wait_for("Wed, 21 Oct 2015 07:28:00 GMT", 1, BEFORE_THE_DATE) == 20000);
    CHECK(wait_for("Wed, 21 Oct 2015 07:28:00 GMT", 1, BEFORE_THE_DATE + 60000) == 1000);
    CHECK(wait_for("-5", 1, 0) == 1000 && wait_for("soon", 1, 0) == 1000 && wait_for("5 minutes", 1, 0) == 1000);
    CHECK(wait_for("99999999999999999999999999", 1, 0) > 86400000.0);
}

static void run_what_is_asked_again(void) {
    runtime_fetch_tell_waits(hear_wait);
    runtime_fetch_use_first_pause(10);
    a_server_that_fails_for_a_moment_is_asked_again();
    a_connection_cut_mid_body_is_made_again();
    a_refused_connection_is_tried_again_and_then_refused();
    a_server_that_keeps_failing_is_asked_five_times();
    what_asking_again_cannot_change_is_asked_for_once();
    the_wait_a_server_asks_for_is_kept();
    a_wait_past_the_time_of_the_call_is_not_begun();
    a_wait_past_a_day_is_told_as_later();
    a_server_that_used_up_its_tries_is_asked_once_for_each_further_file();
    a_server_that_answers_again_has_its_tries_back();
    a_stop_ends_the_wait_before_a_file_is_asked_for_again();
    every_request_shares_the_time_of_the_call();
    pauses_grow_and_retry_after_is_read_as_seconds_or_a_date();
    runtime_fetch_tell_waits(NULL);
}

int main(void) {
#if !defined(_WIN32)
    clear_proxy_environment();
#endif
    prepare_body();
    start_scratch();
    download_allow_plain_http(1);
    runtime_fetch_use_first_pause(10);
    run_against_the_server();
    run_what_is_asked_again();
    a_redirect_loop_is_refused();
    a_stop_ends_a_fetch_a_server_holds_up();
    a_file_url_is_copied_through_the_same_verification();
    something_planted_at_the_staging_name_is_never_written_through();
    a_file_url_that_cannot_be_read_is_refused();
    a_file_url_with_an_encoded_separator_is_refused();
    a_file_url_naming_a_host_is_refused();
    CHECK(runtime_remove_tree(scratch) == SPISOR_OK);
    return check_summary("fetch_test");
}
