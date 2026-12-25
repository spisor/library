#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#include <sys/stat.h>
#endif

#include <string.h>

#include "check.h"
#include "directory_tree.h"
#include "scratch_directory.h"
#include "session_entry.h"
#include "spisor/allocation.h"
#include "spisor/file.h"

/** @file The secret of a session: drawn once, another for the next session, and never one a file only seems to hold. */

#define PLACE RUNTIME_SCRATCH_PATH "/session-entry"
#define LOADER "acme-loader"
#define ENTRY PLACE "/wire/" LOADER ".entry"

static char *read_entry(void) {
    int out_of_memory = 0;
    char *secret = runtime_read_entry(PLACE, LOADER, &out_of_memory);
    CHECK(!out_of_memory);
    return secret;
}

static void a_secret_is_drawn_once_and_anew_for_the_next_session(void) {
    cJSON *refusal = NULL;
    start_empty_directory(PLACE);
    CHECK(read_entry() == NULL);
    CHECK(runtime_renew_entry(PLACE, LOADER, &refusal) && read_entry() == NULL);
    CHECK(runtime_make_entry(PLACE, LOADER, &refusal));
    char *first = read_entry();
    CHECK(runtime_make_entry(PLACE, LOADER, &refusal));
    char *same = read_entry();
    CHECK(runtime_renew_entry(PLACE, LOADER, &refusal));
    char *next = read_entry();
    CHECK(refusal == NULL && first != NULL && same != NULL && next != NULL);
    if (first != NULL && same != NULL && next != NULL) {
        CHECK(strlen(first) == RUNTIME_ENTRY_DIGITS && strcmp(first, same) == 0 && strcmp(first, next) != 0);
    }
    runtime_free_entry(first);
    runtime_free_entry(same);
    runtime_free_entry(next);
}

/** A window left over from a session is known by the secret it still asks with, for the last few sessions. */
static void the_secrets_of_the_last_sessions_are_kept_until_the_host_goes(void) {
    cJSON *refusal = NULL;
    runtime_earlier_entries earlier;
    char *ended = NULL;
    start_empty_directory(PLACE);
    CHECK(runtime_read_earlier_entries(PLACE, LOADER, &earlier) && earlier.count == 0);
    CHECK(runtime_make_entry(PLACE, LOADER, &refusal));
    for (int session = 0; session < RUNTIME_EARLIER_ENTRIES + 2; session++) {
        runtime_free_entry(ended);
        ended = read_entry();
        CHECK(runtime_renew_entry(PLACE, LOADER, &refusal) && refusal == NULL);
    }
    CHECK(runtime_read_earlier_entries(PLACE, LOADER, &earlier) && earlier.count == RUNTIME_EARLIER_ENTRIES);
    check_text(earlier.secrets[0], ended == NULL ? "none" : ended, "the latest comes first");
    runtime_free_entry(ended);
    CHECK(runtime_remove_entries(PLACE, LOADER, &refusal) && refusal == NULL && read_entry() == NULL);
    CHECK(runtime_read_earlier_entries(PLACE, LOADER, &earlier) && earlier.count == 0);
    CHECK(spisor_probe_file(ENTRY) == SPISOR_FILE_MISSING && runtime_remove_entries(PLACE, LOADER, &refusal));
}

static void only_the_user_may_read_it(void) {
#if !defined(_WIN32)
    struct stat folder;
    struct stat file;
    CHECK(stat(PLACE "/wire", &folder) == 0 && (folder.st_mode & 0777) == 0700);
    CHECK(stat(ENTRY, &file) == 0 && (file.st_mode & 0777) == 0600);
#endif
}

/** A file cut short lets nobody in: it reads as none, and a front door starting then draws another. */
static void a_file_of_another_shape_holds_no_secret(void) {
    static const char *const CONTENTS[] = {"", "0123", "../../../../../../../../../../../../../../../../../../../../../../../../"};
    for (size_t index = 0; index < sizeof CONTENTS / sizeof *CONTENTS; index++) {
        cJSON *refusal = NULL;
        CHECK(spisor_replace_file(ENTRY, (const uint8_t *)CONTENTS[index], strlen(CONTENTS[index])) == SPISOR_OK);
        CHECK(read_entry() == NULL);
        CHECK(runtime_make_entry(PLACE, LOADER, &refusal) && refusal == NULL);
        char *drawn = read_entry();
        CHECK(drawn != NULL);
        runtime_free_entry(drawn);
    }
}

static void one_that_cannot_be_kept_is_refused_without_it(void) {
    cJSON *refusal = NULL;
    start_empty_directory(PLACE);
    CHECK(spisor_replace_file(PLACE "/wire", (const uint8_t *)"x", 1) == SPISOR_OK);
    CHECK(!runtime_make_entry(PLACE, LOADER, &refusal) && refusal != NULL);
    cJSON_Delete(refusal);
    refusal = NULL;
    CHECK(!runtime_make_entry(PLACE, "../elsewhere", &refusal));
    cJSON_Delete(refusal);
}

static void an_address_holds_it_as_the_first_part_of_its_path(void) {
    char *address = runtime_address_with_entry("http://127.0.0.1:1", "ab");
    check_text(address, "http://127.0.0.1:1/ab", "the address");
    runtime_free_entry(address);
}

int main(void) {
    a_secret_is_drawn_once_and_anew_for_the_next_session();
    only_the_user_may_read_it();
    a_file_of_another_shape_holds_no_secret();
    one_that_cannot_be_kept_is_refused_without_it();
    the_secrets_of_the_last_sessions_are_kept_until_the_host_goes();
    an_address_holds_it_as_the_first_part_of_its_path();
    return check_summary("session_entry_test");
}
