#include "host_fixture.h"
#include <sanitizer/asan_interface.h>
#include <sanitizer/common_interface_defs.h>

/**
 * @file
 * Under AddressSanitizer a program starts wherever its test stands in the sanitizer's store of stacks. Each allocation
 * from a new place in the code adds a stack there, and with the 65,536th the store begins another block, so the test
 * goes to shortly before that and then starts a program after every few stacks until it is past it. With a fork in
 * program_start this fails on macOS 26, where about 30 stacks before a new block each child is ended, and not on 15.
 */

#define TRUE_PROGRAM "/usr/bin/true"
#define BLOCK_STACKS 0x10000u
/** More than the stacks stored before the test begins, about 70 in a small program. */
#define CROSSED_STACKS 0x600u
#define FIRST_START (BLOCK_STACKS - CROSSED_STACKS)
/** Fewer stacks than a forked child of macOS 26 stores, so that no start steps over the place. */
#define STACKS_PER_START 8u
#define TURNS 17
#define START_ALLOWANCE 30000

static void *kept[BLOCK_STACKS];

/**
 * Allocates at the end of a path of calls that turns tells, one of two places in the code for each of its bits, which
 * the texts around each keep apart from the other when the compiler would join what is alike.
 */
static __attribute__((noinline)) void *stored_stack(unsigned turns, int depth) {
    void *allocated;
    if (depth == 0) {
        return malloc(1);
    }
    if (turns & 1u) {
        __asm__ volatile("// before one");
        allocated = stored_stack(turns >> 1, depth - 1);
        __asm__ volatile("// after one");
    } else {
        __asm__ volatile("// before other");
        allocated = stored_stack(turns >> 1, depth - 1);
        __asm__ volatile("// after other");
    }
    return allocated;
}

/** How many stacks the sanitizer says its store holds, 0 when it does not say. */
static unsigned stacks_in_store(void) {
    unsigned stacks = 0;
    char line[512];
    FILE *report = tmpfile();
    if (report == NULL) {
        return 0;
    }
    __sanitizer_set_report_fd((void *)(intptr_t)fileno(report));
    __asan_print_accumulated_stats();
    __sanitizer_set_report_fd((void *)(intptr_t)STDERR_FILENO);
    rewind(report);
    while (fgets(line, sizeof line, report) != NULL) {
        const char *count = strstr(line, "StackDepot: ");
        if (count != NULL) {
            sscanf(count, "StackDepot: %u ids", &stacks);
        }
    }
    fclose(report);
    return stacks;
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
    start_empty_directory(root);
    for (unsigned stack = 0; stack < FIRST_START; stack++) {
        kept[stack] = stored_stack(stack, TURNS);
    }
    unsigned before = stacks_in_store();
    for (unsigned stack = FIRST_START; stack < BLOCK_STACKS; stack++) {
        kept[stack] = stored_stack(stack, TURNS);
        if (stack % STACKS_PER_START == 0 && !runs_through(root)) {
            fprintf(stderr, "no program ran after %u stacks\n", stack);
            check_failures++;
        }
    }
    unsigned after = stacks_in_store();
    printf("the store held %u stacks before the first start and %u after the last\n", before, after);
    CHECK(before >= FIRST_START && before < BLOCK_STACKS);
    CHECK(after > BLOCK_STACKS);
    for (unsigned stack = 0; stack < BLOCK_STACKS; stack++) {
        free(kept[stack]);
    }
    return check_summary("spawned_program_test");
}
