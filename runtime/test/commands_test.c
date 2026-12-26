#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#include <wchar.h>
#include <windows.h>
#define CURRENT_PROCESS_ID _getpid()
#define PATH_LIST_SEPARATOR ";"
#define SHIM_FILE_COUNT 2
#define PROGRAM_SUFFIX ".exe"
#define RUNTIME_ON_WINDOWS 1
#else
#include <sys/wait.h>
#include <unistd.h>
#define CURRENT_PROCESS_ID getpid()
#define PATH_LIST_SEPARATOR ":"
#define SHIM_FILE_COUNT 1
#define PROGRAM_SUFFIX ""
#define RUNTIME_ON_WINDOWS 0
#endif

#include "changes.h"
#include "spisor/allocation.h"
#include "changes_call.h"
#include "check.h"
#include "commands_call.h"
#include "definition_fixture.h"
#include "commands.h"
#include "directory_tree.h"
#include "registry.h"
#include "host_provenance.h"
#include "registry_call.h"
#include "scratch_directory.h"
#include "spisor/file.h"
#include "tree_snapshot.h"
#include "cJSON.h"
#include "path_entries_place.h"

typedef struct scratch {
    char directory[1024];
    char home[1100];
    char state[1100];
    char shims[1200];
    char programs[1100];
    char targets[1100];
    char entries[1100];
} scratch;

typedef commands_result answer;

static void fresh_scratch(scratch *place, const char *label) {
    static int sequence = 0;
    snprintf(place->directory, sizeof place->directory, RUNTIME_SCRATCH_PATH "/commands-%d-%d-%s",
             (int)CURRENT_PROCESS_ID, sequence++, label);
    snprintf(place->home, sizeof place->home, "%s/home", place->directory);
    snprintf(place->state, sizeof place->state, "%s/state", place->directory);
    snprintf(place->shims, sizeof place->shims, "%s/bin", place->state);
    snprintf(place->programs, sizeof place->programs, "%s/programs", place->directory);
    snprintf(place->targets, sizeof place->targets, "%s/targets", place->directory);
    start_empty_directory(place->directory);
    CHECK(spisor_make_directories(place->home) == SPISOR_OK);
    CHECK(spisor_make_directories(place->state) == SPISOR_OK);
    CHECK(spisor_make_directories(place->programs) == SPISOR_OK);
    CHECK(spisor_make_directories(place->targets) == SPISOR_OK);
    make_path_entries_place(place->directory, place->entries, sizeof place->entries);
    char profile[1200];
    snprintf(profile, sizeof profile, "%s/.profile", place->home);
    CHECK(spisor_replace_file(profile, (const uint8_t *)"# profile\n", 10) == SPISOR_OK);
}

static answer call(commands_operation operation, cJSON *request) {
    return commands_call(operation, request);
}

static void report(const char *what, const answer *result) {
    fprintf(stderr, "%s: status %d %s\n", what, (int)result->status, result->detail);
}

static cJSON *host_request(const scratch *place, const char *host) {
    cJSON *request = cJSON_CreateObject();
    cJSON *places = cJSON_AddObjectToObject(request, "places");
    cJSON_AddStringToObject(places, "state", place->state);
    cJSON_AddStringToObject(request, "host", host);
    return request;
}

static void register_host(const scratch *place, const char *id, int requires_command) {
    cJSON *request = host_request(place, id);
    cJSON_DeleteItemFromObject(request, "host");
    cJSON *registration = cJSON_AddObjectToObject(request, "registration");
    cJSON_AddStringToObject(registration, "id", id);
    cJSON_AddStringToObject(registration, "kind", "host");
    cJSON_AddStringToObject(registration, "version", "1.0.0");
    cJSON_AddStringToObject(registration, "home", place->directory);
    add_host_provenance(registration, "npm", "1.0.0", place->directory);
    cJSON_AddBoolToObject(registration, "requiresCommand", requires_command);
    registry_result result = registry_call(REGISTRY_REGISTER, request);
    CHECK(result.status == SPISOR_OK);
    cJSON_Delete(result.tree);
}

static void add_environment(cJSON *request, const scratch *place, const char *search) {
    cJSON *environment = cJSON_AddObjectToObject(request, "environment");
    cJSON_AddStringToObject(environment, "PATH", search);
    cJSON_AddStringToObject(environment, "SPISOR_PATH_ENTRIES", place->entries);
#ifdef _WIN32
    cJSON_AddStringToObject(environment, "PATHEXT", ".COM;.EXE");
#endif
}

static void default_search(const scratch *place, char *search, size_t size) {
    snprintf(search, size, "%s" PATH_LIST_SEPARATOR "%s", place->programs, place->shims);
}

static void target_path(const scratch *place, const char *program, char *path, size_t size) {
    snprintf(path, size, "%s/%s" PROGRAM_SUFFIX, place->targets, program);
}

static cJSON *targeted_request(const scratch *place, const char *host, const char *search, const char *name,
                               const char *target) {
    cJSON *request = host_request(place, host);
    add_environment(request, place, search);
    cJSON_AddStringToObject(request, "home", place->home);
    cJSON_AddStringToObject(request, "name", name);
    cJSON_AddStringToObject(request, "target", target);
    return request;
}

static cJSON *naming_request(const scratch *place, const char *host, const char *search, const char *name,
                             const char *program) {
    char target[1300];
    target_path(place, program, target, sizeof target);
    return targeted_request(place, host, search, name, target);
}

/** The name answered, "" when none, or NULL when the call fails; freed. */
static char *answered_name(answer result, const char *what) {
    char *assigned = NULL;
    if (result.status == SPISOR_OK) {
        const char *text = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(result.tree, "name"));
        assigned = text == NULL ? spisor_memory_allocate_zeroed(1, 1) : spisor_memory_allocate(strlen(text) + 1);
        if (assigned != NULL && text != NULL) {
            memcpy(assigned, text, strlen(text) + 1);
        }
    } else {
        report(what, &result);
    }
    cJSON_Delete(result.tree);
    return assigned;
}

static char *requested_on(const scratch *place, const char *host, const char *search, const char *name,
                          const char *program) {
    return answered_name(call(COMMANDS_REQUEST, naming_request(place, host, search, name, program)),
                         "request");
}

static int requests(const scratch *place, const char *host, const char *name, const char *expected) {
    char search[2500];
    default_search(place, search, sizeof search);
    char *assigned = requested_on(place, host, search, name, "tool");
    int same = check_text(assigned, expected, name);
    spisor_memory_release(assigned);
    return same;
}

static answer rename_command(const scratch *place, const char *host, const char *from, const char *to) {
    char search[2500];
    default_search(place, search, sizeof search);
    cJSON *request = host_request(place, host);
    add_environment(request, place, search);
    cJSON_AddStringToObject(request, "from", from);
    cJSON_AddStringToObject(request, "to", to);
    return call(COMMANDS_RENAME, request);
}

static answer delete_command(const scratch *place, const char *host, const char *name) {
    cJSON *request = host_request(place, host);
    cJSON_AddStringToObject(request, "name", name);
    return call(COMMANDS_DELETE, request);
}

static answer add_program(const scratch *place, const char *host, const char *name, const char *program) {
    char search[2500];
    default_search(place, search, sizeof search);
    return call(COMMANDS_ADD, naming_request(place, host, search, name, program));
}

static answer add_command(const scratch *place, const char *host, const char *name) {
    return add_program(place, host, name, "tool");
}

static int succeeds(answer result, const char *what) {
    int succeeded = result.status == SPISOR_OK;
    if (!succeeded) {
        report(what, &result);
    }
    cJSON_Delete(result.tree);
    return succeeded;
}

/** Whether a call answered `expected` with a refusal, released either way. */
static int is_refused_as(answer result, spisor_status expected, const char *what) {
    int refused = result.status == expected && result.detail[0] != '\0' && result.fix[0] != '\0';
    if (!refused) {
        report(what, &result);
    }
    cJSON_Delete(result.tree);
    return refused;
}

/** Whether the call was REFUSED for what the machine holds. */
static int is_refused(answer result, const char *what) {
    return is_refused_as(result, SPISOR_REFUSED, what);
}

/** Whether the call was refused as the caller's mistake. */
static int is_malformed(answer result, const char *what) {
    return is_refused_as(result, SPISOR_MALFORMED, what);
}

static int is_refused_saying(answer result, const char *text, const char *what) {
    int said = strstr(result.detail, text) != NULL;
    return is_refused(result, what) && said;
}

static int is_malformed_saying(answer result, const char *text, const char *what) {
    int said = strstr(result.detail, text) != NULL;
    return is_malformed(result, what) && said;
}

/** The file a shim is run by: <name>.exe on Windows, beside its <name>.shim, and <name> on POSIX. */
static void shim_file(const scratch *place, const char *name, char *path, size_t size) {
    snprintf(path, size, "%s/%s" PROGRAM_SUFFIX, place->shims, name);
}

static void shim_part(const scratch *place, const char *name, size_t index, char *path, size_t size) {
    if (index == 0) {
        shim_file(place, name, path, size);
    } else {
        snprintf(path, size, "%s/%s.shim", place->shims, name);
    }
}

static int shim_parts_present(const scratch *place, const char *name) {
    int present = 0;
    for (size_t index = 0; index < SHIM_FILE_COUNT; index++) {
        char path[1400];
        shim_part(place, name, index, path, sizeof path);
        present += runtime_probe_entry(path) == RUNTIME_ENTRY_OTHER;
    }
    return present;
}

static int has_shim(const scratch *place, const char *name) {
    return shim_parts_present(place, name) == SHIM_FILE_COUNT;
}

static int lacks_shim(const scratch *place, const char *name) {
    return shim_parts_present(place, name) == 0;
}

/** Every byte of every file of the shim of name, freed. */
static char *shim_bytes(const scratch *place, const char *name) {
    size_t used = 0;
    char *all = spisor_memory_allocate_zeroed(1, 1);
    for (size_t index = 0; index < SHIM_FILE_COUNT && all != NULL; index++) {
        char path[1400];
        shim_part(place, name, index, path, sizeof path);
        size_t length = 0;
        uint8_t *bytes = spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
        char *grown = bytes == NULL ? NULL : spisor_memory_reallocate(all, used + length + 1);
        if (grown != NULL) {
            memcpy(grown + used, bytes, length);
            used += length;
            grown[used] = '\0';
            all = grown;
        }
        spisor_memory_release(bytes);
    }
    return all;
}

static cJSON *loaded(const scratch *place, const char *host) {
    cJSON *registration = NULL;
    CHECK(runtime_registry_load(place->state, host, &registration) == RUNTIME_REGISTRY_OK);
    return registration;
}

/** Whether host's entry for requested is exactly name, owner and state. */
static int entry_is(const scratch *place, const char *host, const char *requested, const char *name, const char *owner,
                    const char *state) {
    cJSON *registration = loaded(place, host);
    int matches = 0;
    int count = 0;
    const cJSON *entry;
    cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(registration, "commands")) {
        const char *entry_requested = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "requested"));
        if (entry_requested == NULL || strcmp(entry_requested, requested) != 0) {
            continue;
        }
        count++;
        matches = strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "name")), name) == 0 &&
                  strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "owner")), owner) == 0 &&
                  strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "state")), state) == 0;
    }
    if (count != 1 || !matches) {
        char *text = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(registration, "commands"));
        fprintf(stderr, "%s: expected one entry for %s as %s/%s/%s, got %s\n", host, requested, name, owner, state,
                text == NULL ? "" : text);
        spisor_memory_release(text);
        check_failures++;
    }
    cJSON_Delete(registration);
    return count == 1 && matches;
}

/** Whether host has exactly one entry the user added under name, which no host requested, in state. */
static int user_entry_is(const scratch *place, const char *host, const char *name, const char *state) {
    cJSON *registration = loaded(place, host);
    int count = 0;
    const cJSON *entry;
    cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(registration, "commands")) {
        const char *entry_name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "name"));
        const char *entry_state = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "state"));
        const char *owner = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "owner"));
        count += cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(entry, "requested")) && entry_name != NULL &&
                 strcmp(entry_name, name) == 0 && owner != NULL && strcmp(owner, "user") == 0 &&
                 entry_state != NULL && strcmp(entry_state, state) == 0;
    }
    if (count != 1) {
        char *text = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(registration, "commands"));
        fprintf(stderr, "%s: expected one user-added entry %s %s, got %s\n", host, name, state,
                text == NULL ? "" : text);
        spisor_memory_release(text);
        check_failures++;
    }
    cJSON_Delete(registration);
    return count == 1;
}

static int reverse_host(const scratch *place, const char *host) {
    changes_result result = changes_reverse_call(place->state, host);
    int clean = result.status == SPISOR_OK &&
                cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(result.tree, "drifted")) == 0;
    if (!clean) {
        fprintf(stderr, "reverse: status %d %s\n", (int)result.status, result.detail);
    }
    cJSON_Delete(result.tree);
    return clean;
}

static void write_program(const char *path, const char *content, int executable) {
    CHECK(runtime_create_new_file(path, (const uint8_t *)content, strlen(content), executable) == RUNTIME_ENTRY_DONE);
}

static void place_program_on_path(const scratch *place, const char *name, int executable) {
    char path[1300];
#ifdef _WIN32
    (void)executable;
    snprintf(path, sizeof path, "%s/%s.exe", place->programs, name);
#else
    snprintf(path, sizeof path, "%s/%s", place->programs, name);
#endif
    write_program(path, "program\n", executable);
}

static int is_held_on_path(const cJSON *environment, const char *shims, const char *name) {
    int out_of_memory = 1;
    char *holder = runtime_command_holder_on_path(environment, shims, name, &out_of_memory);
    int held = holder != NULL && !out_of_memory;
    spisor_memory_release(holder);
    return held;
}

/** Has link lead to folder: a junction on Windows, which any user may make, elsewhere a symbolic link. */
static void link_folder(const char *folder, const char *link) {
    char command[3000];
#ifdef _WIN32
    snprintf(command, sizeof command, "mklink /J \"%s\" \"%s\" >NUL", link, folder);
    for (char *at = strchr(command, '"'); *at != '\0'; at++) {
        *at = *at == '/' ? '\\' : *at;
    }
#else
    snprintf(command, sizeof command, "ln -s '%s' '%s'", folder, link);
#endif
    CHECK(system(command) == 0);
}

/** The shims' folder is spisor's own however the PATH spells it, so what stands in it is no other program. */
static void a_command_reached_through_a_link_is_no_other_program(void) {
    scratch place;
    char link[1300];
    fresh_scratch(&place, "linked-shims");
    register_host(&place, "alpha", 0);
    CHECK(requests(&place, "alpha", "oc", "oc"));
    snprintf(link, sizeof link, "%s-link", place.programs);
    link_folder(place.shims, link);
    cJSON *environment = cJSON_CreateObject();
    cJSON_AddStringToObject(environment, "PATH", link);
    CHECK(!is_held_on_path(environment, place.shims, "oc"));
    cJSON_Delete(environment);
    CHECK(reverse_host(&place, "alpha"));
}

/** Whether host's request for name is refused saying `holder` holds it, leaving host no shim and no entry of it. */
static int is_left_out(const scratch *place, const char *host, const char *name, const char *holder) {
    char search[2500];
    default_search(place, search, sizeof search);
    answer result = call(COMMANDS_REQUEST, naming_request(place, host, search, name, "tool"));
    int said = strstr(result.detail, name) != NULL && strstr(result.detail, holder) != NULL;
    if (!said) {
        fprintf(stderr, "%s was left out saying: %s\n", name, result.detail);
    }
    cJSON *registration = loaded(place, host);
    int kept_out = cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(registration, "commands")) == 0;
    cJSON_Delete(registration);
    return is_refused(result, "a held name") && said && kept_out;
}

static void a_name_another_host_holds_is_left_out_and_said(void) {
    scratch place;
    fresh_scratch(&place, "held");
    register_host(&place, "alpha", 0);
    register_host(&place, "beta", 0);
    CHECK(requests(&place, "alpha", "oc", "oc"));
    CHECK(is_left_out(&place, "beta", "oc", "another command"));
    CHECK(requests(&place, "alpha", "oc", "oc"));
    CHECK(entry_is(&place, "alpha", "oc", "oc", "host", "active"));
    CHECK(has_shim(&place, "oc") && lacks_shim(&place, "oc2"));
    CHECK(succeeds(delete_command(&place, "alpha", "oc"), "delete"));
    CHECK(requests(&place, "beta", "oc", "oc"));
    CHECK(reverse_host(&place, "alpha"));
    CHECK(reverse_host(&place, "beta"));
}

/** The program's path as a refusal names it, in the system's own separators. */
static void program_path(const scratch *place, const char *name, char *path, size_t size) {
    snprintf(path, size, "%s/%s" PROGRAM_SUFFIX, place->programs, name);
    for (char *at = path; RUNTIME_ON_WINDOWS && *at != '\0'; at++) {
        *at = *at == '/' ? '\\' : *at;
    }
}

static void a_program_on_path_is_never_shadowed(void) {
    scratch place;
    char program[1300];
    fresh_scratch(&place, "on-path");
    register_host(&place, "alpha", 1);
    place_program_on_path(&place, "cc", 1);
    program_path(&place, "cc", program, sizeof program);
    CHECK(is_left_out(&place, "alpha", "cc", program));
    CHECK(lacks_shim(&place, "cc") && lacks_shim(&place, "cc2"));
#ifndef _WIN32
    place_program_on_path(&place, "ld", 0);
    CHECK(requests(&place, "alpha", "ld", "ld"));
#else
    cJSON *environment = cJSON_CreateObject();
    char search[1400];
    snprintf(search, sizeof search, "\"%s\"", place.programs);
    cJSON_AddStringToObject(environment, "Path", search);
    CHECK(is_held_on_path(environment, place.shims, "cc"));
    CHECK(is_held_on_path(environment, place.shims, "cc.exe"));
    CHECK(!is_held_on_path(environment, place.shims, "ld"));
    cJSON_Delete(environment);
#endif
    CHECK(reverse_host(&place, "alpha"));
}

static answer take_over(const scratch *place, const char *host, const char *name) {
    char search[2500];
    default_search(place, search, sizeof search);
    cJSON *request = naming_request(place, host, search, name, "tool");
    cJSON_AddTrueToObject(request, "takeOver");
    return call(COMMANDS_REQUEST, request);
}

static int is_program(const char *path) {
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    uint8_t *bytes = spisor_read_file_reporting(path, &length, &outcome);
    int same = bytes != NULL && length == 8 && memcmp(bytes, "program\n", 8) == 0;
    spisor_memory_release(bytes);
    return same;
}

/**
 * A name the user approved is taken over: on POSIX by standing first on the PATH, the program untouched, on Windows,
 * where the shims come last, by moving the program aside, and the removal of the host puts it back.
 */
static void a_name_the_user_approved_is_taken_over_and_given_back(void) {
    scratch place;
    char program[1300];
    char aside[1400];
    fresh_scratch(&place, "take-over");
    register_host(&place, "alpha", 0);
    place_program_on_path(&place, "cc", 1);
    program_path(&place, "cc", program, sizeof program);
    snprintf(aside, sizeof aside, "%s.before-spisor", program);
    char *assigned = answered_name(take_over(&place, "alpha", "cc"), "take over");
    CHECK(check_text(assigned, "cc", "the name taken over"));
    spisor_memory_release(assigned);
    CHECK(has_shim(&place, "cc"));
    CHECK(is_program(RUNTIME_ON_WINDOWS ? aside : program));
    CHECK(!RUNTIME_ON_WINDOWS || runtime_probe_entry(program) == RUNTIME_ENTRY_MISSING);
    CHECK(requests(&place, "alpha", "cc", "cc"));
    CHECK(reverse_host(&place, "alpha"));
    CHECK(is_program(program) && runtime_probe_entry(aside) == RUNTIME_ENTRY_MISSING);
}

#ifdef _WIN32
static void place_file(const char *folder, const char *name) {
    char path[1400];
    snprintf(path, sizeof path, "%s/%s", folder, name);
    write_program(path, "program\n", 0);
}

static int is_there(const char *folder, const char *name) {
    char path[1400];
    snprintf(path, sizeof path, "%s/%s", folder, name);
    return runtime_probe_entry(path) == RUNTIME_ENTRY_OTHER;
}

/** The take-over as a user's environment has it, whose PATHEXT names .CMD, which npm's programs end in. */
static answer take_over_on(const scratch *place, const char *search, const char *name) {
    cJSON *request = naming_request(place, "alpha", search, name, "tool");
    cJSON *environment = cJSON_GetObjectItemCaseSensitive(request, "environment");
    cJSON_ReplaceItemInObjectCaseSensitive(environment, "PATHEXT", cJSON_CreateString(".COM;.EXE;.BAT;.CMD"));
    cJSON_AddTrueToObject(request, "takeOver");
    return call(COMMANDS_REQUEST, request);
}

/** What is moved is what the user was told of: each form of the program before the shims, and nothing behind them. */
static void only_what_stands_before_the_shims_is_moved(void) {
    scratch place;
    char search[4000];
    char behind[1300];
    fresh_scratch(&place, "take-over-ahead");
    register_host(&place, "alpha", 0);
    snprintf(behind, sizeof behind, "%s-behind", place.programs);
    CHECK(runtime_create_directory(behind) == RUNTIME_ENTRY_DONE);
    place_file(place.programs, "cc");
    place_file(place.programs, "cc.cmd");
    place_file(place.programs, "cc.ps1");
    place_file(place.programs, "ccx.exe");
    place_file(behind, "cc.exe");
    snprintf(search, sizeof search, "%s;%s;%s", place.programs, place.shims, behind);
    cJSON *environment = cJSON_CreateObject();
    cJSON_AddStringToObject(environment, "Path", search);
    cJSON *files = runtime_command_files_ahead(environment, place.shims, "cc");
    CHECK(cJSON_GetArraySize(files) == 3);
    CHECK(strstr(cJSON_GetArrayItem(files, 0)->valuestring, "cc.cmd") != NULL);
    cJSON_Delete(files);
    cJSON_Delete(environment);
    CHECK(succeeds(take_over_on(&place, search, "cc"), "take over"));
    CHECK(!is_there(place.programs, "cc") && !is_there(place.programs, "cc.cmd") && !is_there(place.programs, "cc.ps1"));
    CHECK(is_there(place.programs, "ccx.exe") && is_there(behind, "cc.exe"));
    CHECK(reverse_host(&place, "alpha"));
    CHECK(is_there(place.programs, "cc") && is_there(place.programs, "cc.cmd") && is_there(place.programs, "cc.ps1"));
}

/** folder spelled another way: number 0 with doubled separators, 1 with a slash behind, 2 large, 3 through a link. */
static void spell(const scratch *place, int number, char *spelled, size_t size) {
    const char *folder = place->programs;
    size_t used = 0;
    if (number == 3) {
        snprintf(spelled, size, "%s-link", folder);
        link_folder(folder, spelled);
        return;
    }
    for (const char *at = folder; *at != '\0' && used + 4 < size; at++) {
        int is_separator = *at == '/' || *at == '\\';
        spelled[used++] = number == 2 && *at >= 'a' && *at <= 'z' ? (char)(*at - 'a' + 'A') : is_separator ? '\\' : *at;
        if (number == 0 && is_separator) {
            spelled[used++] = '\\';
        }
    }
    snprintf(spelled + used, size - used, "%s", number == 1 ? "/" : "");
}

/** A folder the PATH names twice holds each file once, which is moved once and comes back. */
static void a_folder_the_path_names_twice_is_cleared_once(int number) {
    scratch place;
    char label[32];
    char spelled[2600];
    char search[6000];
    snprintf(label, sizeof label, "take-over-twice-%d", number);
    fresh_scratch(&place, label);
    register_host(&place, "alpha", 0);
    place_file(place.programs, "cc.cmd");
    spell(&place, number, spelled, sizeof spelled);
    snprintf(search, sizeof search, "%s;%s;%s", spelled, place.programs, place.shims);
    CHECK(succeeds(take_over_on(&place, search, "cc"), label));
    CHECK(!is_there(place.programs, "cc.cmd") && has_shim(&place, "cc"));
    CHECK(reverse_host(&place, "alpha"));
    CHECK(is_there(place.programs, "cc.cmd"));
}

/** Whether file, in folder, holds content. */
static int holds(const char *folder, const char *file, const char *content) {
    char path[1400];
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    snprintf(path, sizeof path, "%s/%s", folder, file);
    uint8_t *bytes = spisor_read_file_reporting(path, &length, &outcome);
    int same = bytes != NULL && length == strlen(content) && memcmp(bytes, content, length) == 0;
    spisor_memory_release(bytes);
    return same;
}

static void take_after_writing(const scratch *place, const char *search, const char *content) {
    char path[1400];
    snprintf(path, sizeof path, "%s/cc.cmd", place->programs);
    write_program(path, content, 0);
    CHECK(succeeds(take_over_on(place, search, "cc"), "take over"));
    CHECK(!is_there(place->programs, "cc.cmd") && has_shim(place, "cc"));
}

/** Removes the host, whose answer names each file it left. */
static void expect_the_newer_ones_named(const scratch *place) {
    changes_result removed = changes_reverse_call(place->state, "alpha");
    const cJSON *drifted = cJSON_GetObjectItemCaseSensitive(removed.tree, "drifted");
    CHECK(removed.status == SPISOR_OK && cJSON_GetArraySize(drifted) == 2);
    char *told = cJSON_PrintUnformatted(drifted);
    CHECK(told != NULL && strstr(told, "cc.cmd.before-spisor-2") != NULL &&
          strstr(told, "cc.cmd.before-spisor-3") != NULL);
    cJSON_free(told);
    cJSON_Delete(removed.tree);
}

/** Every file moved is the user's: the first comes back with the host's removal, and the newer ones stay and are named. */
static void every_file_a_name_was_taken_from_is_kept(void) {
    scratch place;
    char search[2500];
    fresh_scratch(&place, "take-over-every");
    register_host(&place, "alpha", 0);
    default_search(&place, search, sizeof search);
    take_after_writing(&place, search, "first\n");
    take_after_writing(&place, search, "second\n");
    take_after_writing(&place, search, "third\n");
    expect_the_newer_ones_named(&place);
    CHECK(holds(place.programs, "cc.cmd", "first\n"));
    CHECK(holds(place.programs, "cc.cmd.before-spisor-2", "second\n"));
    CHECK(holds(place.programs, "cc.cmd.before-spisor-3", "third\n"));
}

/** What an earlier install left aside is never written over. */
static void a_file_kept_before_is_left_as_it_is(void) {
    scratch place;
    char search[2500];
    char kept[1400];
    fresh_scratch(&place, "take-over-left");
    register_host(&place, "alpha", 0);
    default_search(&place, search, sizeof search);
    snprintf(kept, sizeof kept, "%s/cc.cmd.before-spisor", place.programs);
    write_program(kept, "left\n", 0);
    take_after_writing(&place, search, "first\n");
    CHECK(reverse_host(&place, "alpha"));
    CHECK(holds(place.programs, "cc.cmd", "first\n") && holds(place.programs, "cc.cmd.before-spisor", "left\n"));
}

/** A program that writes its file again answers the name again, until it is taken once more. */
static void a_name_its_old_program_took_back_is_taken_again(void) {
    scratch place;
    char search[2500];
    char path[1400];
    fresh_scratch(&place, "take-over-again");
    register_host(&place, "alpha", 0);
    default_search(&place, search, sizeof search);
    place_file(place.programs, "cc.cmd");
    CHECK(succeeds(take_over_on(&place, search, "cc"), "take over"));
    snprintf(path, sizeof path, "%s/cc.cmd", place.programs);
    write_program(path, "newer\n", 0);
    CHECK(requests(&place, "alpha", "cc", "cc"));
    CHECK(is_there(place.programs, "cc.cmd"));
    CHECK(succeeds(take_over_on(&place, search, "cc"), "take over again"));
    CHECK(!is_there(place.programs, "cc.cmd") && has_shim(&place, "cc"));
}
#endif

static void a_command_of_another_host_is_never_taken_over(void) {
    scratch place;
    fresh_scratch(&place, "take-over-host");
    register_host(&place, "alpha", 0);
    register_host(&place, "beta", 0);
    CHECK(requests(&place, "alpha", "oc", "oc"));
    CHECK(is_refused(take_over(&place, "beta", "oc"), "another host's command"));
    CHECK(entry_is(&place, "alpha", "oc", "oc", "host", "active"));
    CHECK(reverse_host(&place, "alpha"));
}

static void a_user_rename_survives_the_next_request(void) {
    scratch place;
    fresh_scratch(&place, "rename");
    register_host(&place, "alpha", 1);
    CHECK(requests(&place, "alpha", "cc", "cc"));
    CHECK(succeeds(rename_command(&place, "alpha", "cc", "claude"), "rename"));
    CHECK(lacks_shim(&place, "cc") && has_shim(&place, "claude"));
    CHECK(requests(&place, "alpha", "cc", "claude"));
    CHECK(entry_is(&place, "alpha", "cc", "claude", "user", "active"));
    CHECK(lacks_shim(&place, "cc") && has_shim(&place, "claude"));
    CHECK(reverse_host(&place, "alpha"));
    CHECK(lacks_shim(&place, "claude"));
}

static void a_user_delete_is_not_undone_by_the_next_request(void) {
    scratch place;
    fresh_scratch(&place, "delete");
    register_host(&place, "alpha", 0);
    CHECK(requests(&place, "alpha", "oc", "oc"));
    CHECK(succeeds(delete_command(&place, "alpha", "oc"), "delete"));
    CHECK(lacks_shim(&place, "oc"));
    CHECK(requests(&place, "alpha", "oc", ""));
    CHECK(lacks_shim(&place, "oc"));
    CHECK(entry_is(&place, "alpha", "oc", "oc", "user", "deleted"));
    CHECK(reverse_host(&place, "alpha"));
}

static void a_command_the_user_added_is_never_taken_by_a_host(void) {
    scratch place;
    fresh_scratch(&place, "user-added");
    register_host(&place, "alpha", 0);
    CHECK(requests(&place, "alpha", "cc", "cc"));
    CHECK(succeeds(delete_command(&place, "alpha", "cc"), "delete"));
    CHECK(succeeds(add_program(&place, "alpha", "cc", "mine"), "add the user's own cc"));
    char *before = shim_bytes(&place, "cc");
    CHECK(requests(&place, "alpha", "cc", ""));
    char *after = shim_bytes(&place, "cc");
    CHECK(before != NULL && before[0] != '\0' && check_text(after, before, "the user's shim after the request"));
    CHECK(entry_is(&place, "alpha", "cc", "cc", "user", "deleted"));
    CHECK(user_entry_is(&place, "alpha", "cc", "active"));
    spisor_memory_release(before);
    spisor_memory_release(after);
    CHECK(reverse_host(&place, "alpha"));
}

static void a_required_host_keeps_its_last_command(void) {
    scratch place;
    fresh_scratch(&place, "required");
    register_host(&place, "alpha", 1);
    CHECK(requests(&place, "alpha", "cc", "cc"));
    CHECK(is_refused(delete_command(&place, "alpha", "cc"), "delete the last command"));
    CHECK(has_shim(&place, "cc"));
    CHECK(succeeds(rename_command(&place, "alpha", "cc", "cl"), "rename the last command"));
    CHECK(is_refused(delete_command(&place, "alpha", "cl"), "delete the renamed last command"));
    CHECK(succeeds(add_command(&place, "alpha", "extra"), "add"));
    CHECK(user_entry_is(&place, "alpha", "extra", "active"));
    CHECK(succeeds(delete_command(&place, "alpha", "cl"), "delete one of two"));
    CHECK(is_refused(delete_command(&place, "alpha", "extra"), "delete the last added command"));
    CHECK(has_shim(&place, "extra") && lacks_shim(&place, "cl"));
    CHECK(reverse_host(&place, "alpha"));
}

static void rename_and_add_refuse_a_held_name(void) {
    scratch place;
    fresh_scratch(&place, "held");
    register_host(&place, "alpha", 0);
    register_host(&place, "beta", 0);
    place_program_on_path(&place, "cc", 1);
    CHECK(requests(&place, "alpha", "oc", "oc"));
    CHECK(requests(&place, "beta", "bc", "bc"));
    CHECK(is_refused(rename_command(&place, "alpha", "oc", "bc"), "rename onto another host's command"));
    CHECK(is_refused(rename_command(&place, "alpha", "oc", "cc"), "rename onto a program on PATH"));
    CHECK(is_refused(add_command(&place, "alpha", "bc"), "add another host's command"));
    CHECK(is_refused(add_command(&place, "alpha", "cc"), "add a program on PATH"));
    CHECK(is_refused(rename_command(&place, "alpha", "nothing", "free"), "rename a command the host lacks"));
    CHECK(is_malformed(add_command(&place, "alpha", "../escape"), "add a name that is not a file name"));
    CHECK(entry_is(&place, "alpha", "oc", "oc", "host", "active"));
    CHECK(has_shim(&place, "oc") && has_shim(&place, "bc") && lacks_shim(&place, "cc"));
    CHECK(reverse_host(&place, "alpha"));
    CHECK(reverse_host(&place, "beta"));
}

static cJSON *without_path(cJSON *request, const char *shape) {
    cJSON_DeleteItemFromObjectCaseSensitive(request, "environment");
    if (strcmp(shape, "no environment") == 0) {
        return request;
    }
    cJSON *environment = cJSON_AddObjectToObject(request, "environment");
    if (strcmp(shape, "a PATH that is not text") == 0) {
        cJSON_AddNumberToObject(environment, "PATH", 1);
    }
    cJSON_AddStringToObject(environment, "SHELL", "/bin/sh");
    return request;
}

static void a_call_without_a_path_is_refused_and_changes_nothing(void) {
    static const char *const shapes[] = {"no environment", "no PATH", "a PATH that is not text"};
    scratch place;
    fresh_scratch(&place, "no-path");
    register_host(&place, "alpha", 0);
    CHECK(requests(&place, "alpha", "oc", "oc"));
    for (size_t index = 0; index < sizeof shapes / sizeof shapes[0]; index++) {
        char search[2500];
        default_search(&place, search, sizeof search);
        CHECK(is_malformed_saying(
            call(COMMANDS_REQUEST, without_path(naming_request(&place, "alpha", search, "cc", "tool"), shapes[index])),
            "no PATH", shapes[index]));
        CHECK(is_malformed_saying(
            call(COMMANDS_ADD, without_path(naming_request(&place, "alpha", search, "ad", "tool"), shapes[index])),
            "no PATH", shapes[index]));
        cJSON *rename = host_request(&place, "alpha");
        cJSON_AddStringToObject(rename, "from", "oc");
        cJSON_AddStringToObject(rename, "to", "rn");
        CHECK(is_malformed_saying(call(COMMANDS_RENAME, without_path(rename, shapes[index])), "no PATH",
                                  shapes[index]));
    }
    CHECK(lacks_shim(&place, "cc") && lacks_shim(&place, "ad") && lacks_shim(&place, "rn"));
    CHECK(has_shim(&place, "oc"));
    CHECK(entry_is(&place, "alpha", "oc", "oc", "host", "active"));
    CHECK(reverse_host(&place, "alpha"));
}

static void a_variable_without_a_value_is_refused_by_every_operation(void) {
    runtime_variable unnamed[] = {{"PATH", NULL}};
    scratch place;
    fresh_scratch(&place, "environment-variable");
    register_host(&place, "alpha", 0);
    const runtime_commands_definition *commands = runtime_commands_definition_of();
    runtime_command_argument argument = SPISOR_INIT(runtime_command_argument);
    runtime_commands_rename_argument rename = SPISOR_INIT(runtime_commands_rename_argument);
    runtime_command_answer answer = SPISOR_INIT(runtime_command_answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    char target[1300];
    target_path(&place, "tool", target, sizeof target);
    argument.state = place.state;
    argument.host = "alpha";
    argument.home = place.home;
    argument.name = "cc";
    argument.target = target;
    argument.environment = unnamed;
    argument.environment_count = 1;
    check_refused(commands->request(commands->context, &argument, &answer, &refusal), SPISOR_MALFORMED, &refusal,
                  "environment variable", "request");
    commands->release_refusal(commands->context, &refusal);
    check_refused(commands->add(commands->context, &argument, &answer, &refusal), SPISOR_MALFORMED, &refusal,
                  "environment variable", "add");
    commands->release_refusal(commands->context, &refusal);
    rename.state = place.state;
    rename.host = "alpha";
    rename.from = "oc";
    rename.to = "rn";
    rename.environment = unnamed;
    rename.environment_count = 1;
    check_refused(commands->rename(commands->context, &rename, &answer, &refusal), SPISOR_MALFORMED, &refusal,
                  "environment variable", "rename");
    commands->release_refusal(commands->context, &refusal);
    CHECK(answer.storage == NULL);
    CHECK(runtime_probe_entry(place.shims) == RUNTIME_ENTRY_MISSING);
}

#ifdef _WIN32
static const char *const odd_directory = "J\xc3\xbcrgen's tools";

static size_t append_wide(wchar_t *line, size_t used, size_t size, wchar_t character) {
    if (used + 1 < size) {
        line[used++] = character;
        line[used] = L'\0';
    }
    return used;
}

/** Appends argument quoted as CommandLineToArgvW reads it back: backslashes doubled before a quote. */
static size_t append_quoted(wchar_t *line, size_t used, size_t size, const char *argument) {
    wchar_t wide[2048];
    MultiByteToWideChar(CP_UTF8, 0, argument, -1, wide, 2048);
    used = append_wide(line, used, size, L'"');
    size_t backslashes = 0;
    for (const wchar_t *cursor = wide; *cursor != L'\0'; cursor++) {
        if (*cursor == L'\\') {
            backslashes++;
            continue;
        }
        size_t repeat = *cursor == L'"' ? 2 * backslashes + 1 : backslashes;
        for (size_t index = 0; index < repeat; index++) {
            used = append_wide(line, used, size, L'\\');
        }
        backslashes = 0;
        used = append_wide(line, used, size, *cursor);
    }
    for (size_t index = 0; index < 2 * backslashes; index++) {
        used = append_wide(line, used, size, L'\\');
    }
    return append_wide(line, used, size, L'"');
}

/** Runs program with arguments, as a terminal would, and answers its exit code, or -1 when it did not start. */
static int run_program(const char *program, const char *const *arguments, size_t count) {
    wchar_t line[8192];
    line[0] = L'\0';
    size_t used = append_quoted(line, 0, 8192, program);
    for (size_t index = 0; index < count; index++) {
        used = append_wide(line, used, 8192, L' ');
        used = append_quoted(line, used, 8192, arguments[index]);
    }
    STARTUPINFOW startup;
    PROCESS_INFORMATION process;
    ZeroMemory(&startup, sizeof startup);
    startup.cb = sizeof startup;
    if (!CreateProcessW(NULL, line, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process)) {
        return -1;
    }
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return (int)code;
}
#else
static const char *const odd_directory = "it's $HOME dir";

static int run_program(const char *program, const char *const *arguments, size_t count) {
    char *values[16];
    values[0] = (char *)program;
    for (size_t index = 0; index < count && index < 14; index++) {
        values[index + 1] = (char *)arguments[index];
    }
    values[count + 1] = NULL;
    pid_t child = fork();
    if (child == 0) {
        execv(program, values);
        _exit(126);
    }
    int status = 0;
    if (child < 0 || waitpid(child, &status, 0) != child) {
        return -1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}
#endif

/** Copies the probe program to directory under the scratch targets and fills target with its path. */
static void place_probe(const scratch *place, const char *directory, char *target, size_t size) {
    char folder[1300];
    snprintf(folder, sizeof folder, "%s/%s", place->targets, directory);
    CHECK(spisor_make_directories(folder) == SPISOR_OK);
    snprintf(target, size, "%s/probe" PROGRAM_SUFFIX, folder);
    size_t length = 0;
    uint8_t *bytes = spisor_read_file_reporting(RUNTIME_PROBE_PATH, &length,
                                                &(spisor_read_outcome){SPISOR_READ_FAILED});
    CHECK(bytes != NULL);
    CHECK(bytes != NULL && runtime_create_new_file(target, bytes, length, 1) == RUNTIME_ENTRY_DONE);
    spisor_memory_release(bytes);
}

static char *request_target(const scratch *place, const char *host, const char *name, const char *target) {
    char search[2500];
    default_search(place, search, sizeof search);
    return answered_name(call(COMMANDS_REQUEST, targeted_request(place, host, search, name, target)),
                         "request");
}

static const char *const awkward_arguments = "one\ntwo words\nsay \"hi\"\nit's $x\n";

/** Runs the shim of name with awkward arguments, asking the probe to exit with exit_code. */
static int shim_passes_through(const scratch *place, const char *name, const char *exit_code) {
    char shim[1400];
    char output[1400];
    shim_file(place, name, shim, sizeof shim);
    snprintf(output, sizeof output, "%s/%s-%s.out", place->targets, name, exit_code);
    const char *const arguments[] = {output, exit_code, "one", "two words", "say \"hi\"", "it's $x"};
    int code = run_program(shim, arguments, 6);
    size_t length = 0;
    char *received = (char *)spisor_read_file_reporting(output, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    int passed = code == atoi(exit_code) && check_text(received, awkward_arguments, "arguments the target received");
    if (code != atoi(exit_code)) {
        fprintf(stderr, "the shim %s exited %d, expected %s\n", name, code, exit_code);
    }
    spisor_memory_release(received);
    return passed;
}

static void the_shim_runs_its_target_with_the_arguments_and_exit_code(void) {
    scratch place;
    fresh_scratch(&place, "runs");
    register_host(&place, "alpha", 1);
    char target[1400];
    char moved[1400];
    place_probe(&place, odd_directory, target, sizeof target);
    place_probe(&place, "moved elsewhere", moved, sizeof moved);
    char *assigned = request_target(&place, "alpha", "cc", target);
    CHECK(check_text(assigned, "cc", "the first request"));
    spisor_memory_release(assigned);
    CHECK(shim_passes_through(&place, "cc", "7"));
    assigned = request_target(&place, "alpha", "cc", moved);
    CHECK(check_text(assigned, "cc", "the request after the target moved"));
    spisor_memory_release(assigned);
    CHECK(shim_passes_through(&place, "cc", "0"));
    CHECK(succeeds(rename_command(&place, "alpha", "cc", "renamed"), "rename"));
    CHECK(shim_passes_through(&place, "renamed", "3"));
    CHECK(reverse_host(&place, "alpha"));
}

static cJSON *with_arguments(cJSON *request, const char *const *arguments, size_t count) {
    cJSON *list = cJSON_AddArrayToObject(request, "arguments");
    for (size_t index = 0; index < count; index++) {
        cJSON_AddItemToArray(list, cJSON_CreateString(arguments[index]));
    }
    return request;
}

static cJSON *argued_request(const scratch *place, const char *host, const char *name, const char *target,
                             const char *const *arguments, size_t count) {
    char search[2500];
    default_search(place, search, sizeof search);
    return with_arguments(targeted_request(place, host, search, name, target), arguments, count);
}

static char *request_argued(const scratch *place, const char *host, const char *name, const char *target,
                            const char *const *arguments, size_t count) {
    return answered_name(call(COMMANDS_REQUEST, argued_request(place, host, name, target, arguments, count)),
                         "request with arguments");
}

static void output_path(const scratch *place, const char *label, char *output, size_t size) {
    snprintf(output, size, "%s/%s.out", place->targets, label);
}

/** Runs the shim of name with the caller's arguments and checks what the probe wrote and its exit code. */
static int shim_delivers(const scratch *place, const char *name, const char *output, const char *const *callers,
                         size_t count, int exit_code, const char *expected) {
    char shim[1400];
    shim_file(place, name, shim, sizeof shim);
    int code = run_program(shim, callers, count);
    size_t length = 0;
    char *received = (char *)spisor_read_file_reporting(output, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    int delivered = code == exit_code && check_text(received, expected, "the arguments the target received");
    if (code != exit_code) {
        fprintf(stderr, "the shim %s exited %d, expected %d\n", name, code, exit_code);
    }
    spisor_memory_release(received);
    return delivered;
}

static const char *const caller_arguments[] = {"caller words", "end\\", "q\\\"uote"};
#define CALLER_ARGUMENT_COUNT 3
#define CALLER_LINES "caller words\nend\\\nq\\\"uote\n"

static void fixed_arguments_reach_the_target_exactly_through_the_shim(void) {
    scratch place;
    fresh_scratch(&place, "fixed-arguments");
    register_host(&place, "alpha", 1);
    char target[1400];
    char output[1400];
    place_probe(&place, odd_directory, target, sizeof target);
    output_path(&place, "fixed", output, sizeof output);
    const char *const fixed[] = {output,         "4",  "two words", "say \"hi\"", "back\\slash", "trailing\\",
                                 "two\\\\\"both", "",   "it's $HOME `x`", "J\xc3\xbcrgen"};
    const char *const expected = "two words\nsay \"hi\"\nback\\slash\ntrailing\\\ntwo\\\\\"both\n\nit's $HOME `x`\n"
                                 "J\xc3\xbcrgen\n" CALLER_LINES;
    char *assigned = request_argued(&place, "alpha", "cc", target, fixed, 10);
    CHECK(check_text(assigned, "cc", "the request with fixed arguments"));
    spisor_memory_release(assigned);
    CHECK(shim_delivers(&place, "cc", output, caller_arguments, CALLER_ARGUMENT_COUNT, 4, expected));
    CHECK(succeeds(rename_command(&place, "alpha", "cc", "renamed"), "rename"));
    CHECK(shim_delivers(&place, "renamed", output, caller_arguments, CALLER_ARGUMENT_COUNT, 4, expected));
    CHECK(succeeds(call(COMMANDS_ADD, argued_request(&place, "alpha", "mine", target, fixed, 10)), "add"));
    CHECK(shim_delivers(&place, "mine", output, caller_arguments, CALLER_ARGUMENT_COUNT, 4, expected));
    CHECK(reverse_host(&place, "alpha"));
}

#ifdef _WIN32
#define AWAY_MILLISECONDS 300

typedef struct absence {
    wchar_t path[1400];
    wchar_t away[1408];
} absence;

static DWORD WINAPI bring_back_after_a_moment(LPVOID given) {
    absence *gone = given;
    Sleep(AWAY_MILLISECONDS);
    return MoveFileExW(gone->away, gone->path, 0) != 0;
}

/** Takes the file at path away and has a thread, which answers 1, bring it back a moment later. */
static HANDLE take_away_for_a_moment(const char *path, absence *gone) {
    MultiByteToWideChar(CP_UTF8, 0, path, -1, gone->path, 1400);
    swprintf(gone->away, 1408, L"%ls.away", gone->path);
    CHECK(MoveFileExW(gone->path, gone->away, 0) != 0);
    return CreateThread(NULL, 0, bring_back_after_a_moment, gone, 0, NULL);
}

static void expect_brought_back(HANDLE thread) {
    DWORD is_back = 0;
    WaitForSingleObject(thread, INFINITE);
    GetExitCodeThread(thread, &is_back);
    CloseHandle(thread);
    CHECK(is_back == 1);
}

/** A replace may take the program or the .shim file away for a moment, and a scanner may hold either. */
static void a_command_waits_a_moment_for_a_file_that_is_being_replaced(void) {
    scratch place;
    fresh_scratch(&place, "replaced");
    register_host(&place, "alpha", 1);
    char target[1400];
    char shim[1400];
    absence gone;
    place_probe(&place, "probe", target, sizeof target);
    char *assigned = request_target(&place, "alpha", "cc", target);
    CHECK(check_text(assigned, "cc", "the request"));
    spisor_memory_release(assigned);
    HANDLE thread = take_away_for_a_moment(target, &gone);
    CHECK(shim_passes_through(&place, "cc", "5"));
    expect_brought_back(thread);
    snprintf(shim, sizeof shim, "%s/cc.shim", place.shims);
    thread = take_away_for_a_moment(shim, &gone);
    CHECK(shim_passes_through(&place, "cc", "6"));
    expect_brought_back(thread);
    CHECK(reverse_host(&place, "alpha"));
}

static void a_command_whose_program_is_gone_says_so_in_the_end(void) {
    scratch place;
    fresh_scratch(&place, "gone");
    register_host(&place, "alpha", 1);
    char target[1400];
    char program[1400];
    place_probe(&place, "probe", target, sizeof target);
    char *assigned = request_target(&place, "alpha", "cc", target);
    CHECK(check_text(assigned, "cc", "the request"));
    spisor_memory_release(assigned);
    CHECK(remove(target) == 0);
    shim_file(&place, "cc", program, sizeof program);
    CHECK(run_program(program, caller_arguments, CALLER_ARGUMENT_COUNT) == 127);
    CHECK(reverse_host(&place, "alpha"));
}

static void a_shim_file_without_the_format_line_is_refused_by_the_launcher(void) {
    scratch place;
    fresh_scratch(&place, "old-shim");
    register_host(&place, "alpha", 1);
    char target[1400];
    char output[1400];
    place_probe(&place, "probe", target, sizeof target);
    output_path(&place, "old", output, sizeof output);
    const char *const fixed[] = {output, "0"};
    char *assigned = request_argued(&place, "alpha", "cc", target, fixed, 2);
    CHECK(check_text(assigned, "cc", "the request"));
    spisor_memory_release(assigned);
    char shim[1400];
    char line[1500];
    snprintf(shim, sizeof shim, "%s/cc.shim", place.shims);
    snprintf(line, sizeof line, "%s\n", target);
    CHECK(spisor_replace_file(shim, (const uint8_t *)line, strlen(line)) == SPISOR_OK);
    char program[1400];
    shim_file(&place, "cc", program, sizeof program);
    CHECK(run_program(program, caller_arguments, CALLER_ARGUMENT_COUNT) == 127);
    CHECK(runtime_probe_entry(output) == RUNTIME_ENTRY_MISSING);
    changes_result removed = changes_reverse_call(place.state, "alpha");
    const cJSON *drifted = cJSON_GetObjectItemCaseSensitive(removed.tree, "drifted");
    CHECK(removed.status == SPISOR_OK && cJSON_GetArraySize(drifted) == 2);
    CHECK(runtime_probe_entry(program) == RUNTIME_ENTRY_MISSING && runtime_probe_entry(shim) == RUNTIME_ENTRY_OTHER);
    cJSON_Delete(removed.tree);
}
#endif

static void a_defective_argument_is_refused_and_changes_nothing(void) {
    static const char *const defective[] = {"one\ntwo", "one\rtwo"};
    scratch place;
    fresh_scratch(&place, "defective-arguments");
    register_host(&place, "alpha", 0);
    char target[1400];
    target_path(&place, "tool", target, sizeof target);
    for (size_t index = 0; index < sizeof defective / sizeof defective[0]; index++) {
        CHECK(is_malformed_saying(call(COMMANDS_REQUEST, argued_request(&place, "alpha", "cc", target,
                                                                         &defective[index], 1)),
                                  "line break", defective[index]));
        CHECK(is_malformed_saying(call(COMMANDS_ADD, argued_request(&place, "alpha", "ad", target,
                                                                     &defective[index], 1)),
                                  "line break", defective[index]));
    }
    CHECK(lacks_shim(&place, "cc") && lacks_shim(&place, "ad"));
    CHECK(runtime_probe_entry(place.shims) == RUNTIME_ENTRY_MISSING);
    CHECK(reverse_host(&place, "alpha"));
}

static int file_record_count(const scratch *place, const char *host) {
    cJSON *registration = loaded(place, host);
    int count = 0;
    const cJSON *entry;
    cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(registration, "changes")) {
        const char *kind = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "kind"));
        count += kind != NULL && strcmp(kind, "file") == 0;
    }
    cJSON_Delete(registration);
    return count;
}

/** state, the registry left out, and home: everything a host's commands may touch. */
static char *machine_snapshot(const scratch *place) {
    char *state = tree_snapshot(place->state, "/hosts");
    char *home = tree_snapshot(place->home, NULL);
    char *entries = tree_snapshot(place->entries, NULL);
    size_t size = strlen(state) + strlen(home) + strlen(entries) + 16;
    char *all = spisor_memory_allocate(size);
    snprintf(all, size, "%s\n--\n%s\n--\n%s", state, home, entries);
    spisor_memory_release(state);
    spisor_memory_release(home);
    spisor_memory_release(entries);
    return all;
}

static void a_rerequest_rewrites_the_held_command_and_reversal_restores_the_machine(void) {
    scratch place;
    fresh_scratch(&place, "rerequest");
    register_host(&place, "alpha", 1);
    char first[1400];
    char second[1400];
    char output[1400];
    place_probe(&place, "first version", first, sizeof first);
    place_probe(&place, "second version", second, sizeof second);
    char *before = machine_snapshot(&place);
    output_path(&place, "first", output, sizeof output);
    const char *const first_arguments[] = {output, "1", "first"};
    char *assigned = request_argued(&place, "alpha", "cc", first, first_arguments, 3);
    CHECK(check_text(assigned, "cc", "the first request"));
    spisor_memory_release(assigned);
    CHECK(shim_delivers(&place, "cc", output, caller_arguments, CALLER_ARGUMENT_COUNT, 1, "first\n" CALLER_LINES));
    int records = file_record_count(&place, "alpha");
    output_path(&place, "second", output, sizeof output);
    const char *const second_arguments[] = {output, "2", "second", "and more"};
    assigned = request_argued(&place, "alpha", "cc", second, second_arguments, 4);
    CHECK(check_text(assigned, "cc", "the request for the next version"));
    spisor_memory_release(assigned);
    CHECK(shim_delivers(&place, "cc", output, caller_arguments, CALLER_ARGUMENT_COUNT, 2,
                        "second\nand more\n" CALLER_LINES));
    CHECK(file_record_count(&place, "alpha") == records);
    CHECK(succeeds(rename_command(&place, "alpha", "cc", "claude"), "rename"));
    output_path(&place, "third", output, sizeof output);
    const char *const third_arguments[] = {output, "3"};
    assigned = request_argued(&place, "alpha", "cc", first, third_arguments, 2);
    CHECK(check_text(assigned, "claude", "the request after the user renamed it"));
    spisor_memory_release(assigned);
    CHECK(lacks_shim(&place, "cc"));
    CHECK(shim_delivers(&place, "claude", output, caller_arguments, CALLER_ARGUMENT_COUNT, 3, CALLER_LINES));
    CHECK(succeeds(add_command(&place, "alpha", "extra"), "add"));
    CHECK(succeeds(delete_command(&place, "alpha", "claude"), "delete"));
    assigned = request_argued(&place, "alpha", "cc", second, second_arguments, 4);
    CHECK(check_text(assigned, "", "the request after the user deleted it"));
    spisor_memory_release(assigned);
    CHECK(lacks_shim(&place, "cc") && lacks_shim(&place, "claude"));
    CHECK(reverse_host(&place, "alpha"));
    char *after = machine_snapshot(&place);
    CHECK(check_text(after, before, "the machine after the host's changes are reversed"));
    spisor_memory_release(before);
    spisor_memory_release(after);
}

static int path_entry_count(const scratch *place, const char *host) {
    cJSON *registration = loaded(place, host);
    int count = 0;
    const cJSON *entry;
    cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(registration, "changes")) {
        const char *kind = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "kind"));
        count += kind != NULL && strcmp(kind, "path-entry") == 0;
    }
    cJSON_Delete(registration);
    return count;
}

#ifdef _WIN32
#define ENVIRONMENT_KEY L"Environment"
#define READ_FLAGS (RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND)

typedef struct registry_text {
    wchar_t text[8192];
    DWORD type;
    int present;
} registry_text;

static void read_user_path(registry_text *value) {
    DWORD size = sizeof value->text;
    value->type = 0;
    value->text[0] = L'\0';
    LSTATUS status =
        RegGetValueW(HKEY_CURRENT_USER, ENVIRONMENT_KEY, L"Path", READ_FLAGS, &value->type, value->text, &size);
    value->present = status == ERROR_SUCCESS;
}
#endif

static int shims_on_path(const scratch *place) {
    return path_entries_hold(place->entries, place->shims);
}

static void the_first_command_puts_the_shims_on_path_until_the_last_host_goes(void) {
    scratch place;
    fresh_scratch(&place, "path");
    register_host(&place, "alpha", 0);
    register_host(&place, "beta", 0);
    CHECK(!shims_on_path(&place));
    CHECK(requests(&place, "alpha", "oc", "oc"));
    CHECK(shims_on_path(&place));
    CHECK(path_entry_count(&place, "alpha") == 1);
    CHECK(requests(&place, "alpha", "od", "od"));
    CHECK(requests(&place, "alpha", "oc", "oc"));
    CHECK(path_entry_count(&place, "alpha") == 1);
    CHECK(requests(&place, "beta", "bc", "bc"));
    CHECK(reverse_host(&place, "alpha"));
    CHECK(lacks_shim(&place, "oc") && lacks_shim(&place, "od") && has_shim(&place, "bc"));
    CHECK(shims_on_path(&place));
    CHECK(reverse_host(&place, "beta"));
    CHECK(!shims_on_path(&place));
    CHECK(runtime_probe_entry(place.shims) == RUNTIME_ENTRY_MISSING);
}

/** A request of name for host whose environment sets SPISOR_PATH_ENTRIES to entries, or leaves it unset for NULL. */
static cJSON *request_placed_at(const scratch *place, const char *host, const char *name, const char *entries) {
    char search[2500];
    default_search(place, search, sizeof search);
    cJSON *request = naming_request(place, host, search, name, "tool");
    cJSON *environment = cJSON_GetObjectItemCaseSensitive(request, "environment");
    cJSON_DeleteItemFromObjectCaseSensitive(environment, "SPISOR_PATH_ENTRIES");
    if (entries != NULL) {
        cJSON_AddStringToObject(environment, "SPISOR_PATH_ENTRIES", entries);
    }
    return request;
}

static int is_refused_for_the_place(answer result, spisor_status expected, const char *value, const char *what) {
    char named[1400];
    snprintf(named, sizeof named, "SPISOR_PATH_ENTRIES is \"%s\"", value);
    int said = strstr(result.detail, named) != NULL && strstr(result.fix, "an absolute existing folder") != NULL &&
               strstr(result.fix, "unset it") != NULL;
    if (!said) {
        fprintf(stderr, "%s: detail %s | fix %s\n", what, result.detail, result.fix);
    }
    return is_refused_as(result, expected, what) && said;
}

typedef struct unusable_place {
    const char *value;
    spisor_status refused_as;
} unusable_place;

static void a_place_variable_naming_no_usable_folder_is_refused_and_changes_nothing(void) {
    scratch place;
    fresh_scratch(&place, "unusable-place");
    register_host(&place, "alpha", 0);
    char missing[1300];
    char file[1300];
    snprintf(missing, sizeof missing, "%s/not-made", place.directory);
    snprintf(file, sizeof file, "%s/a-file", place.directory);
    CHECK(spisor_replace_file(file, (const uint8_t *)"x", 1) == SPISOR_OK);
    const unusable_place cases[] = {{"", SPISOR_MALFORMED},
                                     {"relative/entries", SPISOR_MALFORMED},
                                     {missing, SPISOR_REFUSED},
                                     {file, SPISOR_REFUSED}};
    char *before = machine_snapshot(&place);
    for (size_t index = 0; index < sizeof cases / sizeof cases[0]; index++) {
        const unusable_place *unusable = &cases[index];
        answer requested = call(COMMANDS_REQUEST, request_placed_at(&place, "alpha", "oc", unusable->value));
        CHECK(is_refused_for_the_place(requested, unusable->refused_as, unusable->value, "request"));
        answer added = call(COMMANDS_ADD, request_placed_at(&place, "alpha", "ad", unusable->value));
        CHECK(is_refused_for_the_place(added, unusable->refused_as, unusable->value, "add"));
    }
    char *after = machine_snapshot(&place);
    CHECK(check_text(after, before, "the machine after requests naming no usable place"));
    spisor_memory_release(before);
    spisor_memory_release(after);
    CHECK(runtime_probe_entry(place.shims) == RUNTIME_ENTRY_MISSING);
    CHECK(runtime_probe_entry(missing) == RUNTIME_ENTRY_MISSING);
    CHECK(path_entry_count(&place, "alpha") == 0);
    CHECK(reverse_host(&place, "alpha"));
}

static int placed_entry_count(const scratch *place, const char *host) {
    cJSON *registration = loaded(place, host);
    int count = 0;
    const cJSON *entry;
    cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(registration, "changes")) {
        const char *kind = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "kind"));
        count += kind != NULL && strcmp(kind, "path-entry") == 0 &&
                 cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "place")) != NULL;
    }
    cJSON_Delete(registration);
    return count;
}

static void a_state_kept_in_a_place_stays_there_when_a_call_does_not_name_it(void) {
    scratch place;
    fresh_scratch(&place, "kept-place");
    register_host(&place, "alpha", 0);
    register_host(&place, "beta", 0);
    char *home_before = tree_snapshot(place.home, NULL);
    CHECK(succeeds(call(COMMANDS_REQUEST, request_placed_at(&place, "alpha", "oc", place.entries)), "placed request"));
    CHECK(succeeds(call(COMMANDS_REQUEST, request_placed_at(&place, "alpha", "oc", NULL)), "the same, unplaced"));
    CHECK(succeeds(call(COMMANDS_REQUEST, request_placed_at(&place, "alpha", "od", NULL)), "another name, unplaced"));
    CHECK(succeeds(call(COMMANDS_ADD, request_placed_at(&place, "alpha", "ad", NULL)), "an add, unplaced"));
    CHECK(succeeds(call(COMMANDS_REQUEST, request_placed_at(&place, "beta", "bc", NULL)), "another host, unplaced"));
    CHECK(has_shim(&place, "oc") && has_shim(&place, "od") && has_shim(&place, "ad") && has_shim(&place, "bc"));
    CHECK(path_entry_count(&place, "alpha") == 1 && placed_entry_count(&place, "alpha") == 1);
    CHECK(path_entry_count(&place, "beta") == 1 && placed_entry_count(&place, "beta") == 1);
    CHECK(shims_on_path(&place));
    char *home_after = tree_snapshot(place.home, NULL);
    CHECK(check_text(home_after, home_before, "the home after unplaced calls in a placed state"));
    spisor_memory_release(home_before);
    spisor_memory_release(home_after);
    CHECK(reverse_host(&place, "alpha"));
    CHECK(shims_on_path(&place));
    CHECK(reverse_host(&place, "beta"));
    CHECK(!shims_on_path(&place));
}

#ifdef _WIN32
/** The runtime-launcher.exe beside this test, the source every Windows shim is copied from. */
static void launcher_beside_test(wchar_t *path, DWORD size) {
    DWORD length = GetModuleFileNameW(NULL, path, size);
    wchar_t *slash = length == 0 ? NULL : wcsrchr(path, L'\\');
    if (slash != NULL) {
        wcscpy_s(slash + 1, size - (DWORD)(slash + 1 - path), L"runtime-launcher.exe");
    }
}

static void a_rerequest_keeps_the_held_shim_while_its_source_cannot_be_read(void) {
    scratch place;
    fresh_scratch(&place, "unreadable-source");
    register_host(&place, "alpha", 0);
    CHECK(requests(&place, "alpha", "oc", "oc"));
    char *before = shim_bytes(&place, "oc");
    wchar_t launcher[MAX_PATH];
    launcher_beside_test(launcher, MAX_PATH);
    HANDLE held = CreateFileW(launcher, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(held != INVALID_HANDLE_VALUE);
    CHECK(requests(&place, "alpha", "oc", "oc"));
    CloseHandle(held);
    char *after = shim_bytes(&place, "oc");
    CHECK(before != NULL && after != NULL && strcmp(before, after) == 0);
    spisor_memory_release(after);
    spisor_memory_release(before);
    CHECK(reverse_host(&place, "alpha"));
}
#endif

#ifdef _WIN32
/** Writes the copies a replace sets aside beside the held shim oc.exe, as two updates of a running shim leave them. */
static void set_aside_beside(const scratch *place, char *first, char *second, size_t size) {
    char shim[1400];
    shim_file(place, "oc", shim, sizeof shim);
    snprintf(first, size, "%s.old", shim);
    snprintf(second, size, "%s.old-1", shim);
    write_program(first, "the image that ran", 1);
    write_program(second, "the image before it", 1);
}

static void a_rerequest_removes_what_a_replace_set_aside_for_a_running_image(void) {
    scratch place;
    fresh_scratch(&place, "set-aside");
    register_host(&place, "alpha", 0);
    CHECK(requests(&place, "alpha", "oc", "oc"));
    char first[1500];
    char second[1500];
    set_aside_beside(&place, first, second, sizeof first);
    CHECK(requests(&place, "alpha", "oc", "oc"));
    CHECK(runtime_probe_entry(first) == RUNTIME_ENTRY_MISSING && runtime_probe_entry(second) == RUNTIME_ENTRY_MISSING);
    CHECK(reverse_host(&place, "alpha"));
}

static void a_removal_takes_what_a_replace_set_aside_and_leaves_no_shims_folder(void) {
    scratch place;
    fresh_scratch(&place, "set-aside-removed");
    register_host(&place, "alpha", 0);
    CHECK(requests(&place, "alpha", "oc", "oc"));
    char first[1500];
    char second[1500];
    set_aside_beside(&place, first, second, sizeof first);
    CHECK(reverse_host(&place, "alpha"));
    CHECK(runtime_probe_entry(place.shims) == RUNTIME_ENTRY_MISSING);
}

static void a_rerequest_reports_a_shim_source_that_is_gone(void) {
    scratch place;
    fresh_scratch(&place, "source-gone");
    register_host(&place, "alpha", 0);
    CHECK(requests(&place, "alpha", "oc", "oc"));
    wchar_t launcher[MAX_PATH];
    launcher_beside_test(launcher, MAX_PATH);
    wchar_t away[MAX_PATH + 8];
    swprintf(away, MAX_PATH + 8, L"%ls.away", launcher);
    CHECK(MoveFileExW(launcher, away, 0) != 0);
    char search[2500];
    default_search(&place, search, sizeof search);
    answer result = call(COMMANDS_REQUEST, naming_request(&place, "alpha", search, "oc", "tool"));
    MoveFileExW(away, launcher, 0);
    CHECK(is_refused_saying(result, "cannot be read", "a gone source"));
    CHECK(reverse_host(&place, "alpha"));
}
#endif

static void a_rerequest_never_touches_a_user_s_old_copy_of_a_file_that_is_no_executable(void) {
    scratch place;
    fresh_scratch(&place, "user-old");
    register_host(&place, "alpha", 0);
    CHECK(requests(&place, "alpha", "oc", "oc"));
    char part[1400];
    shim_part(&place, "oc", SHIM_FILE_COUNT - 1, part, sizeof part);
    char users[1500];
    snprintf(users, sizeof users, "%s.old", part);
    write_program(users, "the user's own copy", 0);
    CHECK(requests(&place, "alpha", "oc", "oc"));
    CHECK(runtime_probe_entry(users) == RUNTIME_ENTRY_OTHER);
    CHECK(runtime_remove_file_entry(users) == RUNTIME_ENTRY_DONE);
    CHECK(reverse_host(&place, "alpha"));
}

#if !defined(_WIN32)
static void a_link_in_the_place_of_a_shim_is_refused_and_left(void) {
    scratch place;
    char shim[1400];
    char users[1400];
    fresh_scratch(&place, "linked-shim");
    register_host(&place, "alpha", 0);
    CHECK(requests(&place, "alpha", "oc", "oc"));
    shim_file(&place, "oc", shim, sizeof shim);
    snprintf(users, sizeof users, "%s/users-own", place.targets);
    write_program(users, "the user's own program", 1);
    CHECK(remove(shim) == 0 && symlink(users, shim) == 0);
    char search[2500];
    default_search(&place, search, sizeof search);
    answer result = call(COMMANDS_REQUEST, naming_request(&place, "alpha", search, "oc", "another-tool"));
    CHECK(is_refused_saying(result, "link", "a link in its place"));
    char *text = (char *)spisor_read_file_reporting(users, &(size_t){0}, &(spisor_read_outcome){SPISOR_READ_FAILED});
    CHECK(text != NULL && strcmp(text, "the user's own program") == 0);
    spisor_memory_release(text);
    char target[64] = "";
    CHECK(readlink(shim, target, sizeof target) > 0);
    CHECK(remove(shim) == 0);
}
#endif

int main(void) {
#ifdef _WIN32
    registry_text real_before;
    read_user_path(&real_before);
#endif
    a_name_another_host_holds_is_left_out_and_said();
    a_program_on_path_is_never_shadowed();
    a_name_the_user_approved_is_taken_over_and_given_back();
    a_command_reached_through_a_link_is_no_other_program();
#ifdef _WIN32
    only_what_stands_before_the_shims_is_moved();
    every_file_a_name_was_taken_from_is_kept();
    for (int number = 0; number < 4; number++) {
        a_folder_the_path_names_twice_is_cleared_once(number);
    }
    a_file_kept_before_is_left_as_it_is();
    a_name_its_old_program_took_back_is_taken_again();
#endif
    a_command_of_another_host_is_never_taken_over();
    a_user_rename_survives_the_next_request();
    a_user_delete_is_not_undone_by_the_next_request();
    a_command_the_user_added_is_never_taken_by_a_host();
    a_required_host_keeps_its_last_command();
    rename_and_add_refuse_a_held_name();
    a_call_without_a_path_is_refused_and_changes_nothing();
    a_variable_without_a_value_is_refused_by_every_operation();
    the_shim_runs_its_target_with_the_arguments_and_exit_code();
    fixed_arguments_reach_the_target_exactly_through_the_shim();
#ifdef _WIN32
    a_shim_file_without_the_format_line_is_refused_by_the_launcher();
    a_command_waits_a_moment_for_a_file_that_is_being_replaced();
    a_command_whose_program_is_gone_says_so_in_the_end();
#endif
    a_defective_argument_is_refused_and_changes_nothing();
    a_rerequest_rewrites_the_held_command_and_reversal_restores_the_machine();
    the_first_command_puts_the_shims_on_path_until_the_last_host_goes();
    a_place_variable_naming_no_usable_folder_is_refused_and_changes_nothing();
    a_state_kept_in_a_place_stays_there_when_a_call_does_not_name_it();
    a_rerequest_never_touches_a_user_s_old_copy_of_a_file_that_is_no_executable();
#if !defined(_WIN32)
    a_link_in_the_place_of_a_shim_is_refused_and_left();
#endif
#ifdef _WIN32
    a_rerequest_removes_what_a_replace_set_aside_for_a_running_image();
    a_removal_takes_what_a_replace_set_aside_and_leaves_no_shims_folder();
    a_rerequest_reports_a_shim_source_that_is_gone();
    a_rerequest_keeps_the_held_shim_while_its_source_cannot_be_read();
    registry_text real_after;
    read_user_path(&real_after);
    CHECK(real_before.present == real_after.present && real_before.type == real_after.type &&
          wcscmp(real_before.text, real_after.text) == 0);
#endif
    return check_summary("commands_test");
}
