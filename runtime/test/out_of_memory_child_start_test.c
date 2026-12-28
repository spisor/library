#include "action_stays.h"
#include "allocation_failure.h"
#include "child_start_fixture.h"
#include "json_members.h"
#include "kept_tree.h"
#include "spisor/json_allocation.h"

/**
 * @file
 * Fails processes.run_action's allocations one at a time, and from one on, until a run allocates without failing:
 * every run answers what a clean run answers or OUT_OF_MEMORY with its answer empty, leaves no block live and no file
 * in the results folder, including the runs whose child ran and wrote its result before memory ran out. The one file
 * allowed to stay is one memory that stays out left no room to remove, on an OUT_OF_MEMORY answer, which the cache
 * sweep removes a day later.
 *
 * Every run of a loop begins with the state folder the loop began with, since the first run makes a folder the next no
 * longer has to make.
 */

/** What one run answered, printed into fixed storage so printing never moves the allocation count. */
typedef struct printed_run {
    spisor_status status;
    char printed[1024];
} printed_run;

/**
 * More than a run makes once its child ended. What comes before is no other for a run that leaves something, and
 * each failure costs a child.
 */
#define LAST_ALLOCATIONS 1200

/** An action and what it is given. */
typedef struct tried_run {
    const char *action;
    const char *input;
    /** Its right for the run cannot be taken back, which it says, with RUNTIME_STAYS where memory reaches for no more. */
    int leaves_something;
} tried_run;

/** The text a caller shows of result, NULL for none. */
static const char *shown_result(const spisor_value *result) {
    const spisor_value *said = result == NULL ? NULL : spisor_value_member(result, "said", strlen("said"));
    const spisor_value *shown = said == NULL ? result : said;
    return shown != NULL && shown->kind == SPISOR_VALUE_TEXT ? shown->text : NULL;
}

static printed_run run_once(const tried_run *tried) {
    printed_run printed;
    runtime_processes_run_action_argument argument = action_argument(tried->action);
    argument.input = tried->input;
    argument.approved_reach = tried->leaves_something ? "https://a.test" : NULL;
    runtime_processes_run_action_answer answer;
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    start_empty(&answer, sizeof answer);
    printed.status = processes()->run_action(NULL, &argument, &answer, &refusal);
    const char *shown = shown_result(answer.result);
    snprintf(printed.printed, sizeof printed.printed, "%d %s %s %s", (int)answer.exit_code, shown == NULL ? "-" : shown,
             answer.failure == NULL ? "-" : answer.failure, refusal.detail == NULL ? "-" : refusal.detail);
    printed.status = empty_unless_answered(printed.status, &answer, sizeof answer);
    processes()->release_run_action_answer(NULL, &answer);
    processes()->release_refusal(NULL, &refusal);
    return printed;
}

/** Whether a result file stands, a sticky failure's leftover on an OUT_OF_MEMORY answer removed and not counted. */
static int leaves_a_result(allocation_failure_mode mode, spisor_status status) {
    int left = results_left() != 0;
    if (left && mode == FAIL_EVERY_LATER_ALLOCATION && status == SPISOR_OUT_OF_MEMORY) {
        char *results = runtime_joined(state, "results");
        CHECK(runtime_remove_tree(results) == SPISOR_OK);
        spisor_memory_release(results);
        left = 0;
    }
    return left;
}

/** A run that ran out of memory itself is refused with that alone. */
static int says_what_stays(const char *printed) {
    return strstr(printed, "what it added to the setting asked stays there") != NULL ||
           strstr(printed, RUNTIME_STAYS_MESSAGE) != NULL;
}

static int matches_clean(const printed_run *clean, const printed_run *failed, const tried_run *tried, uint64_t attempt) {
    if (failed->status == SPISOR_OUT_OF_MEMORY ||
        (tried->leaves_something && says_what_stays(failed->printed)) ||
        (failed->status == clean->status && strcmp(failed->printed, clean->printed) == 0)) {
        return 1;
    }
    fprintf(stderr, "%s: failing allocation %llu answered %d \"%s\"; a clean run answers %d \"%s\"\n", tried->action,
            (unsigned long long)attempt, (int)failed->status, failed->printed, (int)clean->status, clean->printed);
    return 0;
}

static void forget_what_was_left(void) {
    char *stores = runtime_joined(portable, "access");
    CHECK(runtime_remove_tree(stores) == SPISOR_OK);
    spisor_memory_release(stores);
}

/** Fails the allocations of tried from the folders as they are, and leaves what the last, whole run left. */
static void every_failure_of(const tried_run *tried, allocation_failure_mode mode) {
    const char *action = tried->action;
    kept_tree before = {NULL, 0};
    keep_folder(&before, state);
    forget_what_was_left();
    spisor_memory_fail_at(0);
    printed_run clean = run_once(tried);
    uint64_t allocations = spisor_memory_attempts();
    uint64_t first = tried->leaves_something ? allocations - LAST_ALLOCATIONS : 1;
    uint64_t attempt = first;
    int ran_whole = 0;
    CHECK(clean.status == SPISOR_OK && results_left() == 0);
    for (; check_failures == 0 && !ran_whole; attempt++) {
        restore_kept_tree(&before);
        forget_what_was_left();
        int64_t baseline = spisor_memory_live_blocks();
        fail_allocation(mode, attempt);
        printed_run failed = run_once(tried);
        ran_whole = ends_failure_loop(action, attempt, allocations, spisor_memory_failed());
        spisor_memory_fail_at(0);
        if (spisor_memory_live_blocks() != baseline) {
            fprintf(stderr, "%s: failing allocation %llu left %lld blocks live\n", action, (unsigned long long)attempt,
                    (long long)(spisor_memory_live_blocks() - baseline));
            check_failures++;
        } else if (leaves_a_result(mode, failed.status)) {
            fprintf(stderr, "%s: failing allocation %llu left a result file\n", action, (unsigned long long)attempt);
            check_failures++;
        } else if (!matches_clean(&clean, &failed, tried, attempt)) {
            check_failures++;
        }
    }
    printf("run_action %s%s: %llu allocations, failures %llu to %llu checked\n", action,
           allocation_failure_mode_name(mode), (unsigned long long)allocations, (unsigned long long)first,
           (unsigned long long)(attempt - 1));
    release_kept_tree(&before);
}

static cJSON *stopped_with(const char *kept) {
    cJSON *answer = cJSON_CreateObject();
    CHECK(cJSON_AddStringToObject(answer, "failure", "stopped") != NULL &&
          cJSON_AddStringToObject(answer, "kept", kept) != NULL);
    return answer;
}

/** With every allocation failed once, what is told names each thing kept speaks of and no other. */
static void tells_only_what_was_kept(const char *kept, int still_runs, int stays) {
    int has_failed = 1;
    for (uint64_t attempt = 1; has_failed; attempt++) {
        cJSON *answer = stopped_with(kept);
        spisor_memory_fail_at(attempt);
        int is_told = runtime_tell_kept(answer);
        has_failed = spisor_memory_failed();
        spisor_memory_fail_at(0);
        const char *failure = runtime_json_text(answer, "failure");
        CHECK(!is_told || (strstr(failure, RUNTIME_STILL_RUNS_MESSAGE) != NULL) == still_runs);
        CHECK(!is_told || (strstr(failure, RUNTIME_STAYS_MESSAGE) != NULL) == stays);
        cJSON_Delete(answer);
    }
}

int main(void) {
    static const char SECRETS[] = "{\"endpoint\":\"mine\",\"key\":\"sk-not-a-real-key\"}";
    static const tried_run TRIED[] = {
        {"greet", "{}", 0},
        {"greet", "{}", 0},
        {"fail", "{}", 0},
        {"noisy", "{}", 0},
        {"take-secret", SECRETS, 0},
        {"tell-secret", SECRETS, 0},
        {"spoil-place", "{\"name\":\"list\",\"url\":\"https://a.test\"}", 1},
        {"spoil-place", "{\"name\":\"fail\",\"url\":\"https://a.test\"}", 1},
    };
    spisor_json_use_library_allocator();
    kept_tree untouched = {NULL, 0};
    tells_only_what_was_kept(RUNTIME_STILL_RUNS, 1, 0);
    tells_only_what_was_kept(RUNTIME_STAYS, 0, 1);
    tells_only_what_was_kept(RUNTIME_STILL_RUNS RUNTIME_KEPT_JOINT RUNTIME_STAYS, 1, 1);
    start_child_world("out-of-memory");
    keep_folder(&untouched, state);
    for (int mode = FAIL_ONE_ALLOCATION; mode < ALLOCATION_FAILURE_MODES; mode++) {
        restore_kept_tree(&untouched);
        for (size_t index = 0; index < sizeof TRIED / sizeof *TRIED; index++) {
            every_failure_of(&TRIED[index], (allocation_failure_mode)mode);
        }
    }
    release_kept_tree(&untouched);
    finish_base();
    return check_summary("out_of_memory_child_start_test");
}
