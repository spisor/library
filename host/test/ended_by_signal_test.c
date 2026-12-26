#include "host_fixture.h"

/**
 * @file
 * A program that a signal ends unasked says which one was hit, by what, how old it was and what of its world lives.
 */

#define SHELL "/bin/sh"
#define ENDING_TIMEOUT 30000

/** What is told as a shell runs script in a world whose layer "front" is this process, held by one that is gone. */
static char *told_of(const char *script, long *pid) {
    host_world world;
    program run;
    char record[128];
    const char *arguments[] = {"-c", script, NULL};
    start_world_at(&world, "ended", "signal");
    snprintf(record, sizeof record, "{\"pid\": %ld, \"holders\": [2000000000]}", (long)getpid());
    write_in(world.base.state, "processes/front.json", record);
    char *path = runtime_joined(world.base.root, "told.txt");
    ended_told_to = fopen(path, "wb");
    CHECK(ended_told_to != NULL);
    world_start(&world, &run, SHELL, arguments, NULL, 0);
    *pid = run.child.pid;
    program_finish(&run, ENDING_TIMEOUT);
    fclose(ended_told_to);
    ended_told_to = NULL;
    char *told = read_text_file(path);
    program_free(&run);
    spisor_memory_release(path);
    finish_world(&world);
    return told;
}

static void expect_explained(const char *script, const char *who) {
    long pid = 0;
    char expected[160];
    char layer[128];
    char *told = told_of(script, &pid);
    char starter[64];
    snprintf(expected, sizeof expected, "program %ld, noticed ", pid);
    snprintf(starter, sizeof starter, " ms after %ld started it, ", (long)getpid());
    snprintf(layer, sizeof layer, "front.json: process %ld lives holder 2000000000 is gone\n", (long)getpid());
    int is_explained = strncmp(told, expected, strlen(expected)) == 0 && strstr(told, starter) != NULL &&
                       strstr(told, who) != NULL && strstr(told, layer) != NULL;
#if defined(__APPLE__)
    is_explained = is_explained && strstr(told, "the system said in the last ") != NULL;
#endif
    if (!is_explained) {
        fprintf(stderr, "%s: \"%s\"\n", script, told);
        check_failures++;
    }
    spisor_memory_release(told);
}

static void expect_silence(const char *script) {
    long pid = 0;
    char *told = told_of(script, &pid);
    check_text(told, "", script);
    spisor_memory_release(told);
}

int main(void) {
    expect_explained("kill -9 $$", "was itself ended by signal 9\n");
    expect_explained("exit 137", "answered that what it ran was ended by signal 9\n");
    expect_explained("exit 139", "answered that what it ran was ended by signal 11\n");
    expect_silence("exit 0");
    expect_silence("exit 1");
    expect_silence("exit 143");
    expect_silence("kill -15 $$");
    return check_summary("ended_by_signal_test");
}
