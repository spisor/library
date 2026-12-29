#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#define CURRENT_PROCESS_ID _getpid()
#else
#include <unistd.h>
#define CURRENT_PROCESS_ID (int)getpid()
#endif

#include "allocation.h"
#include "allocation_failure.h"
#include "changes.h"
#include "check.h"
#include "directory_tree.h"
#include "failure_parts.h"
#include "host_path.h"
#include "own_settings.h"
#include "registry.h"
#include "scratch_directory.h"
#include "spisor/file.h"
#include "spisor/json_allocation.h"
#include "tree_snapshot.h"

#define HOST "alpha"

/** A registered host whose home holds a setting and an account of the user's, but no lock file. */
typedef struct own_world {
    char *root;
    char *state;
    char *home;
    char *before;
} own_world;

static void write_in(const char *folder, const char *rest, const char *content) {
    char *path = runtime_joined(folder, rest);
    CHECK(spisor_replace_file(path, (const uint8_t *)content, strlen(content)) == SPISOR_OK);
    spisor_memory_release(path);
}

static void register_host(const own_world *world) {
    cJSON *registration = cJSON_CreateObject();
    cJSON_AddStringToObject(registration, "id", HOST);
    cJSON_AddStringToObject(registration, "kind", "host");
    cJSON_AddStringToObject(registration, "version", "1.0.0");
    cJSON_AddStringToObject(registration, "home", world->home);
    CHECK(runtime_registry_store(world->state, registration) == RUNTIME_REGISTRY_OK);
    cJSON_Delete(registration);
}

static void start_world(own_world *world) {
    char name[64];
    snprintf(name, sizeof name, "out-of-memory-own-settings-%d", CURRENT_PROCESS_ID);
    world->root = runtime_joined(RUNTIME_SCRATCH_PATH, name);
    start_empty_directory(world->root);
    world->state = runtime_joined(world->root, "state");
    world->home = runtime_joined(world->root, "home");
    char *folder = runtime_joined(world->home, "config");
    CHECK(spisor_make_directories(folder) == SPISOR_OK);
    write_in(folder, "settings.json", "{\"theme\": \"dark\"}\n");
    write_in(world->home, "accounts.json", "{}");
    spisor_memory_release(folder);
    world->before = tree_snapshot(world->home, NULL);
}

static void finish_world(own_world *world) {
    CHECK(runtime_remove_tree(world->root) == SPISOR_OK);
    spisor_memory_release(world->before);
    spisor_memory_release(world->home);
    spisor_memory_release(world->state);
    spisor_memory_release(world->root);
}

/** 1 when done, 0 when memory ran out, -1 when it was refused. */
static int enable(const own_world *world) {
    runtime_own_settings settings = {world->state, HOST, world->home};
    static cJSON second = {.type = cJSON_String, .valuestring = "second"};
    static cJSON first = {.next = &second, .type = cJSON_String, .valuestring = "first"};
    static const cJSON ids = {.type = cJSON_Array, .child = &first};
    cJSON *refusal = NULL;
    int is_enabled = runtime_enable_in_own_settings(&settings, &ids, NULL, &refusal);
    int is_refused = refusal != NULL;
    cJSON_Delete(refusal);
    return is_refused ? -1 : is_enabled;
}

/** As enable, for taking everything back. */
static int take_back(const own_world *world) {
    cJSON *refusal = NULL;
    cJSON *answer = runtime_changes_reverse(world->state, HOST, &refusal);
    int is_taken_back = answer != NULL;
    int is_refused = refusal != NULL;
    cJSON_Delete(answer);
    cJSON_Delete(refusal);
    return is_refused ? -1 : is_taken_back;
}

static int is_as_before(const own_world *world) {
    char *now = tree_snapshot(world->home, NULL);
    int is_same = strcmp(now, world->before) == 0;
    spisor_memory_release(now);
    return is_same;
}

/** Whether no allocation of the last run failed; every loop ends with the first such run. */
static int ran_whole;

static int with_failure(int (*step)(const own_world *world), const own_world *world, allocation_failure_mode mode,
                        uint64_t attempt, uint64_t *attempts) {
    int64_t baseline = spisor_memory_live_blocks();
    fail_allocation(mode, attempt);
    int answer = step(world);
    *attempts = spisor_memory_attempts();
    ran_whole = !spisor_memory_failed();
    fail_allocation(mode, 0);
    return spisor_memory_live_blocks() == baseline ? answer : -2;
}

/** Whether an enabling that ran out of memory left the home as it was, and the next one stands. */
static int is_enabled_or_untouched(const own_world *world, int answer) {
    return answer == 1 ? !is_as_before(world) : answer == 0 && is_as_before(world) && enable(world) == 1;
}

/** How many allocations a clean enabling, or a clean taking back, makes; it leaves the home as it was. */
static uint64_t clean_allocations(const own_world *world, int is_reversal) {
    uint64_t enabling = 0;
    uint64_t taking_back = 0;
    register_host(world);
    CHECK(with_failure(enable, world, FAIL_ONE_ALLOCATION, 0, &enabling) == 1);
    CHECK(with_failure(take_back, world, FAIL_ONE_ALLOCATION, 0, &taking_back) == 1);
    return is_reversal ? taking_back : enabling;
}

static void run_loop(const own_world *world, allocation_failure_mode mode, int is_reversal) {
    uint64_t allocations = clean_allocations(world, is_reversal);
    uint64_t attempts = 0;
    uint64_t attempt = 1;
    const char *label = is_reversal ? "own settings' taking back" : "own settings' enabling";
    int is_kept = 1;
    do {
        register_host(world);
        int enabled = is_reversal ? enable(world) : with_failure(enable, world, mode, attempt, &attempts);
        is_kept = is_enabled_or_untouched(world, enabled);
        int taken = is_reversal ? with_failure(take_back, world, mode, attempt, &attempts) : take_back(world);
        is_kept = is_kept && (taken == 1 || (taken == 0 && take_back(world) == 1)) && is_as_before(world);
        if (!is_kept) {
            fprintf(stderr, "failing allocation %llu of %llu%s: enabling %d, taking back %d\n",
                    (unsigned long long)attempt, (unsigned long long)allocations, allocation_failure_mode_name(mode),
                    enabled, taken);
            check_failures++;
        }
        attempt++;
    } while (is_kept && !ends_failure_loop(label, attempt - 1, allocations, !ran_whole));
    printf("%s%s: failures 1 to %llu checked\n", label, allocation_failure_mode_name(mode),
           (unsigned long long)(attempt - 2));
}

static void settings_held_and_not_used_are_as_before(const own_world *world) {
    runtime_own_settings settings = {world->state, HOST, world->home};
    runtime_held_settings held = {0};
    cJSON *refusal = NULL;
    spisor_lock *registry = NULL;
    const runtime_lock_wait wait = runtime_wait_for_locks(NULL);
    register_host(world);
    CHECK(runtime_hosts_lock(world->state, &registry) == SPISOR_OK);
    CHECK(runtime_hold_own_settings(&settings, &wait, &held, &refusal) && refusal == NULL);
    CHECK(!is_as_before(world));
    runtime_let_go_of_own_settings(&held, &refusal);
    CHECK(refusal == NULL && is_as_before(world));
    spisor_unlock(registry);
}

int main(void) {
    own_world world;
    spisor_json_use_library_allocator();
    start_world(&world);
    settings_held_and_not_used_are_as_before(&world);
    for (int mode = FAIL_ONE_ALLOCATION; mode < ALLOCATION_FAILURE_MODES; mode++) {
        run_loop(&world, (allocation_failure_mode)mode, 0);
        run_loop(&world, (allocation_failure_mode)mode, 1);
    }
    finish_world(&world);
    return check_summary("out_of_memory_own_settings_test");
}
