/**
 * @file
 * A TypeScript plugin calls a C plugin's provider in another process: a call, a refusal, a stream read to its end, one
 * left half way, a cancel crossing while a read of its stream waits, and the provider's process killed during a read.
 * No process, socket or pipe outlives a session.
 */

#include "crossing_fixture.h"

#define EVERY_CALL                                                                                                    \
    "consumer is offered no release but a handle's own\n"                                                             \
    "consumer was told hello, world, from C\n"                                                                        \
    "consumer was refused: nobody is named; name who to greet\n"                                                      \
    "consumer read 1 2 3 to the end\n"                                                                                \
    "consumer read 1 and leaves\n"                                                                                    \
    "consumer waited until the stream was cancelled; open another\n"                                                  \
    "consumer is done\n"

static void expect_heard_once(const host_world *world, const char *line) {
    char *heard = reported_by(world, line);
    check_text(heard, line, "what the provider heard");
    spisor_memory_release(heard);
}

/** Asks for every call and expects each answer, and each release heard once. */
static void expect_every_call_crosses(const host_world *world) {
    write_in(world->base.root, REQUEST, "calls");
    await_report(world, "consumer is done\n");
    char *reported = reported_by(world, "consumer ");
    check_text(reported, EVERY_CALL, "what the consumer was answered");
    spisor_memory_release(reported);
}

static void expect_every_release_heard_once(const host_world *world) {
    expect_heard_once(world, "provider released a greeting 1\n");
    expect_heard_once(world, "provider released stream 3\n");
    expect_heard_once(world, "provider released stream 5\n");
    expect_heard_once(world, "provider cancelled stream 7\n");
    expect_heard_once(world, "provider released stream 7\n");
}

/** Closes the application and expects both layers gone and nothing left where they met, as label names it. */
static void stop_session(host_world *world, session *running, const char *label) {
    close_application(world, running);
    expect_gone(running->consumer, "typescript");
    expect_gone(running->provider, "c");
    expect_closed(running->endpoint, label);
}

static void a_typescript_plugin_calls_a_c_provider_and_the_stop_leaves_nothing(void) {
    host_world world;
    session running;
    install_crossing_world(&world, "a");
    if (open_session(&world, &running, "calls")) {
        expect_every_call_crosses(&world);
        stop_session(&world, &running, "a stop");
        expect_every_release_heard_once(&world);
    }
    spisor_memory_release(running.endpoint);
    finish_world(&world);
}

/**
 * Kills the provider's process while a read waits in it: the call had left, so the consumer hears that its outcome is
 * unknown and not that it was refused, and the open window is answered again. Which processes serve it afterwards is the
 * session's own matter.
 */
static void kill_the_provider_during_a_read(host_world *world, const session *running) {
    write_in(world->base.root, REQUEST, "wait");
    await_report(world, "provider waits on stream 8\n");
    kill_pid(running->provider);
    await_report(world, "consumer lost its call: ");
    char *lost = reported_by(world, "consumer lost its call: ");
    check_text(lost, "consumer lost its call: next answered that its outcome is unknown.\n", "what the lost read said");
    spisor_memory_release(lost);
    expect_greeted_again(world, "again");
    program status;
    const char *arguments[] = {"status", NULL};
    CHECK(world_run(world, &status, arguments, NULL) == 0);
    program_free(&status);
}

static void a_launch_after_the_stop_crosses_again(host_world *world) {
    session next;
    CHECK(runtime_remove_tree(world->activations) == SPISOR_OK);
    if (open_session(world, &next, "next")) {
        expect_every_call_crosses(world);
        stop_session(world, &next, "the stop after a kill");
    }
    spisor_memory_release(next.endpoint);
}

static void a_killed_provider_ends_the_read_and_a_launch_after_the_stop_crosses_again(void) {
    host_world world;
    session killed;
    install_crossing_world(&world, "b");
    if (open_session(&world, &killed, "killed")) {
        kill_the_provider_during_a_read(&world, &killed);
        killed.consumer = layer_pid(&world, LOADER_ID);
        killed.provider = layer_pid(&world, PROVIDER_IDENTITY);
        close_application(&world, &killed);
        expect_gone(killed.consumer, "typescript");
        expect_gone(killed.provider, "c");
        a_launch_after_the_stop_crosses_again(&world);
        expect_closed(killed.endpoint, "the launch after a kill");
    }
    spisor_memory_release(killed.endpoint);
    finish_world(&world);
}

int main(void) {
    user_path_guard guard;
    guard_user_path(&guard);
    a_typescript_plugin_calls_a_c_provider_and_the_stop_leaves_nothing();
    a_killed_provider_ends_the_read_and_a_launch_after_the_stop_crosses_again();
    expect_user_path_unchanged(&guard);
    return check_summary("crossing_proof_test");
}
