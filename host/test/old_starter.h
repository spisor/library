#ifndef HOST_TEST_OLD_STARTER_H
#define HOST_TEST_OLD_STARTER_H

#include "host_fixture.h"

/**
 * @file
 * The spisor-boot of the release of 2026-12-23, which knows a host's version by <cache>/hosts/<host id>.json alone and
 * so starts no host but spisor-host: on Windows the program of that day itself, elsewhere old_starter.c.
 */

#define OLD_STARTER_SHA256 "56ad8d3df1e6d0ca2fb6928876bc605640eeb50fdc0f00ed942c9f7e792250be"

static inline char *starter_path_of(const host_world *world) {
    return runtime_joined(world->base.cache, "boot/spisor-boot" EXECUTABLE_ENDING);
}

static inline void put_old_starter(const host_world *world) {
    char *starter = starter_path_of(world);
    copy_file(OLD_STARTER_PATH, starter);
    spisor_memory_release(starter);
}

/** What an install ended between setting a running starter aside and moving the new one in leaves on Windows. */
static inline void leave_no_starter(const host_world *world) {
    char *starter = starter_path_of(world);
    char *aside = runtime_joined(world->base.cache, "boot/spisor-boot" EXECUTABLE_ENDING ".old");
    CHECK(rename(starter, aside) == 0);
    CHECK(spisor_probe_file(starter) == SPISOR_FILE_MISSING);
    spisor_memory_release(aside);
    spisor_memory_release(starter);
}

/** Whether the starter in place holds the bytes of the program at path. */
static inline int is_starter(const host_world *world, const char *path) {
    char *starter = starter_path_of(world);
    char placed[DOWNLOAD_SHA256_HEX_SIZE];
    char expected[DOWNLOAD_SHA256_HEX_SIZE];
    int same = spisor_sha256_file(starter, placed) == SPISOR_OK && spisor_sha256_file(path, expected) == SPISOR_OK &&
               strcmp(placed, expected) == 0;
    spisor_memory_release(starter);
    return same;
}

/** Runs the starter in place with the NULL-ended arguments to its end; its exit code. */
static inline int run_starter(host_world *world, program *run, const char *const *arguments) {
    char *starter = starter_path_of(world);
    world_start(world, run, starter, arguments, NULL, 1);
    spisor_memory_release(starter);
    return program_finish(run, 60000);
}

#endif
