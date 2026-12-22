/**
 * @file
 * A launch while layers of an earlier session still live: after the application closed and before its layers left, and
 * after either layer was killed under an application still open. Each launch that starts its application hands it a
 * consumer that reaches the C provider, asked by a call.
 */

#include "crossing_fixture.h"

#define REOPENINGS 6

/** Expects the layers the loader last ran to leave, then removes the world. */
static void end_world(host_world *world, session *last) {
    expect_gone(layer_pid(world, LOADER_ID), "typescript");
    expect_gone(layer_pid(world, PROVIDER_IDENTITY), "c");
    expect_gone(last->consumer, "typescript");
    expect_gone(last->provider, "c");
    finish_world(world);
}

/**
 * Waits until one of the closed session's layers left, each at its own next prune, so a launch now meets the other still
 * leaving.
 */
static void await_one_layer_gone(const session *closed) {
    double started = runtime_now_milliseconds();
    while (runtime_process_is_alive((double)closed->consumer) && runtime_process_is_alive((double)closed->provider) &&
           runtime_now_milliseconds() - started < LAYER_STOP_MILLISECONDS) {
        runtime_pause_milliseconds(5);
    }
}

/** Reopens in turn at once, both layers still serving, and once one of them left. */
static void an_application_closed_and_reopened_reaches_the_provider(void) {
    static const char *const TAGS[REOPENINGS] = {"opened-1", "opened-2", "opened-3",
                                               "opened-4", "opened-5", "opened-6"};
    host_world world;
    session each;
    install_crossing_world(&world, "c");
    for (int index = 0; index < REOPENINGS; index++) {
        if (open_session(&world, &each, TAGS[index])) {
            expect_greeted(&world, TAGS[index]);
            close_application(&world, &each);
        }
        if (index % 2 == 1) {
            await_one_layer_gone(&each);
        }
        spisor_memory_release(each.endpoint);
    }
    end_world(&world, &each);
}

/** Opens a second window beside the first, whose consumer reaches the provider, and closes it. */
static void expect_second_window_to_reach_the_provider(host_world *world) {
    session second;
    if (open_session(world, &second, "second")) {
        expect_greeted(world, "second");
        close_application(world, &second);
    }
    spisor_memory_release(second.endpoint);
}

/** Kills the layer of identity while a first window is open, then opens a second; the first goes on after it closed. */
static void a_window_opened_after_a_layer_was_killed_reaches_the_provider(const char *identity, const char *label) {
    host_world world;
    session first;
    install_crossing_world(&world, label);
    if (open_session(&world, &first, "first")) {
        long killed = layer_pid(&world, identity);
        expect_greeted(&world, "first");
        kill_pid(killed);
        CHECK(gone_within(killed, STOP_ALLOWANCE));
        expect_second_window_to_reach_the_provider(&world);
        expect_greeted_again(&world, "third");
        close_application(&world, &first);
    }
    spisor_memory_release(first.endpoint);
    end_world(&world, &first);
}

/** With the word reopen, provider or consumer, that case alone; else each. */
int main(int count, char **arguments) {
    const char *only = count == 2 ? arguments[1] : NULL;
    user_path_guard guard;
    guard_user_path(&guard);
    if (only == NULL || strcmp(only, "reopen") == 0) {
        an_application_closed_and_reopened_reaches_the_provider();
    }
    if (only == NULL || strcmp(only, "provider") == 0) {
        a_window_opened_after_a_layer_was_killed_reaches_the_provider(PROVIDER_IDENTITY, "d");
    }
    if (only == NULL || strcmp(only, "consumer") == 0) {
        a_window_opened_after_a_layer_was_killed_reaches_the_provider(LOADER_ID, "e");
    }
    expect_user_path_unchanged(&guard);
    return check_summary("crossing_reopen_test");
}
