#include "host_fixture.h"

/**
 * @file
 * Under AddressSanitizer on macOS a program starts wherever its test stands in the block of the sanitizer's stack store
 * it fills. Each allocation from a new place in the code adds its stack there, so the test fills the first block to
 * shortly before its end and then starts one program after every small step across it.
 */

#define TRUE_PROGRAM "/usr/bin/true"
#define BLOCK_FRAMES 0x100000
/** What one deep stack takes: its header and 30 frames, the most malloc_context_size keeps. */
#define DEEP_FRAMES 31
#define DEEP_TURNS 28
#define SHALLOW_TURNS 10
#define SHALLOW_STACKS (1u << SHALLOW_TURNS)
/** Left for the small steps, whose stacks take about 15 frames each, and for what was stored before the test began. */
#define LEFT_FRAMES 0x3000
#define DEEP_STACKS ((BLOCK_FRAMES - LEFT_FRAMES) / DEEP_FRAMES)
#define START_ALLOWANCE 30000

static void *kept[DEEP_STACKS + SHALLOW_STACKS];
static size_t kept_count;

/**
 * Allocates at the end of a path of calls that turns tells, one of two places in the code for each of its bits, which
 * the text beside each keeps apart from the other when the compiler would join what is alike.
 */
static __attribute__((noinline)) void store_stack(unsigned turns, int depth) {
    if (depth == 0) {
        kept[kept_count++] = malloc(1);
    } else if (turns & 1u) {
        store_stack(turns >> 1, depth - 1);
        __asm__ volatile("// one");
    } else {
        store_stack(turns >> 1, depth - 1);
        __asm__ volatile("// other");
    }
}

static int runs_through(const char *root) {
    program run;
    cJSON *arguments = cJSON_CreateArray();
    cJSON *environment = cJSON_CreateObject();
    prepare_program(&run, root, "true");
    program_start(&run, TRUE_PROGRAM, arguments, environment, root, 0);
    int exit_code = program_finish(&run, START_ALLOWANCE);
    program_free(&run);
    cJSON_Delete(environment);
    cJSON_Delete(arguments);
    return exit_code == 0;
}

int main(void) {
    const char *root = RUNTIME_SCRATCH_PATH "/spawned-program";
    int started = 0;
    int failed = 0;
    start_empty_directory(root);
    for (unsigned turns = 0; turns < DEEP_STACKS; turns++) {
        store_stack(turns, DEEP_TURNS);
    }
    for (unsigned turns = 0; turns < SHALLOW_STACKS; turns++) {
        store_stack(turns, SHALLOW_TURNS);
        started++;
        if (!runs_through(root)) {
            fprintf(stderr, "program %d of %u did not run\n", started, SHALLOW_STACKS);
            failed++;
        }
    }
    CHECK(failed == 0);
    while (kept_count > 0) {
        free(kept[--kept_count]);
    }
    return check_summary("spawned_program_test");
}
