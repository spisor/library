#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "allocation.h"
#include "allocation_failure.h"
#include "failure_parts.h"
#include "host_fixture.h"
#include "host_run_hooks.h"
#include "loopback_port.h"
#include "json_of.h"
#include "kept_tree.h"
#include "run_records.h"
#include "spisor/json_allocation.h"
#include "standard_input.h"

/**
 * @file
 * Fails every allocation of `weivel.host`'s start and of the stop after it, one at a time and then from one on, and
 * requires each start to answer OUT_OF_MEMORY with its plan and refusal empty, nothing left allocated, no run record
 * and no run left to stop, or to answer as a clean run does. Then fails every allocation of the calls after a clean
 * start, requiring each call to answer OUT_OF_MEMORY, failing its run, or to answer as a clean run does, and a tick
 * that answers OK to have installed the newer plugin its update check finds, so a check that ran out of memory is
 * never answered as one that ran.
 *
 * Every run of a loop begins with the folders the loop began with, since what one run leaves is work the next no longer
 * has. What a repeat does otherwise is failed in a loop of its own, from the folders a whole run leaves.
 */

#define PRINT_CAPACITY 4096

/** The cases of layers that cross into each other, which run in one part for each case and mode. */
typedef enum crossing_case {
    EXPORTING_START,
    ANCHOR_START,
    IMPORTING_START,
    IN_PROCESS_START,
    CROSSING_CASES
} crossing_case;

#define CROSSING_PARTS (CROSSING_CASES * ALLOCATION_FAILURE_MODES)
/** The starts and the calls after a clean start, each in one part for each mode. */
#define ONE_LAYER_PARTS (2 * ALLOCATION_FAILURE_MODES)

#define PROXY_STANDARD                                                                                           \
    "{\"plugins\": [\"a\"], \"application\": {\"proxy\": {\"baseUrlVariable\": \"CALENDULA_BASE_URL\", "        \
    "\"placeholder\": {\"variable\": \"ANTHROPIC_AUTH_TOKEN\", \"authorizationPrefix\": \"Bearer \"}}}}"
#define LISTENING_MANIFEST                                                                                        \
    "{\"id\": \"a\", \"version\": \"1.0.0\", \"language\": \"typescript\", \"entry\": \"index.js\", "                                         \
    "\"config\": {\"name\": \"a\", \"defaults\": {\"proxy\": {\"port\": 0, "                                         \
    "\"placeholderAuthorization\": \"Bearer sk-ant-loader-proxy\"}}}, "                                       \
    "\"frontDoor\": {\"placeholderAuthorization\": \"setting:proxy.placeholderAuthorization\"}, "             \
    "\"access\": [{\"kind\": \"port\", \"target\": \"setting:proxy.port\", \"mode\": \"listen\"}]}"
#define ANY_PORT_MANIFEST                                                                                         \
    "{\"id\": \"a\", \"version\": \"1.0.0\", \"language\": \"typescript\", \"entry\": \"index.js\", "                                         \
    "\"access\": [{\"kind\": \"port\", \"target\": \"any\", \"mode\": \"listen\"}]}"

typedef struct start_case {
    const char *label;
    const char *const *arguments;
    size_t argument_count;
    /** What a clean run answers. */
    weivel_status expected;
} start_case;

typedef struct clean_run {
    spisor_status status;
    char printed[PRINT_CAPACITY];
    uint64_t allocations;
} clean_run;

static char printed[PRINT_CAPACITY];

static void put(const char *text) {
    size_t length = strlen(printed);
    snprintf(printed + length, sizeof printed - length, "%s;", text == NULL ? "(none)" : text);
}

static void put_plan(const weivel_standard_host_plan *plan) {
    char counts[128];
    snprintf(counts, sizeof counts, "%u:%zu:%zu:%u:%zu", (unsigned)plan->mode, plan->library_count,
             plan->plugin_count, (unsigned)plan->action_arguments.kind, plan->action_arguments.count);
    put(counts);
    for (size_t index = 0; index < plan->library_count; index++) {
        put(plan->libraries[index].binary);
        put(plan->libraries[index].declaration);
    }
    for (size_t index = 0; index < plan->plugin_count; index++) {
        put(plan->plugins[index].manifest);
        put(plan->plugins[index].entry);
    }
    put(plan->action_plugin);
    put(plan->action_name);
    put(plan->action_service);
    put(plan->action_method);
}

/** Starts the case's run, and stops it when the start answered OK, so every run ends with no run started. */
static spisor_status run_start(const start_case *each) {
    const weivel_standard_host *host = host_definition();
    weivel_standard_host_plan plan;
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    uint32_t exit_code = 0;
    spisor_status status;
    start_empty(&plan, sizeof plan);
    status = (spisor_status)host->start(host->context, each->arguments, each->argument_count, &plan, &refusal);
    put_plan(&plan);
    put(refusal.detail);
    status = empty_unless_answered(status, &plan, sizeof plan);
    host->release_plan(host->context, &plan);
    host->release_refusal(host->context, &refusal);
    if (status == SPISOR_OK && host->stop(host->context, &exit_code, NULL) != WEIVEL_STATUS_OK) {
        put("the stop failed");
    }
    return status;
}

/** Whether a run is still started, which only a start that answered OK without its stop leaves. */
static int a_run_is_left(void) {
    const weivel_standard_host *host = host_definition();
    weivel_standard_host_next next = WEIVEL_INIT(weivel_standard_host_next);
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    weivel_status status = host->tick(host->context, 0, &next, &refusal);
    int left = status != WEIVEL_STATUS_REFUSED || refusal.detail == NULL || strstr(refusal.detail, "no run") == NULL;
    host->release_next(host->context, &next);
    host->release_refusal(host->context, &refusal);
    return left;
}

static allocation_failure_mode failure_mode = FAIL_ONE_ALLOCATION;
/** The folders every run of the loop begins with. */
static const kept_tree *loop_start = NULL;
/** The run records another run of the loader left beside the case's, such as an exporting front door's. */
static size_t records_beside = 0;
/** The plan of a front door started beside the case's runs, whose run record a start prunes once it is stale. */
static const cJSON *front_door_plan = NULL;

/** Stamps the front door's run record alive, as its ticks would, so the case's start keeps it however long it runs. */
static void keep_front_door_alive(void) {
    const char *record = front_door_plan == NULL ? NULL : runtime_json_text(front_door_plan, "runRecord");
    cJSON *recorded = record == NULL ? NULL : read_json_file(record);
    if (record != NULL) {
        const cJSON *check = cJSON_GetObjectItemCaseSensitive(recorded, "checkMilliseconds");
        CHECK(runtime_stamp_run(state, LOADER, record, cJSON_GetObjectItemCaseSensitive(recorded, "run"),
                                cJSON_IsNumber(check) ? check->valuedouble : 0, NULL) == RUNTIME_RUN_STAMPED);
    }
    cJSON_Delete(recorded);
}

/** Has the case's start find what a user hands it: the secret unlock takes, again for each start. */
static void hand_over_for(const start_case *each) {
    if (each->argument_count > 4 && strcmp(each->arguments[4], "unlock") == 0) {
        hand_over("{\"key\":\"sk-not-a-real-key\"}");
    }
}

static int kept_nothing(const start_case *each, uint64_t attempt, int64_t baseline) {
    if (spisor_memory_live_blocks() != baseline) {
        fprintf(stderr, "%s: failing allocation %llu left %lld blocks live\n", each->label,
                (unsigned long long)attempt, (long long)(spisor_memory_live_blocks() - baseline));
        return 0;
    }
    if (run_record_count() != records_beside || a_run_is_left()) {
        fprintf(stderr, "%s: failing allocation %llu left a run record or a run\n", each->label,
                (unsigned long long)attempt);
        return 0;
    }
    return 1;
}

/** Fails allocation `attempt`; 1 to go on, 0 after an answer the case does not allow, *ran_whole when none failed. */
static int fail_once(const start_case *each, const clean_run *clean, uint64_t attempt, int *ran_whole) {
    int64_t baseline;
    restore_kept_tree(loop_start);
    keep_front_door_alive();
    hand_over_for(each);
    baseline = spisor_memory_live_blocks();
    spisor_status status;
    int kept;
    printed[0] = '\0';
    fail_allocation(failure_mode, attempt);
    status = run_start(each);
    *ran_whole = ends_failure_loop(each->label, attempt, clean->allocations, spisor_memory_failed());
    spisor_memory_fail_at(0);
    kept = kept_nothing(each, attempt, baseline);
    if (kept && (status != SPISOR_OUT_OF_MEMORY || *ran_whole) &&
        (status != clean->status || strcmp(printed, clean->printed) != 0)) {
        fprintf(stderr, "%s: failing allocation %llu answered %d \"%s\"; a clean run answers %d \"%s\"\n",
                each->label, (unsigned long long)attempt, (int)status, printed, (int)clean->status, clean->printed);
        kept = 0;
    }
    return kept;
}

/**
 * Fails every allocation of one case, given as a pointer to it, unless its clean run makes `failed_before` allocations,
 * which an earlier loop failed. Answers the clean run's allocations and leaves what its last, whole run left.
 */
typedef uint64_t (*failure_loop)(const void *each, uint64_t failed_before);

/** The folders a start and its stop write to, and those the calls between them do. */
static const char *const START_FOLDERS[] = {state, NULL};
static const char *const PROGRESS_FOLDERS[] = {state, cache, portable, application_home, NULL};

static void keep_folders(kept_tree *tree, const char *const *folders) {
    for (; *folders != NULL; folders++) {
        keep_folder(tree, *folders);
    }
}

/** Runs the loop from the folders as they are, then from what that left if a repeat differs, and puts them back. */
static void fail_first_and_repeated(failure_loop loop, const void *each, const char *const *folders) {
    kept_tree first = {NULL, 0};
    kept_tree repeated = {NULL, 0};
    keep_folders(&first, folders);
    loop_start = &first;
    uint64_t allocations = loop(each, 0);
    keep_folders(&repeated, folders);
    loop_start = &repeated;
    loop(each, allocations);
    restore_kept_tree(&first);
    loop_start = NULL;
    release_kept_tree(&repeated);
    release_kept_tree(&first);
}

static int is_failed_already(const char *label, uint64_t allocations, uint64_t failed_before) {
    int is_same = allocations == failed_before;
    if (is_same) {
        printf("%s%s: a repeat makes %llu allocations too\n", label, allocation_failure_mode_name(failure_mode),
               (unsigned long long)allocations);
    }
    return is_same;
}

static uint64_t every_start_failure(const void *start, uint64_t failed_before) {
    const start_case *each = start;
    clean_run clean;
    uint64_t attempt = 1;
    int ran_whole = 0;
    printed[0] = '\0';
    restore_kept_tree(loop_start);
    keep_front_door_alive();
    hand_over_for(each);
    spisor_memory_fail_at(0);
    clean.status = run_start(each);
    clean.allocations = spisor_memory_attempts();
    snprintf(clean.printed, sizeof clean.printed, "%s", printed);
    if (clean.status != (spisor_status)each->expected) {
        fprintf(stderr, "%s: a clean run answered %d \"%s\"\n", each->label, (int)clean.status, clean.printed);
        check_failures++;
    }
    if (is_failed_already(each->label, clean.allocations, failed_before)) {
        return clean.allocations;
    }
    for (; check_failures == 0 && !ran_whole; attempt++) {
        if (!fail_once(each, &clean, attempt, &ran_whole)) {
            check_failures++;
        }
    }
    printf("%s%s: %llu allocations, failures 1 to %llu checked\n", each->label,
           allocation_failure_mode_name(failure_mode), (unsigned long long)clean.allocations,
           (unsigned long long)(attempt - 1));
    return clean.allocations;
}

static void every_failure_in_mode(const start_case *each) {
    fail_first_and_repeated(every_start_failure, each, START_FOLDERS);
}

/** A run's calls after its start: the outcome its plugin is told, whether this process holds the loader, a tick. */
typedef struct progress_case {
    const char *label;
    const char *const *arguments;
    size_t argument_count;
    uint32_t outcome;
    int held;
    /** What a clean run's stop answers. */
    uint32_t exit_code;
    /** The manifest plugin `a` is installed with, and the loader standard written for the run, NULL for none. */
    const char *manifest;
    const char *standard;
    /** What the clean run's answer holds besides, or NULL. */
    const char *published;
} progress_case;

static void put_status(const char *call, weivel_status status) {
    char text[64];
    snprintf(text, sizeof text, "%s %d", call, (int)status);
    put(text);
}

/**
 * Prints the loader's ready record, so an allocation failure that `started` turned into another environment or a
 * refusal of its own, rather than answering OUT_OF_MEMORY, differs from the clean run.
 */
static void put_ready_record(void) {
    char *path = processes_file(".ready.json");
    size_t length = 0;
    char *text = path == NULL ? NULL
                              : (char *)spisor_read_file_reporting(path, &length,
                                                                   &(spisor_read_outcome){SPISOR_READ_FAILED});
    cJSON *record = text == NULL ? NULL : json_of((const uint8_t *)text, length);
    char *environment = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(record, "environment"));
    put(environment == NULL ? "no environment" : environment);
    put(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(record, "refused")));
    cJSON_free(environment);
    cJSON_Delete(record);
    spisor_memory_release(text);
    spisor_memory_release(path);
}

/** Tells the started run its outcome, then ticks a SERVE run or finishes an ACTION run, `*failed` set on OOM. */
static void tell_progress(const progress_case *each, const weivel_standard_host_plan *plan, int *failed) {
    const weivel_standard_host *host = host_definition();
    weivel_standard_value answered = {WEIVEL_STANDARD_VALUE_TEXT, 0, 0.0, "hello", 5, NULL, NULL, 0};
    weivel_standard_host_outcome outcome = {plan->plugins[0].manifest, each->outcome, "its scope was refused"};
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    weivel_standard_service_refusal later = WEIVEL_INIT(weivel_standard_service_refusal);
    weivel_standard_host_next next = WEIVEL_INIT(weivel_standard_host_next);
    weivel_status status = host->started(host->context, &outcome, 1, &refusal);
    put_status("started", status);
    put(refusal.detail);
    *failed = status == WEIVEL_STATUS_OUT_OF_MEMORY;
    host->release_refusal(host->context, &refusal);
    if (status != WEIVEL_STATUS_OK) {
        return;
    }
    status = plan->mode == WEIVEL_STANDARD_HOST_SERVE ? host->tick(host->context, 1700000000000LL, &next, &later)
                                                      : host->finished(host->context, &answered, NULL, &later);
    put_status(plan->mode == WEIVEL_STANDARD_HOST_SERVE ? "tick" : "finished", status);
    put(later.detail);
    *failed = status == WEIVEL_STATUS_OUT_OF_MEMORY;
    if (*failed && (next.has_next != 0 || next.next != 0)) {
        put("an out-of-memory tick answered a next tick");
    }
    host->release_next(host->context, &next);
    host->release_refusal(host->context, &later);
}

/** Removes the newer plugin version a tick's update check installs, so each run's check installs it again. */
static void remove_the_newer_plugin(void) {
    char *folder = runtime_joined(cache, "bundles/a/1.1.0");
    CHECK(runtime_remove_tree(folder) == SPISOR_OK);
    spisor_memory_release(folder);
}

static void remove_the_ready_record(void) {
    char *path = processes_file(".ready.json");
    CHECK(runtime_remove_tree(path) == SPISOR_OK);
    spisor_memory_release(path);
}

/** Writes the loader's standard at its registered version, or removes it for NULL. */
static void write_the_standard(const char *standard) {
    if (standard != NULL) {
        write_in(cache, "bundles/" LOADER "/1.0.0/host.json", standard);
    } else {
        char *path = runtime_joined(cache, "bundles/" LOADER "/1.0.0/host.json");
        CHECK(runtime_remove_tree(path) == SPISOR_OK);
        spisor_memory_release(path);
    }
}

/** Removes the results folder, so each run writes its result where none stands. */
static void remove_the_results(void) {
    char *path = runtime_joined(state, "results");
    CHECK(runtime_remove_tree(path) == SPISOR_OK);
    spisor_memory_release(path);
}

/** Prints the result a run wrote, so a failure that wrote another differs from the clean run. */
static void put_the_result(void) {
    char *text = exists_in(state, "results/7-1.json") ? text_in(state, "results/7-1.json") : NULL;
    put(text == NULL ? "no result" : text);
    spisor_memory_release(text);
}

static void place_the_holders(int held) {
    char *path = processes_file(".json");
    if (held) {
        hold_the_loader();
    } else {
        CHECK(runtime_remove_tree(path) == SPISOR_OK);
    }
    spisor_memory_release(path);
}

/**
 * Starts the case's run with every allocation allowed, then fails allocation `attempt` of its later calls, 0 for
 * none, and stops it; *failed when a call answered OUT_OF_MEMORY, whose run then answers its failed exit code.
 */
static void run_progress(const progress_case *each, uint64_t attempt, int *failed, uint64_t *allocations) {
    const weivel_standard_host *host = host_definition();
    weivel_standard_host_plan plan;
    uint32_t exit_code = 999;
    char code[32];
    restore_kept_tree(loop_start);
    place_the_holders(each->held);
    remove_the_newer_plugin();
    remove_the_ready_record();
    remove_the_results();
    install_plugin("a", each->manifest == NULL ? PLUGIN_MANIFEST : each->manifest);
    write_the_standard(each->standard);
    start_empty(&plan, sizeof plan);
    *failed = 0;
    if (host->start(host->context, each->arguments, each->argument_count, &plan, NULL) != WEIVEL_STATUS_OK) {
        put("the start failed");
        return;
    }
    fail_allocation(failure_mode, attempt);
    tell_progress(each, &plan, failed);
    *allocations = spisor_memory_attempts();
    spisor_memory_fail_at(0);
    put_ready_record();
    put(exists_in(cache, "bundles/a/1.1.0/.stored.json") ? "installed" : "not installed");
    put_the_result();
    host->release_plan(host->context, &plan);
    if (host->stop(host->context, &exit_code, NULL) != WEIVEL_STATUS_OK) {
        put("the stop failed");
    }
    snprintf(code, sizeof code, "exit %u", (unsigned)exit_code);
    put(*failed ? "failed" : code);
    if (*failed && exit_code != RUNTIME_HOST_EXIT_FAILED) {
        put("an out-of-memory run did not fail");
    }
}

static int progress_failure_kept_nothing(const progress_case *each, const char *clean, uint64_t attempt,
                                         int64_t baseline, int failed) {
    if (spisor_memory_live_blocks() != baseline || run_record_count() != 0 || a_run_is_left()) {
        fprintf(stderr, "%s: failing allocation %llu left blocks, a run record or a run\n", each->label,
                (unsigned long long)attempt);
        return 0;
    }
    if (!failed && strcmp(printed, clean) != 0) {
        fprintf(stderr, "%s: failing allocation %llu answered \"%s\"; a clean run answers \"%s\"\n", each->label,
                (unsigned long long)attempt, printed, clean);
        return 0;
    }
    if (failed && strstr(printed, "did not fail") != NULL) {
        fprintf(stderr, "%s: failing allocation %llu: %s\n", each->label, (unsigned long long)attempt, printed);
        return 0;
    }
    return 1;
}

static uint64_t every_progress_failure(const void *progress, uint64_t failed_before) {
    const progress_case *each = progress;
    char clean[PRINT_CAPACITY];
    char expected[32];
    uint64_t allocations = 0;
    uint64_t attempt = 1;
    uint64_t made = 0;
    int ran_whole = 0;
    int failed = 0;
    printed[0] = '\0';
    run_progress(each, 0, &failed, &allocations);
    snprintf(clean, sizeof clean, "%s", printed);
    snprintf(expected, sizeof expected, "exit %u;", (unsigned)each->exit_code);
    if (failed || strstr(clean, expected) == NULL ||
        (each->published != NULL && strstr(clean, each->published) == NULL)) {
        fprintf(stderr, "%s: a clean run answered \"%s\"\n", each->label, clean);
        check_failures++;
    }
    if (is_failed_already(each->label, allocations, failed_before)) {
        return allocations;
    }
    for (; check_failures == 0 && !ran_whole; attempt++) {
        int64_t baseline = spisor_memory_live_blocks();
        printed[0] = '\0';
        run_progress(each, attempt, &failed, &made);
        ran_whole = ends_failure_loop(each->label, attempt, allocations, made >= attempt);
        if (!progress_failure_kept_nothing(each, clean, attempt, baseline, failed)) {
            check_failures++;
        }
    }
    printf("%s%s: %llu allocations, failures 1 to %llu checked\n", each->label,
           allocation_failure_mode_name(failure_mode), (unsigned long long)allocations,
           (unsigned long long)(attempt - 1));
    return allocations;
}

static void every_progress_failure_in_mode(const progress_case *each) {
    fail_first_and_repeated(every_progress_failure, each, PROGRESS_FOLDERS);
}

/** Tells the importing run its plugin started and ticks it, printing each answer and what it published. */
static void tell_importer(const weivel_standard_host_plan *plan, int *failed) {
    const weivel_standard_host *host = host_definition();
    weivel_standard_host_outcome outcome = {plan->plugins[0].manifest, WEIVEL_STANDARD_HOST_ACTIVATED, NULL};
    weivel_standard_host_next next = WEIVEL_INIT(weivel_standard_host_next);
    weivel_status status = host->started(host->context, &outcome, 1, NULL);
    put_status("started", status);
    if (status == WEIVEL_STATUS_OK) {
        status = host->tick(host->context, 1700000000000LL, &next, NULL);
        put_status("tick", status);
        host->release_next(host->context, &next);
    }
    *failed = status == WEIVEL_STATUS_OUT_OF_MEMORY;
}

#define IMPORTER_RECORD "processes/" LOADER "." LAYER_LANGUAGE ".ready.json"
#define NO_RECORD "no record"

/** An importing layer's start, and a part of the refusal its calls after that publish, NO_RECORD when they do not. */
typedef struct importer_case {
    start_case start;
    const char *published;
} importer_case;

/** What the importing run published, less the times and the process, which differ from run to run. */
static void put_importer_record(void) {
    if (!exists_in(state, IMPORTER_RECORD)) {
        put(NO_RECORD);
        return;
    }
    char *path = runtime_joined(state, IMPORTER_RECORD);
    cJSON *record = read_json_file(path);
    put(text_at(record, "refused"));
    cJSON_Delete(record);
    spisor_memory_release(path);
}

/** Runs the importing layer each starts, held by this process, failing allocation `attempt` of its calls after that. */
static void run_importer(const start_case *each, uint64_t attempt, int *failed, uint64_t *allocations) {
    const weivel_standard_host *host = host_definition();
    weivel_standard_host_plan plan;
    uint32_t exit_code = 0;
    char *held = runtime_joined(state, "processes/" LOADER "." LAYER_LANGUAGE ".json");
    char holders[64];
    restore_kept_tree(loop_start);
    snprintf(holders, sizeof holders, "{\"holders\":[%d],\"holderStarts\":[0]}", (int)current_process_id());
    write_file(held, holders);
    keep_front_door_alive();
    start_empty(&plan, sizeof plan);
    *failed = 0;
    if (host->start(host->context, each->arguments, each->argument_count, &plan, NULL) == WEIVEL_STATUS_OK) {
        fail_allocation(failure_mode, attempt);
        tell_importer(&plan, failed);
        *allocations = spisor_memory_attempts();
        spisor_memory_fail_at(0);
        put_importer_record();
        host->release_plan(host->context, &plan);
        CHECK(host->stop(host->context, &exit_code, NULL) == WEIVEL_STATUS_OK);
    } else {
        put("the start failed");
    }
    spisor_memory_release(held);
}

/**
 * Every failure of an importing layer's check that its crossings can be called, which finds no library and no exporter
 * listening here, and of its watch of the exporter.
 */
static uint64_t every_import_failure(const void *importer, uint64_t failed_before) {
    const importer_case *importing = importer;
    const start_case *each = &importing->start;
    char clean[PRINT_CAPACITY];
    uint64_t allocations = 0;
    uint64_t made = 0;
    int ran_whole = 0;
    int failed = 0;
    printed[0] = '\0';
    run_importer(each, 0, &failed, &allocations);
    snprintf(clean, sizeof clean, "%s", printed);
    CHECK(!failed && strstr(clean, importing->published) != NULL);
    if (is_failed_already(each->label, allocations, failed_before)) {
        return allocations;
    }
    for (uint64_t attempt = 1; check_failures == 0 && !ran_whole; attempt++) {
        int64_t baseline = spisor_memory_live_blocks();
        printed[0] = '\0';
        run_importer(each, attempt, &failed, &made);
        ran_whole = ends_failure_loop(each->label, attempt, allocations, made >= attempt);
        if (spisor_memory_live_blocks() != baseline || (!failed && strcmp(printed, clean) != 0)) {
            fprintf(stderr, "%s, its progress: failing allocation %llu left %lld blocks and answered \"%s\"\n",
                    each->label, (unsigned long long)attempt, (long long)(spisor_memory_live_blocks() - baseline),
                    printed);
            check_failures++;
        }
    }
    printf("%s, its progress%s: %llu allocations checked\n", each->label, allocation_failure_mode_name(failure_mode),
           (unsigned long long)allocations);
    return allocations;
}

static void every_importer_progress_failure(const importer_case *each) {
    fail_first_and_repeated(every_import_failure, each, PROGRESS_FOLDERS);
}

static uint64_t crossing_part(crossing_case each) {
    return (uint64_t)each * ALLOCATION_FAILURE_MODES + (uint64_t)failure_mode + 1;
}

/**
 * Every failure of a crossing layer's start: the fixture-one front door's, which makes the session's crossings and
 * exports, or as an anchor leaves out the TypeScript layer that needs its plugin, then the TypeScript layer's beside
 * it, which imports once the front door's ready record is published, as a process of the session and in-process, and is
 * refused once the front door runs inside its application.
 */
static void every_crossing_failure(failure_part part) {
    static const char *const exporting[2] = {"fixture-one", LOADER};
    static const char *const anchoring[3] = {"fixture-one", LOADER, "anchor"};
    static const char *const importing[2] = {LAYER_LANGUAGE, LOADER};
    static const char *const joining[3] = {LAYER_LANGUAGE, LOADER, "in-process"};
    const start_case exporters[] = {{"an exporting front door's start", exporting, 2, WEIVEL_STATUS_OK},
                                    {"a needed front door's anchor", anchoring, 3, WEIVEL_STATUS_OK}};
    const start_case apart = {"a layer that needs a plugin inside", importing, 2, WEIVEL_STATUS_REFUSED};
    const importer_case importers[] = {
        {{"an importing layer's start", importing, 2, WEIVEL_STATUS_OK}, "finds no provider of"},
        {{"an importing in-process start", joining, 3, WEIVEL_STATUS_OK}, NO_RECORD}};
    lay_out_exporting_front_door("out-of-memory-crossing");
    for (failure_mode = FAIL_ONE_ALLOCATION; failure_mode < ALLOCATION_FAILURE_MODES; failure_mode++) {
        for (size_t index = EXPORTING_START; index <= ANCHOR_START; index++) {
            if (runs_in_part(part, crossing_part((crossing_case)index))) {
                every_failure_in_mode(&exporters[index]);
            }
        }
    }
    cJSON *front = front_door_started();
    publish_front_door(front, (double)current_process_id(), NULL);
    records_beside = run_record_count();
    front_door_plan = value_at(front, "plan");
    for (failure_mode = FAIL_ONE_ALLOCATION; failure_mode < ALLOCATION_FAILURE_MODES; failure_mode++) {
        for (size_t index = IMPORTING_START; index <= IN_PROCESS_START; index++) {
            if (runs_in_part(part, crossing_part((crossing_case)index))) {
                every_failure_in_mode(&importers[index - IMPORTING_START].start);
                every_importer_progress_failure(&importers[index - IMPORTING_START]);
            }
        }
    }
    write_in(cache, "bundles/" LOADER "/1.0.0/host.json",
             "{\"plugins\": [\"provider\"], \"application\": {\"entry\": {\"runsInProcess\": true}}}");
    for (failure_mode = FAIL_ONE_ALLOCATION; failure_mode < ALLOCATION_FAILURE_MODES; failure_mode++) {
        if (runs_in_part(part, crossing_part(IN_PROCESS_START))) {
            every_failure_in_mode(&apart);
        }
    }
    runtime_hosts_start_undo(value_at(front, "plan"));
    cJSON_Delete(front);
    records_beside = 0;
    front_door_plan = NULL;
    finish_base();
}

static void every_failure_of_a_secret_action(void) {
    static const char *const unlock[6] = {LAYER_LANGUAGE, LOADER, "action", "a", "unlock", "{\"at\": \"home\"}"};
    static const char *const exposed[6] = {LAYER_LANGUAGE, LOADER, "action", "a", "unlock", "{\"key\": \"typed\"}"};
    const start_case cases[] = {{"an action start taking a secret", unlock, 6, WEIVEL_STATUS_OK},
                                {"an action start shown its secret", exposed, 6, WEIVEL_STATUS_REFUSED}};
    start_host_world("out-of-memory-secret");
    for (size_t index = 0; index < sizeof cases / sizeof cases[0]; index++) {
        for (failure_mode = FAIL_ONE_ALLOCATION; failure_mode < ALLOCATION_FAILURE_MODES; failure_mode++) {
            every_failure_in_mode(&cases[index]);
        }
    }
    finish_base();
}

static void every_failure_of_one_layer(failure_part part) {
    static const char *const serve[2] = {LAYER_LANGUAGE, LOADER};
    static const char *const undeclared[6] = {LAYER_LANGUAGE, LOADER, "action", "a", "wave", "{}"};
    int port = runtime_free_port_after(20000 + 1000 * (int)part.number);
    char port_setting[64];
    char address[64];
    char result_path[2048];
    const char *const with_result[7] = {LAYER_LANGUAGE, LOADER, "action", "a", "greet", "{\"name\": \"you\"}",
                                        result_path};
    const start_case cases[] = {{"a serve start and its stop", serve, 2, WEIVEL_STATUS_OK},
                                {"an action start and its stop", with_result, 7, WEIVEL_STATUS_OK},
                                {"an undeclared action's start", undeclared, 6, WEIVEL_STATUS_REFUSED}};
    const progress_case progress_cases[] = {
        {"a held serve run's started and tick", serve, 2, WEIVEL_STANDARD_HOST_ACTIVATED, 1, 0, NULL, NULL, NULL},
        {"a serve run's tick no holder keeps", serve, 2, WEIVEL_STANDARD_HOST_ACTIVATED, 0, 0, NULL, NULL, NULL},
        {"a serve run's refused plugin", serve, 2, WEIVEL_STANDARD_HOST_REFUSED, 0, 0, NULL, NULL, NULL},
        {"an action run's started and finished", with_result, 7, WEIVEL_STANDARD_HOST_ACTIVATED, 0, 0, NULL, NULL, NULL},
        {"a front door's environment", serve, 2, WEIVEL_STANDARD_HOST_ACTIVATED, 1, 0, LISTENING_MANIFEST,
         PROXY_STANDARD, address},
        {"a front door on a port the system picks", serve, 2, WEIVEL_STANDARD_HOST_ACTIVATED, 1, 0, ANY_PORT_MANIFEST,
         PROXY_STANDARD, NULL}};
    start_host_world("out-of-memory-host");
    snprintf(result_path, sizeof result_path, "%s/results/7-1.json", state);
    snprintf(port_setting, sizeof port_setting, "{\"proxy\": {\"port\": %d}}", port);
    snprintf(address, sizeof address, "\"http://127.0.0.1:%d\"", port);
    write_in(portable, "access/a.json", port_setting);
    list_plugin("a", "1.1.0", "1.1.0");
    write_catalog();
    for (failure_mode = FAIL_ONE_ALLOCATION; failure_mode < ALLOCATION_FAILURE_MODES; failure_mode++) {
        int runs_starts = runs_in_part(part, (uint64_t)failure_mode + 1);
        int runs_progress = runs_in_part(part, ALLOCATION_FAILURE_MODES + (uint64_t)failure_mode + 1);
        for (size_t index = 0; runs_starts && index < sizeof cases / sizeof cases[0]; index++) {
            every_failure_in_mode(&cases[index]);
        }
        for (size_t index = 0; runs_progress && index < sizeof progress_cases / sizeof progress_cases[0]; index++) {
            every_progress_failure_in_mode(&progress_cases[index]);
        }
    }
    finish_base();
}

/**
 * The runs of one layer, or with the word crossing those of layers that cross into each other, or
 * with the word secret those of an action that takes one.
 */
int main(int count, char **arguments) {
    spisor_json_use_library_allocator();
    runtime_host_run_await_checks(1);
    if (count > 1 && strcmp(arguments[1], "crossing") == 0) {
        every_crossing_failure(failure_part_named(&count, arguments, CROSSING_PARTS));
    } else if (count > 1 && strcmp(arguments[1], "secret") == 0) {
        every_failure_of_a_secret_action();
    } else {
        every_failure_of_one_layer(failure_part_named(&count, arguments, ONE_LAYER_PARTS));
    }
    return check_summary("out_of_memory_host_test");
}
