#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#include <windows.h>
#define CURRENT_PROCESS_ID _getpid()
#else
#include <pthread.h>
#include <unistd.h>
#define CURRENT_PROCESS_ID getpid()
#endif

#include "check.h"
#include "spisor/allocation.h"
#include "host_provenance.h"
#include "scratch_directory.h"
#include "directory_tree.h"
#include "links.h"
#include "registry.h"
#include "registry_call.h"
#include "spisor/file.h"
#include "cJSON.h"
#include "json_members.h"

#ifdef _WIN32
#define FIXTURE_HOME "C:/home/claude"
#define NEWER_HOME "C:/home/claude-two"
#else
#define FIXTURE_HOME "/home/claude"
#define NEWER_HOME "/home/claude-two"
#endif

typedef struct scratch {
    char directory[1024];
    char state[1100];
    char cache[1100];
} scratch;

typedef registry_result answer;

static void fresh_scratch(scratch *place, const char *label) {
    static int sequence = 0;
    snprintf(place->directory, sizeof place->directory, RUNTIME_SCRATCH_PATH "/registry-%d-%d-%s",
             (int)CURRENT_PROCESS_ID, sequence++, label);
    snprintf(place->state, sizeof place->state, "%s/state", place->directory);
    snprintf(place->cache, sizeof place->cache, "%s/cache", place->directory);
    start_empty_directory(place->directory);
}

static cJSON *places_for(const scratch *place) {
    cJSON *places = cJSON_CreateObject();
    cJSON_AddStringToObject(places, "state", place->state);
    cJSON_AddStringToObject(places, "cache", place->cache);
    return places;
}

static cJSON *request_for(const scratch *place) {
    cJSON *request = cJSON_CreateObject();
    cJSON_AddItemToObject(request, "places", places_for(place));
    return request;
}

static cJSON *id_request(const scratch *place, const char *id) {
    cJSON *request = request_for(place);
    cJSON_AddStringToObject(request, "id", id);
    return request;
}

static cJSON *registration_for(const char *id, const char *version, const char *method, const char *location) {
    cJSON *registration = cJSON_CreateObject();
    cJSON_AddStringToObject(registration, "id", id);
    cJSON_AddStringToObject(registration, "kind", "host");
    cJSON_AddStringToObject(registration, "version", version);
    cJSON_AddStringToObject(registration, "home", FIXTURE_HOME);
    add_host_provenance(registration, method, version, location);
    cJSON_AddBoolToObject(registration, "requiresCommand", 1);
    return registration;
}

static cJSON *register_request(const scratch *place, cJSON *registration) {
    cJSON *request = request_for(place);
    cJSON_AddItemToObject(request, "registration", registration);
    return request;
}

static answer call(registry_operation operation, cJSON *request) {
    return registry_call(operation, request);
}

/** Whether the call was refused as the caller's mistake, MALFORMED, naming `text` when it is not NULL. */
static int malformed(registry_operation operation, cJSON *request, const char *text) {
    return registry_refused_as(call(operation, request), SPISOR_MALFORMED, text);
}

/** Whether the call was REFUSED for what it found, naming `text` when it is not NULL. */
static int refused(registry_operation operation, cJSON *request, const char *text) {
    return registry_refused_as(call(operation, request), SPISOR_REFUSED, text);
}

static int register_host(const scratch *place, cJSON *registration) {
    answer result = call(REGISTRY_REGISTER, register_request(place, registration));
    int succeeded = result.status == SPISOR_OK;
    cJSON_Delete(result.tree);
    return succeeded;
}

/** The registration get answers, freed with cJSON_Delete, or NULL when it answers none. */
static cJSON *get_registration(const scratch *place, const char *id) {
    answer result = call(REGISTRY_GET, id_request(place, id));
    CHECK(result.status == SPISOR_OK || result.status == SPISOR_NONE);
    cJSON *registration = cJSON_DetachItemFromObjectCaseSensitive(result.tree, "registration");
    CHECK((result.status == SPISOR_OK) == (registration != NULL));
    cJSON_Delete(result.tree);
    return registration;
}

static void write_raw_file(const char *path, const char *content) {
    CHECK(spisor_replace_file(path, (const uint8_t *)content, strlen(content)) == SPISOR_OK);
}

static void make_host_file(const scratch *place, const char *id, const char *relative_file, int in_cache) {
    char directory[1400];
    char path[1600];
    snprintf(directory, sizeof directory, "%s/hosts/%s", in_cache ? place->cache : place->state, id);
    snprintf(path, sizeof path, "%s/%s", directory, relative_file);
    CHECK(spisor_make_directories(directory) == SPISOR_OK);
    write_raw_file(path, "kept");
}

static int host_file_exists(const scratch *place, const char *id) {
    char path[1400];
    snprintf(path, sizeof path, "%s/hosts/%s.json", place->state, id);
    return spisor_probe_file(path) == SPISOR_FILE_PRESENT;
}

static int host_directory_exists(const char *place, const char *id) {
    char path[1400];
    snprintf(path, sizeof path, "%s/hosts/%s", place, id);
    return spisor_probe_file(path) == SPISOR_FILE_PRESENT;
}

static void store_directly(const scratch *place, cJSON *registration) {
    CHECK(runtime_registry_store(place->state, registration) == RUNTIME_REGISTRY_OK);
    cJSON_Delete(registration);
}

static cJSON *loaded_directly(const scratch *place, const char *id) {
    cJSON *registration = NULL;
    CHECK(runtime_registry_load(place->state, id, &registration) == RUNTIME_REGISTRY_OK);
    return registration;
}

static const char *provenance_text(const cJSON *registration, const char *member) {
    return runtime_json_text(cJSON_GetObjectItemCaseSensitive(registration, "provenance"), member);
}

static int list_count(const scratch *place) {
    answer result = call(REGISTRY_LIST, request_for(place));
    const cJSON *hosts = cJSON_GetObjectItemCaseSensitive(result.tree, "hosts");
    int count = result.status == SPISOR_OK && cJSON_IsArray(hosts) ? cJSON_GetArraySize(hosts) : -1;
    cJSON_Delete(result.tree);
    return count;
}

static void register_then_get(void) {
    scratch place;
    fresh_scratch(&place, "get");
    answer registered = call(REGISTRY_REGISTER,
                             register_request(&place, registration_for("claude", "1.0.0", "npm", place.directory)));
    CHECK(registered.status == SPISOR_OK);
    const cJSON *answered = cJSON_GetObjectItemCaseSensitive(registered.tree, "registration");
    check_text(runtime_json_text(answered, "id"), "claude", "registered id");
    check_text(provenance_text(answered, "installedAt"), "2026-11-02T10:00:00Z", "registered installed_at");
    cJSON_Delete(registered.tree);
    cJSON *stored = loaded_directly(&place, "claude");
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(stored, "commands")) == 0);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(stored, "changes")) == 0);
    cJSON_Delete(stored);

    cJSON *fetched = get_registration(&place, "claude");
    check_text(runtime_json_text(fetched, "kind"), "host", "kind");
    check_text(runtime_json_text(fetched, "version"), "1.0.0", "version");
    check_text(runtime_json_text(fetched, "home"), FIXTURE_HOME, "home");
    check_text(provenance_text(fetched, "method"), "npm", "method");
    CHECK(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(fetched, "requiresCommand")));
    CHECK(host_file_exists(&place, "claude"));
    cJSON_Delete(fetched);
    CHECK(get_registration(&place, "unknown") == NULL);
}

static void add_command_and_change(const scratch *place, const char *id) {
    cJSON *stored = loaded_directly(place, id);
    cJSON *command = cJSON_CreateObject();
    cJSON_AddStringToObject(command, "name", "claude-weivel");
    cJSON_AddStringToObject(command, "requested", "claude-weivel");
    cJSON_AddStringToObject(command, "owner", "host");
    cJSON_AddStringToObject(command, "state", "active");
    cJSON_AddItemToArray(cJSON_GetObjectItemCaseSensitive(stored, "commands"), command);
    cJSON *change = cJSON_CreateObject();
    cJSON_AddNumberToObject(change, "sequence", 1);
    cJSON_AddStringToObject(change, "kind", "file");
    cJSON_AddItemToArray(cJSON_GetObjectItemCaseSensitive(stored, "changes"), change);
    store_directly(place, stored);
}

static void re_registration_keeps_commands_and_changes_and_replaces_the_rest(void) {
    scratch place;
    fresh_scratch(&place, "reregister");
    CHECK(register_host(&place, registration_for("claude", "1.0.0", "npm", place.directory)));
    add_command_and_change(&place, "claude");

    cJSON *newer = registration_for("claude", "2.0.0", "winget", place.cache);
    cJSON_ReplaceItemInObjectCaseSensitive(newer, "home", cJSON_CreateString(NEWER_HOME));
    cJSON_AddItemToObject(newer, "commands", cJSON_CreateArray());
    cJSON_AddItemToObject(newer, "changes", cJSON_CreateArray());
    CHECK(register_host(&place, newer));

    cJSON *fetched = get_registration(&place, "claude");
    check_text(runtime_json_text(fetched, "version"), "2.0.0", "version replaced");
    check_text(provenance_text(fetched, "method"), "winget", "provenance replaced");
    check_text(provenance_text(fetched, "location"), place.cache, "location replaced");
    check_text(runtime_json_text(fetched, "home"), NEWER_HOME, "home replaced");
    cJSON_Delete(fetched);
    cJSON *stored = loaded_directly(&place, "claude");
    const cJSON *commands = cJSON_GetObjectItemCaseSensitive(stored, "commands");
    check_text(runtime_json_text(cJSON_GetArrayItem(commands, 0), "name"), "claude-weivel", "command kept");
    CHECK(cJSON_GetArraySize(commands) == 1);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(stored, "changes")) == 1);
    cJSON_Delete(stored);
}

/** Registers registration, which it takes, as a host whose host.json was read is; the service has no words for that. */
static void register_read(const scratch *place, cJSON *registration) {
    cJSON *refusal = NULL;
    cJSON *registered = runtime_registry_register(place->state, registration, &refusal);
    CHECK(registered != NULL);
    cJSON_Delete(registered);
    cJSON_Delete(refusal);
    cJSON_Delete(registration);
}

static void expect_unregistrable(cJSON *registration, const char *named) {
    const char *defect = runtime_registration_defect(registration);
    CHECK(defect != NULL && strstr(defect, named) != NULL);
    cJSON_Delete(registration);
}

static cJSON *registration_saying(const char *label, const char *front_door, const char *requires_json) {
    cJSON *registration = registration_for("acme", "1.0.0", "npm", FIXTURE_HOME);
    if (label != NULL) {
        cJSON_AddStringToObject(registration, "label", label);
    }
    if (front_door != NULL) {
        cJSON_AddStringToObject(registration, "frontDoor", front_door);
    }
    if (requires_json != NULL) {
        cJSON_AddItemToObject(registration, "requires", cJSON_Parse(requires_json));
    }
    return registration;
}

/** What a host.json says is what the one read last says, and a registration that read none takes nothing of it away. */
static void a_registration_keeps_what_its_host_says_of_itself_until_the_next_says_otherwise(void) {
    scratch place;
    fresh_scratch(&place, "facts");
    cJSON *first = registration_saying("Acme", "quill", "[\"nib\"]");
    cJSON_AddStringToObject(first, "closing", "Close Acme.");
    cJSON_AddTrueToObject(first, "servesInside");
    register_read(&place, first);
    CHECK(register_host(&place, registration_for("acme", "1.1.0", "npm", FIXTURE_HOME)));
    cJSON *fetched = loaded_directly(&place, "acme");
    check_text(runtime_json_text(fetched, "version"), "1.1.0", "what the service registers");
    check_text(runtime_json_text(fetched, "label"), "Acme", "label");
    check_text(runtime_json_text(fetched, "closing"), "Close Acme.", "closing");
    check_text(runtime_json_text(fetched, "frontDoor"), "quill", "front door");
    check_text(cJSON_GetStringValue(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(fetched, "requires"), 0)), "nib",
               "what it requires");
    CHECK(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(fetched, "servesInside")));
    cJSON_Delete(fetched);

    register_read(&place, registration_saying("Acme", NULL, "[]"));
    fetched = loaded_directly(&place, "acme");
    const cJSON *requires_nothing = cJSON_GetObjectItemCaseSensitive(fetched, "requires");
    CHECK(cJSON_IsArray(requires_nothing) && cJSON_GetArraySize(requires_nothing) == 0);
    CHECK(cJSON_GetObjectItemCaseSensitive(fetched, "frontDoor") == NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(fetched, "closing") == NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(fetched, "servesInside") == NULL);
    cJSON_Delete(fetched);

    register_read(&place, registration_saying("Acme", NULL, NULL));
    fetched = loaded_directly(&place, "acme");
    CHECK(cJSON_GetObjectItemCaseSensitive(fetched, "requires") == NULL);
    cJSON_Delete(fetched);

    register_read(&place, registration_saying(NULL, "nib", NULL));
    fetched = loaded_directly(&place, "acme");
    check_text(runtime_json_text(fetched, "frontDoor"), "nib", "the front door of a host.json without a label");
    CHECK(cJSON_GetObjectItemCaseSensitive(fetched, "label") == NULL);
    cJSON_Delete(fetched);
}

typedef struct registering {
    const scratch *place;
    const char *id;
    int succeeded;
} registering;

#ifdef _WIN32
typedef HANDLE thread_handle;

static DWORD WINAPI registering_entry(LPVOID argument) {
    registering *work = argument;
    work->succeeded = register_host(work->place, registration_for(work->id, "1.0.0", "npm", work->place->directory));
    return 0;
}

static void run_two(registering *first, registering *second) {
    thread_handle handles[2];
    handles[0] = CreateThread(NULL, 0, registering_entry, first, 0, NULL);
    handles[1] = CreateThread(NULL, 0, registering_entry, second, 0, NULL);
    CHECK(handles[0] != NULL && handles[1] != NULL);
    for (int index = 0; index < 2; index++) {
        if (handles[index] != NULL) {
            WaitForSingleObject(handles[index], INFINITE);
            CloseHandle(handles[index]);
        }
    }
}
#else
static void *registering_entry(void *argument) {
    registering *work = argument;
    work->succeeded = register_host(work->place, registration_for(work->id, "1.0.0", "npm", work->place->directory));
    return NULL;
}

static void run_two(registering *first, registering *second) {
    pthread_t threads[2];
    CHECK(pthread_create(&threads[0], NULL, registering_entry, first) == 0);
    CHECK(pthread_create(&threads[1], NULL, registering_entry, second) == 0);
    pthread_join(threads[0], NULL);
    pthread_join(threads[1], NULL);
}
#endif

static void two_threads_registering_do_not_lose_either_host(void) {
    for (int round = 0; round < 40; round++) {
        scratch place;
        fresh_scratch(&place, "threads");
        registering first = {&place, "alpha", 0};
        registering second = {&place, "beta", 0};
        run_two(&first, &second);
        CHECK(first.succeeded && second.succeeded);
        CHECK(list_count(&place) == 2);
    }
}

static void list_sorts_hosts_and_marks_a_missing_location_as_orphan(void) {
    scratch place;
    fresh_scratch(&place, "orphan");
    char location[1200];
    snprintf(location, sizeof location, "%s/binary", place.directory);
    CHECK(spisor_make_directories(location) == SPISOR_OK);
    CHECK(register_host(&place, registration_for("zulu", "1.0.0", "npm", location)));
    CHECK(register_host(&place, registration_for("alpha", "1.0.0", "npm", location)));

    answer present = call(REGISTRY_LIST, request_for(&place));
    const cJSON *hosts = cJSON_GetObjectItemCaseSensitive(present.tree, "hosts");
    CHECK(cJSON_GetArraySize(hosts) == 2);
    check_text(runtime_json_text(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(hosts, 0), "registration"), "id"),
               "alpha", "first id");
    CHECK(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(hosts, 0), "orphan")));
    CHECK(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(hosts, 1), "orphan")));
    cJSON_Delete(present.tree);

    CHECK(runtime_remove_tree(location) == SPISOR_OK);
    answer gone = call(REGISTRY_LIST, request_for(&place));
    hosts = cJSON_GetObjectItemCaseSensitive(gone.tree, "hosts");
    CHECK(cJSON_GetArraySize(hosts) == 2);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(hosts, 0), "orphan")));
    cJSON_Delete(gone.tree);
}

static void list_with_no_registry_is_empty(void) {
    scratch place;
    fresh_scratch(&place, "empty");
    CHECK(list_count(&place) == 0);
}

static void a_host_named_like_a_registration_file_lists_once(void) {
    scratch place;
    fresh_scratch(&place, "dotted");
    CHECK(register_host(&place, registration_for("a.json", "1.0.0", "npm", place.directory)));
    make_host_file(&place, "a.json", "own.txt", 0);
    answer result = call(REGISTRY_LIST, request_for(&place));
    const cJSON *hosts = cJSON_GetObjectItemCaseSensitive(result.tree, "hosts");
    CHECK(cJSON_GetArraySize(hosts) == 1);
    check_text(runtime_json_text(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(hosts, 0), "registration"), "id"),
               "a.json", "dotted id");
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(result.tree, "unreadable")) == 0);
    cJSON_Delete(result.tree);
}

static void mark_every_change_reversed(const scratch *place, const char *id) {
    cJSON *stored = loaded_directly(place, id);
    const cJSON *change;
    cJSON_ArrayForEach(change, cJSON_GetObjectItemCaseSensitive(stored, "changes")) {
        cJSON_AddBoolToObject((cJSON *)change, "reversed", 1);
    }
    store_directly(place, stored);
}

static void forget_is_refused_while_a_change_is_unreversed_then_removes_everything(void) {
    scratch place;
    fresh_scratch(&place, "forget");
    CHECK(register_host(&place, registration_for("claude", "1.0.0", "npm", place.directory)));
    CHECK(register_host(&place, registration_for("other", "1.0.0", "npm", place.directory)));
    add_command_and_change(&place, "claude");
    make_host_file(&place, "claude", "nested.txt", 0);
    make_host_file(&place, "claude", "downloads.bin", 1);
    make_host_file(&place, "other", "own.txt", 0);

    CHECK(refused(REGISTRY_FORGET, id_request(&place, "claude"), "not reversed"));
    CHECK(host_file_exists(&place, "claude"));
    CHECK(host_directory_exists(place.state, "claude"));
    CHECK(host_directory_exists(place.cache, "claude"));

    mark_every_change_reversed(&place, "claude");
    answer forgotten = call(REGISTRY_FORGET, id_request(&place, "claude"));
    CHECK(forgotten.status == SPISOR_OK);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(forgotten.tree, "forgotten")));
    cJSON_Delete(forgotten.tree);
    CHECK(!host_file_exists(&place, "claude"));
    CHECK(!host_directory_exists(place.state, "claude"));
    CHECK(!host_directory_exists(place.cache, "claude"));
    CHECK(get_registration(&place, "claude") == NULL);
    CHECK(host_file_exists(&place, "other") && host_directory_exists(place.state, "other"));
}

static void forgetting_an_unknown_host_succeeds_and_says_nothing_was_there(void) {
    scratch place;
    fresh_scratch(&place, "forget-unknown");
    answer result = call(REGISTRY_FORGET, id_request(&place, "ghost"));
    CHECK(result.status == SPISOR_OK);
    CHECK(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(result.tree, "forgotten")));
    cJSON_Delete(result.tree);
}

static void a_bad_id_is_refused_everywhere(void) {
    static const char *const bad_ids[] = {"../x", "a/b", "a\\b", "", " a", "a ", "CON", "..", "a:b"};
    scratch place;
    fresh_scratch(&place, "badid");
    char sentinel[1200];
    snprintf(sentinel, sizeof sentinel, "%s/sentinel.txt", place.state);
    CHECK(spisor_make_directories(place.state) == SPISOR_OK);
    write_raw_file(sentinel, "kept");
    for (size_t index = 0; index < sizeof bad_ids / sizeof bad_ids[0]; index++) {
        const char *id = bad_ids[index];
        CHECK(malformed(REGISTRY_REGISTER, register_request(&place, registration_for(id, "1", "npm", "/x")), "id"));
        CHECK(malformed(REGISTRY_GET, id_request(&place, id), "host id"));
        CHECK(malformed(REGISTRY_FORGET, id_request(&place, id), "host id"));
    }
    CHECK(spisor_probe_file(sentinel) == SPISOR_FILE_PRESENT);
    CHECK(list_count(&place) == 0);
}

static void an_unusable_registration_is_refused(void) {
    scratch place;
    fresh_scratch(&place, "badshape");
    cJSON *no_provenance = registration_for("h", "1", "npm", "/x");
    cJSON_DeleteItemFromObjectCaseSensitive(no_provenance, "provenance");
    CHECK(malformed(REGISTRY_REGISTER, register_request(&place, no_provenance), "provenance"));
    CHECK(malformed(REGISTRY_REGISTER, request_for(&place), "registration"));
    CHECK(malformed(REGISTRY_REGISTER,
                    register_request(&place, registration_for("h", "1", "npm", "relative/binary")), "absolute"));
    cJSON *no_method = registration_for("h", "1", "npm", "/x");
    cJSON_DeleteItemFromObjectCaseSensitive(cJSON_GetObjectItemCaseSensitive(no_method, "provenance"), "method");
    CHECK(malformed(REGISTRY_REGISTER, register_request(&place, no_method), "method"));
    cJSON *unknown_runtime = registration_for("h", "1", "npm", "/x");
    cJSON *start = cJSON_AddObjectToObject(unknown_runtime, "start");
    cJSON_AddStringToObject(start, "runtime", "python");
    cJSON_AddStringToObject(start, "entry", "main.py");
    CHECK(malformed(REGISTRY_REGISTER, register_request(&place, unknown_runtime), "runtime"));
    cJSON *climbing = registration_for("h", "1", "npm", "/x");
    start = cJSON_AddObjectToObject(climbing, "start");
    cJSON_AddStringToObject(start, "runtime", "native");
    cJSON_AddStringToObject(start, "entry", "../outside");
    CHECK(malformed(REGISTRY_REGISTER, register_request(&place, climbing), "entry"));
    cJSON *listed_application = registration_for("h", "1", "npm", "/x");
    cJSON_AddItemToObject(listed_application, "application", cJSON_CreateArray());
    CHECK(malformed(REGISTRY_REGISTER, register_request(&place, listed_application), "application"));
    expect_unregistrable(registration_saying("", NULL, NULL), "label");
    expect_unregistrable(registration_saying("Acme", "", NULL), "front door");
    expect_unregistrable(registration_saying("Acme", NULL, "[\"\"]"), "requires");
    CHECK(!host_file_exists(&place, "h"));
}

static int refusal_message_names(cJSON *request, const char *text) {
    answer result = call(REGISTRY_REGISTER, request);
    int names = result.status == SPISOR_MALFORMED && strstr(result.detail, text) != NULL;
    if (!names) {
        fprintf(stderr, "expected a refusal detail naming \"%s\", got status %d %s\n", text, (int)result.status,
                result.detail);
    }
    cJSON_Delete(result.tree);
    return names;
}

static cJSON *with_provenance_member(const char *member, cJSON *value) {
    cJSON *registration = registration_for("h", "1", "npm", "/x");
    cJSON *provenance = cJSON_GetObjectItemCaseSensitive(registration, "provenance");
    cJSON_DeleteItemFromObjectCaseSensitive(provenance, member);
    if (value != NULL) {
        cJSON_AddItemToObject(provenance, member, value);
    }
    return registration;
}

static void a_provenance_without_its_platform_or_time_is_refused(void) {
    static const char *const members[] = {"os", "architecture", "installedAt"};
    static const char *const bad_times[] = {"2026-11-02", "2026-11-02T10:00:00", "2026-11-02T10:00:00+01:00",
                                            "2026-11-02 10:00:00Z", "yesterday"};
    scratch place;
    fresh_scratch(&place, "provenance");
    for (size_t index = 0; index < sizeof members / sizeof members[0]; index++) {
        CHECK(refusal_message_names(register_request(&place, with_provenance_member(members[index], NULL)),
                                    members[index]));
        CHECK(malformed(REGISTRY_REGISTER,
                        register_request(&place, with_provenance_member(members[index], cJSON_CreateString(""))),
                        NULL));
        CHECK(malformed(REGISTRY_REGISTER,
                        register_request(&place, with_provenance_member(members[index], cJSON_CreateNumber(1))),
                        NULL));
    }
    for (size_t index = 0; index < sizeof bad_times / sizeof bad_times[0]; index++) {
        cJSON *time = cJSON_CreateString(bad_times[index]);
        CHECK(refusal_message_names(register_request(&place, with_provenance_member("installedAt", time)),
                                    "installedAt"));
    }
    CHECK(register_host(&place, with_provenance_member("installedAt",
                                                       cJSON_CreateString("2026-11-02T10:00:00.123Z"))));
    CHECK(host_file_exists(&place, "h"));
}

static void a_registration_without_a_usable_home_is_refused(void) {
    scratch place;
    fresh_scratch(&place, "nohome");
    cJSON *no_home = registration_for("h", "1", "npm", place.directory);
    cJSON_DeleteItemFromObjectCaseSensitive(no_home, "home");
    CHECK(refusal_message_names(register_request(&place, no_home), "home"));
    cJSON *relative_home = registration_for("h", "1", "npm", place.directory);
    cJSON_ReplaceItemInObjectCaseSensitive(relative_home, "home", cJSON_CreateString("relative/home"));
    CHECK(refusal_message_names(register_request(&place, relative_home), "home"));
    cJSON *empty_home = registration_for("h", "1", "npm", place.directory);
    cJSON_ReplaceItemInObjectCaseSensitive(empty_home, "home", cJSON_CreateString(""));
    CHECK(refusal_message_names(register_request(&place, empty_home), "home"));
    CHECK(!host_file_exists(&place, "h"));
}

static void unusable_places_are_refused(void) {
    scratch place;
    fresh_scratch(&place, "places");
    cJSON *relative = register_request(&place, registration_for("h", "1", "npm", "/x"));
    cJSON_ReplaceItemInObjectCaseSensitive(cJSON_GetObjectItemCaseSensitive(relative, "places"), "state",
                                           cJSON_CreateString("relative/state"));
    CHECK(malformed(REGISTRY_REGISTER, relative, "state"));
    cJSON *no_cache = id_request(&place, "h");
    cJSON_DeleteItemFromObjectCaseSensitive(cJSON_GetObjectItemCaseSensitive(no_cache, "places"), "cache");
    CHECK(malformed(REGISTRY_FORGET, no_cache, "cache"));
    CHECK(malformed(REGISTRY_LIST, cJSON_CreateObject(), "state"));
    CHECK(malformed(REGISTRY_GET, cJSON_CreateObject(), "state"));
}

static void expect_file_bytes(const char *path, const char *expected, const char *label) {
    size_t length = 0;
    uint8_t *bytes = spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    check_text((const char *)bytes, expected, label);
    spisor_memory_release(bytes);
}

static void an_unreadable_registration_is_reported_and_never_overwritten(void) {
    scratch place;
    fresh_scratch(&place, "unreadable");
    CHECK(register_host(&place, registration_for("fine", "1.0.0", "npm", place.directory)));
    char path[1300];
    snprintf(path, sizeof path, "%s/hosts/broken.json", place.state);
    write_raw_file(path, "{ not json");

    CHECK(refused(REGISTRY_REGISTER, register_request(&place, registration_for("broken", "1.0.0", "npm", "/x")),
                  "broken.json"));
    expect_file_bytes(path, "{ not json", "register left the file");
    CHECK(refused(REGISTRY_GET, id_request(&place, "broken"), "broken.json"));
    CHECK(refused(REGISTRY_FORGET, id_request(&place, "broken"), "broken.json"));
    expect_file_bytes(path, "{ not json", "get and forget left the file");

    answer listed = call(REGISTRY_LIST, request_for(&place));
    CHECK(listed.status == SPISOR_OK);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(listed.tree, "hosts")) == 1);
    const cJSON *unreadable = cJSON_GetObjectItemCaseSensitive(listed.tree, "unreadable");
    CHECK(cJSON_GetArraySize(unreadable) == 1);
    check_text(cJSON_GetStringValue(cJSON_GetArrayItem(unreadable, 0)), "broken", "unreadable id");
    cJSON_Delete(listed.tree);

    write_raw_file(path, "{\"id\": \"someone-else\"}");
    CHECK(refused(REGISTRY_GET, id_request(&place, "broken"), "broken.json"));
}

static void a_registration_of_a_newer_format_is_refused_and_never_overwritten(void) {
    static const char newer[] = "{\"id\": \"later\", \"format\": 2, \"version\": \"9.0.0\", \"home\": \"/x\"}";
    scratch place;
    fresh_scratch(&place, "newer-format");
    CHECK(register_host(&place, registration_for("fine", "1.0.0", "npm", place.directory)));
    char path[1300];
    snprintf(path, sizeof path, "%s/hosts/later.json", place.state);
    write_raw_file(path, newer);
    CHECK(refused(REGISTRY_REGISTER, register_request(&place, registration_for("later", "1.0.0", "npm", "/x")), "update"));
    CHECK(refused(REGISTRY_GET, id_request(&place, "later"), "update"));
    CHECK(refused(REGISTRY_FORGET, id_request(&place, "later"), "update"));
    expect_file_bytes(path, newer, "the newer registration is left byte-identical");
}

#ifdef _WIN32
static int create_directory_link(const char *link_path, const char *target_path) {
    wchar_t wide_link[1024];
    wchar_t wide_target[1024];
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, link_path, -1, wide_link, 1024) == 0 ||
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, target_path, -1, wide_target, 1024) == 0) {
        return 0;
    }
    for (wchar_t *cursor = wide_target; *cursor != 0; cursor++) {
        *cursor = *cursor == L'/' ? L'\\' : *cursor;
    }
    if (CreateSymbolicLinkW(wide_link, wide_target,
                            SYMBOLIC_LINK_FLAG_DIRECTORY | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) != 0) {
        return 1;
    }
    return is_privilege_refusal(GetLastError()) ? LINK_PRIVILEGE_MISSING : 0;
}

static int create_directory_link_or_skip(const char *link_path, const char *target_path) {
    int created = create_directory_link(link_path, target_path);
    if (created == LINK_PRIVILEGE_MISSING && getenv("CI") == NULL) {
        links_skipped = 1;
        printf("SKIP symlink tests: this platform refuses to create symlinks without privilege\n");
        return 0;
    }
    CHECK(created == 1);
    return created == 1;
}

static DWORD attributes_of_file(const char *path) {
    wchar_t wide[1024];
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, 1024);
    return GetFileAttributesW(wide);
}

static void set_read_only(const char *path) {
    wchar_t wide[1024];
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, 1024);
    SetFileAttributesW(wide, FILE_ATTRIBUTE_READONLY);
}

static void clear_read_only(const char *path) {
    wchar_t wide[1024];
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, 1024);
    SetFileAttributesW(wide, FILE_ATTRIBUTE_NORMAL);
}
#else
static int create_directory_link_or_skip(const char *link_path, const char *target_path) {
    return create_link_or_skip(link_path, target_path);
}

static unsigned long attributes_of_file(const char *path) {
    (void)path;
    return 0;
}

static void set_read_only(const char *path) {
    (void)path;
}

static void clear_read_only(const char *path) {
    (void)path;
}
#endif

static void forget_deletes_links_and_never_follows_them(void) {
    scratch place;
    fresh_scratch(&place, "links");
    char outside_directory[1300];
    char outside_file[1300];
    char outside_content[1400];
    snprintf(outside_directory, sizeof outside_directory, "%s/outside", place.directory);
    snprintf(outside_file, sizeof outside_file, "%s/outside-file.txt", place.directory);
    snprintf(outside_content, sizeof outside_content, "%s/keep.txt", outside_directory);
    CHECK(spisor_make_directories(outside_directory) == SPISOR_OK);
    write_raw_file(outside_content, "kept");
    write_raw_file(outside_file, "kept");
    set_read_only(outside_file);
    unsigned long attributes_before = (unsigned long)attributes_of_file(outside_file);

    CHECK(register_host(&place, registration_for("linked", "1.0.0", "npm", place.directory)));
    make_host_file(&place, "linked", "own.txt", 0);
    char directory_link[1500];
    char file_link[1500];
    snprintf(directory_link, sizeof directory_link, "%s/hosts/linked/directory-link", place.state);
    snprintf(file_link, sizeof file_link, "%s/hosts/linked/file-link", place.state);
    int linked = create_directory_link_or_skip(directory_link, outside_directory) &&
                 create_link_or_skip(file_link, outside_file);
    if (linked) {
        answer forgotten = call(REGISTRY_FORGET, id_request(&place, "linked"));
        CHECK(forgotten.status == SPISOR_OK);
        cJSON_Delete(forgotten.tree);
        CHECK(!host_directory_exists(place.state, "linked"));
        CHECK(!is_link(directory_link) && !is_link(file_link));
        expect_file_bytes(outside_content, "kept", "directory link target contents");
        expect_file_bytes(outside_file, "kept", "file link target contents");
        CHECK((unsigned long)attributes_of_file(outside_file) == attributes_before);
    }
    clear_read_only(outside_file);
}

int main(void) {
    register_then_get();
    re_registration_keeps_commands_and_changes_and_replaces_the_rest();
    a_registration_keeps_what_its_host_says_of_itself_until_the_next_says_otherwise();
    two_threads_registering_do_not_lose_either_host();
    list_sorts_hosts_and_marks_a_missing_location_as_orphan();
    list_with_no_registry_is_empty();
    a_host_named_like_a_registration_file_lists_once();
    forget_is_refused_while_a_change_is_unreversed_then_removes_everything();
    forgetting_an_unknown_host_succeeds_and_says_nothing_was_there();
    a_bad_id_is_refused_everywhere();
    an_unusable_registration_is_refused();
    a_provenance_without_its_platform_or_time_is_refused();
    a_registration_without_a_usable_home_is_refused();
    unusable_places_are_refused();
    an_unreadable_registration_is_reported_and_never_overwritten();
    a_registration_of_a_newer_format_is_refused_and_never_overwritten();
    forget_deletes_links_and_never_follows_them();
    return summary_with_links("registry_test");
}
