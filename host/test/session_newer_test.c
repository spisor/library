/**
 * @file
 * A window opened beside a session a newer version runs, whose records this version understands no more of than their
 * heads: it refuses in plain words, starts no application, and the session goes on untouched. Once that session's
 * processes are gone, however they went, what they left keeps no window from opening. With the front door and its
 * provider in one layer, and in two.
 */

#include "session/session_world.h"
#include "holders.h"
#include "holders_lock.h"
#include "record_head.h"
#include "refusal_json.h"

#define ONE_LAYER "[\"" CONSUMER "\", \"" OWN_PROVIDER "\"]"
#define TWO_LAYERS "[\"" CONSUMER "\", \"" PROVIDER "\"]"
/** Longer than a window waits between two looks at its session, and than a layer between two of its own. */
#define LOOKED_AT_MILLISECONDS 12000
#define REFUSING_MILLISECONDS 5000
#define MOST_LAYERS 2

/** Which records of a layer the newer version wrote. */
typedef enum newer_records { NEWER_READY, NEWER_HOLDERS, NEWER_BOTH, NEWER_RECORDS } newer_records;

static const char *const RECORD_NAMES[NEWER_RECORDS] = {"the ready record", "the holders", "both"};
static const char *const IDENTITIES[MOST_LAYERS] = {LOADER_ID, PROVIDER_IDENTITY};

static void record_name(char *name, size_t capacity, const char *identity, int is_ready) {
    snprintf(name, capacity, "processes/%s%s.json", identity, is_ready ? ".ready" : "");
}

/** The lock of identity's holders, which the layer takes too for every beat it reads and writes back. */
static runtime_holders_guard *lock_holders_of(const host_world *world, const char *identity) {
    char *problem = NULL;
    runtime_holders_guard *guard = NULL;
    char *lock = runtime_holders_path(world->base.state, identity, RUNTIME_HOLDERS_LOCK_EXTENSION, &problem);
    CHECK(lock != NULL && runtime_lock_holders(lock, runtime_now_milliseconds(), &guard) == SPISOR_OK);
    spisor_memory_release(lock);
    spisor_memory_release(problem);
    return guard;
}

/** Writes the record of identity as a newer version would: the head as it stands and nothing this version knows. */
static void make_newer(const host_world *world, const char *identity, int is_ready) {
    runtime_holders_guard *guard = lock_holders_of(world, identity);
    char name[256];
    record_name(name, sizeof name, identity, is_ready);
    cJSON *record = json_in(world->base.state, name);
    const cJSON *pid = cJSON_GetObjectItemCaseSensitive(record, "pid");
    const cJSON *started = cJSON_GetObjectItemCaseSensitive(record, "started");
    char newer[256];
    CHECK(cJSON_IsNumber(pid) && cJSON_IsNumber(started));
    snprintf(newer, sizeof newer, "{\"format\":2,\"pid\":%.0f,\"started\":%.0f,\"serves\":{\"doors\":[7]}}",
             cJSON_GetNumberValue(pid), cJSON_GetNumberValue(started));
    write_in(world->base.state, name, newer);
    runtime_unlock_holders(guard);
    cJSON_Delete(record);
}

static void make_session_newer(const host_world *world, int layers, newer_records which) {
    for (int index = 0; index < layers; index++) {
        if (which != NEWER_HOLDERS) {
            make_newer(world, IDENTITIES[index], 1);
        }
        if (which != NEWER_READY) {
            make_newer(world, IDENTITIES[index], 0);
        }
    }
}

/** The wire record and the list of what the session runs name no process, so only the layers' records vouch for them. */
static void make_session_files_newer(const host_world *world) {
    write_in(world->base.state, "wire/" LOADER_ID ".json", "{\"format\":2,\"ways\":[]}");
    write_in(world->base.state, "wire/" LOADER_ID ".plugins", "{\"format\":2,\"runs\":[]}");
}

/** What the state holds of a layer and of the session, joined, to be compared as text; freed. */
static char *records_of(const host_world *world, const char *identity) {
    char name[256];
    record_name(name, sizeof name, identity, 1);
    char *ready = text_in(world->base.state, name);
    char *wire = text_in(world->base.state, "wire/" LOADER_ID ".json");
    const char *parts[3] = {ready == NULL ? "(none)" : ready, "\n", wire == NULL ? "(none)" : wire};
    char *joined = spisor_joined_text(parts, 3);
    spisor_memory_release(wire);
    spisor_memory_release(ready);
    return joined;
}

static void expect_window_refused(host_world *world, const char *tag, const char *label) {
    window refused;
    double since = runtime_now_milliseconds();
    start_window(world, &refused, tag);
    int started = has_application(world, &refused, since);
    int code = launcher_answer(&refused);
    if (started || code == 0) {
        fprintf(stderr, "%s: the window %s, its launch answering %d\n", label, started ? "opened" : "did not open", code);
        check_failures++;
    }
    CHECK(refused.started_after < REFUSING_MILLISECONDS);
    expect_contains(refused.launcher.err, "a newer version of " LOADER_ID " is running", label);
    expect_contains(refused.launcher.err, "close its windows, or update", label);
    program_free(&refused.launcher);
}

/** Opens a session, has a newer version have written its records, and answers the processes of its layers. */
static void open_newer_session(host_world *world, window *opened, const char *plugins, int layers, newer_records which,
                               long *processes, const char *label) {
    install_session_world_requiring(world, label, plugins);
    open_window(world, opened, "newer");
    for (int index = 0; index < layers; index++) {
        processes[index] = layer_pid(world, IDENTITIES[index]);
        CHECK(processes[index] > 0);
    }
    make_session_newer(world, layers, which);
}

static void a_window_beside_a_newer_session_refuses_and_touches_nothing(const char *plugins, int layers, newer_records which) {
    host_world world;
    window opened;
    long processes[MOST_LAYERS] = {0};
    char *before[MOST_LAYERS] = {NULL};
    char label[128];
    snprintf(label, sizeof label, "%d layers, %s", layers, RECORD_NAMES[which]);
    char folder[32];
    snprintf(folder, sizeof folder, "newer-%d-%d", layers, (int)which);
    open_newer_session(&world, &opened, plugins, layers, which, processes, folder);
    for (int index = 0; index < layers; index++) {
        before[index] = records_of(&world, IDENTITIES[index]);
    }
    expect_window_refused(&world, "older", label);
    runtime_pause_milliseconds(LOOKED_AT_MILLISECONDS);
    expect_window_refused(&world, "older-again", label);
    for (int index = 0; index < layers; index++) {
        char *after = records_of(&world, IDENTITIES[index]);
        check_text(after, before[index], label);
        CHECK(!gone_within(processes[index], 0));
        spisor_memory_release(after);
        spisor_memory_release(before[index]);
    }
    long process = 0;
    CHECK(reaches_the_provider(&process) && process == processes[layers - 1]);
    release_application(&world, opened.tag);
    launcher_answer(&opened);
    program_free(&opened.launcher);
    for (int index = 0; index < layers; index++) {
        stop_if_alive(processes[index]);
    }
    finish_world(&world);
}

/** The newer session's processes are ended by force, so nothing of theirs was cleared away. */
static void what_a_newer_session_left_keeps_no_window_from_opening(const char *plugins, int layers) {
    host_world world;
    window opened;
    window next;
    long processes[MOST_LAYERS] = {0};
    char label[32];
    snprintf(label, sizeof label, "left-%d", layers);
    open_newer_session(&world, &opened, plugins, layers, NEWER_BOTH, processes, label);
    kill_child(&opened.launcher.child);
    release_application(&world, opened.tag);
    for (int index = 0; index < layers; index++) {
        kill_pid(processes[index]);
        CHECK(gone_within(processes[index], STOP_ALLOWANCE));
    }
    make_session_files_newer(&world);
    CHECK(open_window(&world, &next, "older"));
    for (int index = 0; index < layers; index++) {
        long now = layer_pid(&world, IDENTITIES[index]);
        CHECK(now > 0 && now != processes[index]);
    }
    close_window(&world, &next);
    release_child(&opened.launcher.child);
    end_world(&world);
}

int main(void) {
    user_path_guard guard;
#if defined(_WIN32)
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
#endif
    guard_user_path(&guard);
    for (int which = 0; which < NEWER_RECORDS; which++) {
        a_window_beside_a_newer_session_refuses_and_touches_nothing(ONE_LAYER, 1, (newer_records)which);
        a_window_beside_a_newer_session_refuses_and_touches_nothing(TWO_LAYERS, 2, (newer_records)which);
    }
    what_a_newer_session_left_keeps_no_window_from_opening(ONE_LAYER, 1);
    what_a_newer_session_left_keeps_no_window_from_opening(TWO_LAYERS, 2);
    expect_user_path_unchanged(&guard);
    return check_summary("session_newer_test");
}
