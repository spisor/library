#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "lock_holder.h"
#include "spisor/lock.h"

#if defined(_WIN32)
#include <process.h>
#define current_process_id() _getpid()
#else
#include <sys/wait.h>
#include <unistd.h>
#define current_process_id() getpid()
#endif

#define WORKER_ARGUMENT "worker"
#define WORKERS 2
#define INCREMENTS 300
#define LOCK_PATH SPISOR_SCRATCH_PATH "/lock_test.lock"
#define COUNTER_PATH SPISOR_SCRATCH_PATH "/lock_test.counter"

static long read_counter(void) {
    long value = 0;
    FILE *file = fopen(COUNTER_PATH, "rb");
    if (file != NULL) {
        if (fscanf(file, "%ld", &value) != 1) {
            value = 0;
        }
        fclose(file);
    }
    return value;
}

static void write_counter(long value) {
    FILE *file = fopen(COUNTER_PATH, "wb");
    if (file != NULL) {
        fprintf(file, "%ld", value);
        fclose(file);
    }
}

static int run_worker(void) {
    for (int step = 0; step < INCREMENTS; step++) {
        spisor_lock *lock;
        if (spisor_lock_file(LOCK_PATH, &lock) != SPISOR_OK) {
            return 1;
        }
        write_counter(read_counter() + 1);
        spisor_unlock(lock);
    }
    return 0;
}

static int start_worker(const char *self, void **started) {
#if defined(_WIN32)
    char quoted[1100];
    snprintf(quoted, sizeof(quoted), "\"%s\"", self);
    intptr_t handle = _spawnl(_P_NOWAIT, self, quoted, WORKER_ARGUMENT, (char *)NULL);
    *started = (void *)handle;
    return handle != -1;
#else
    pid_t child = fork();
    if (child == 0) {
        execl(self, self, WORKER_ARGUMENT, (char *)NULL);
        _exit(127);
    }
    *started = (void *)(intptr_t)child;
    return child > 0;
#endif
}

static int finish_worker(void *started) {
    int status = -1;
#if defined(_WIN32)
    return _cwait(&status, (intptr_t)started, 0) == -1 ? -1 : status;
#else
    if (waitpid((pid_t)(intptr_t)started, &status, 0) < 0) {
        return -1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}

static void processes_exclude_each_other(const char *self) {
    write_counter(0);
    void *workers[WORKERS];
    for (int index = 0; index < WORKERS; index++) {
        CHECK(start_worker(self, &workers[index]));
    }
    for (int index = 0; index < WORKERS; index++) {
        CHECK(finish_worker(workers[index]) == 0);
    }
    CHECK(read_counter() == (long)WORKERS * INCREMENTS);
}

static void a_lock_can_be_taken_again_once_released(void) {
    spisor_lock *first;
    CHECK(spisor_lock_file(LOCK_PATH, &first) == SPISOR_OK && first != NULL);
    spisor_unlock(first);
    spisor_lock *second;
    CHECK(spisor_lock_file(LOCK_PATH, &second) == SPISOR_OK && second != NULL);
    spisor_unlock(second);
}

static void a_lock_in_a_missing_folder_is_refused(void) {
    spisor_lock *lock;
    CHECK(spisor_lock_file(SPISOR_SCRATCH_PATH "/no-such-folder/x.lock", &lock) == SPISOR_REFUSED && lock == NULL);
    CHECK(spisor_lock_file(NULL, &lock) == SPISOR_REFUSED && lock == NULL);
    spisor_unlock(NULL);
}

static void a_try_answers_none_while_another_holds_the_lock(void) {
    spisor_lock *held;
    spisor_lock *tried;
    CHECK(spisor_lock_file(LOCK_PATH, &held) == SPISOR_OK);
    CHECK(spisor_try_lock_file(LOCK_PATH, &tried) == SPISOR_NONE && tried == NULL);
    spisor_unlock(held);
    CHECK(spisor_try_lock_file(LOCK_PATH, &tried) == SPISOR_OK && tried != NULL);
    spisor_unlock(tried);
    CHECK(spisor_try_lock_file(SPISOR_SCRATCH_PATH "/no-such-folder/x.lock", &tried) == SPISOR_REFUSED && tried == NULL);
}

static void tells_who_holds_it_until_it_is_released(void) {
    spisor_lock *held;
    CHECK(spisor_lock_file(LOCK_PATH, &held) == SPISOR_OK);
    double started = 1;
    CHECK(spisor_lock_holder(LOCK_PATH, &started) == 0 && started == 0);
    spisor_note_lock_holder(held, 1734567890123.0625);
    CHECK(spisor_lock_holder(LOCK_PATH, &started) == (uint32_t)current_process_id());
    CHECK(started == 1734567890123.0625);
    spisor_unlock(held);
    CHECK(spisor_lock_holder(LOCK_PATH, &started) == 0 && started == 0);
    FILE *file = fopen(LOCK_PATH, "rb");
    CHECK(file != NULL && fgetc(file) == EOF);
    if (file != NULL) {
        fclose(file);
    }
    CHECK(spisor_lock_holder(SPISOR_SCRATCH_PATH "/no-such-folder/x.lock", &started) == 0);
    CHECK(spisor_lock_holder(NULL, &started) == 0);
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], WORKER_ARGUMENT) == 0) {
        return run_worker();
    }
    a_lock_can_be_taken_again_once_released();
    a_lock_in_a_missing_folder_is_refused();
    a_try_answers_none_while_another_holds_the_lock();
    tells_who_holds_it_until_it_is_released();
    processes_exclude_each_other(argv[0]);
    return check_summary("lock_test");
}
