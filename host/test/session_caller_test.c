#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <fcntl.h>
#include <stdlib.h>

#include "child_process.h"
#include "cli/own_executable.h"
#include "pause.h"
#include "process_alive.h"
#include "record_head.h"
#include "session_in_process.h"
#include "session_look.h"
#include "spisor/json_allocation.h"
#include "spisor/lock.h"
#include "thread.h"

#if defined(_WIN32)
#include <io.h>
#define duplicate _dup
#define duplicate_to _dup2
#define close_file _close
#define file_number _fileno
#else
#include <unistd.h>
#define duplicate dup
#define duplicate_to dup2
#define close_file close
#define file_number fileno
#endif

/**
 * @file
 * What a session tells and asks whom it is opened for: every line goes to it and none to a stream, and a stop it
 * answers, first given by another thread, ends each wait. The layers are this process, or a program that only stands
 * there.
 */

#define STAND "stand"
#define STANDS_LONG "60000"
#define STOP_AFTER_MILLISECONDS 300
/** Below the ten seconds a layer has to be ready and to leave, so a wait that ends within it was ended by the stop. */
#define STOPPED_WITHIN_MILLISECONDS 8000.0

static runtime_launch_place place;

/**
 * What the caller heard, `<line>` or `<line>|<fix>`, and after it `|passing` for what is over once it was read, which
 * waits it wants ended, and who ran the front door when it ended the opening.
 */
typedef struct listener {
    cJSON *lines;
    spisor_mutex lock;
    int ends[2];
    int is_asked[2];
    double front_door;
} listener;

static void hear(void *heard, const char *line, const char *fix, int is_passing) {
    const char *parts[4] = {line, fix == NULL ? "" : "|", fix == NULL ? "" : fix, is_passing ? "|passing" : ""};
    char *entry = spisor_joined_text(parts, 4);
    cJSON_AddItemToArray(((listener *)heard)->lines, cJSON_CreateString(entry));
    spisor_memory_release(entry);
}

static int answer_stop(void *asked, runtime_wait wait) {
    listener *told = asked;
    spisor_mutex_lock(&told->lock);
    told->is_asked[wait] = 1;
    int is_ended = told->ends[wait];
    spisor_mutex_unlock(&told->lock);
    return is_ended;
}

static void end_wait(listener *told, runtime_wait wait) {
    spisor_mutex_lock(&told->lock);
    told->ends[wait] = 1;
    spisor_mutex_unlock(&told->lock);
}

static double front_door_process(void);

static void stop_opening(void *argument) {
    runtime_pause_milliseconds(STOP_AFTER_MILLISECONDS);
    ((listener *)argument)->front_door = front_door_process();
    end_wait(argument, RUNTIME_WAIT_OPENING);
}

static void stop_leaving(void *argument) {
    runtime_pause_milliseconds(STOP_AFTER_MILLISECONDS);
    end_wait(argument, RUNTIME_WAIT_LEAVING);
}

/** A front door that is this program again, only standing there, so one that is started is never ready. */
static cJSON *front_layer(void) {
    cJSON *layers = parsed_json("[{\"language\": \"c\", \"hostId\": \"" FRONT "\", \"arguments\": [\"" STAND
                                "\", \"" STANDS_LONG "\"], \"plugins\": {\"door\": \"1.0.0\"}}]");
    char *self = cli_own_executable();
    CHECK(cJSON_AddStringToObject(layers->child, "executable", self) != NULL);
    spisor_memory_release(self);
    return layers;
}

static launch_session session_for(const cJSON *layers, const runtime_caller *caller) {
    return (launch_session){.place = &place, .loader_id = FRONT, .layers = layers, .caller = caller,
                            .is_told_again = 1, .holder = (double)current_process_id()};
}

static child_process start_standing(const char *milliseconds) {
    const char *arguments[2] = {STAND, milliseconds};
    char *self = cli_own_executable();
    child_process child = start_child(self, arguments, 2, 0, NULL);
    CHECK(child.pid > 0);
    spisor_memory_release(self);
    return child;
}

static void write_holders_of(const runtime_holders_record *record) {
    char *problem = NULL;
    char *path = runtime_holders_path(state, FRONT, ".json", &problem);
    CHECK(runtime_write_holders(path, record) == SPISOR_OK);
    spisor_memory_release(path);
}

/** Adds to the ready record when its writer started, as a layer that writes its own does. */
static void prove_writer(double pid) {
    char path[1200];
    int out_of_memory = 0;
    snprintf(path, sizeof path, "%s/processes/%s.ready.json", state, FRONT);
    cJSON *record = runtime_read_ready_record(state, FRONT, &out_of_memory);
    CHECK(cJSON_AddNumberToObject(record, "started", runtime_process_start(pid)) != NULL);
    char *text = cJSON_PrintUnformatted(record);
    write_text(path, text);
    spisor_memory_release(text);
    cJSON_Delete(record);
}

/** Who runs the front door by its holders record, 0 for nobody. */
static double front_door_process(void) {
    char *problem = NULL;
    char *path = runtime_holders_path(state, FRONT, ".json", &problem);
    runtime_holders_record record = runtime_no_holders();
    CHECK(runtime_read_holders(path, &record));
    double pid = isnan(record.pid) ? 0 : record.pid;
    runtime_free_holders(&record);
    spisor_memory_release(path);
    return pid;
}

static void lay_serving(const child_process *child) {
    cJSON *session = parsed_json("{\"imports\": [], \"required\": [], \"run\": {}}");
    run_layer_as(FRONT, (double)child->pid, session);
    prove_writer((double)child->pid);
    cJSON_Delete(session);
}

/** Has the layer that serves name nobody that holds it, as one does before its plugins end. */
static void lay_leaving(void) {
    runtime_holders_record nobody = runtime_no_holders();
    write_holders_of(&nobody);
}

static void end_standing(child_process *child) {
    kill_child(child);
    runtime_withdraw_ready(state, FRONT, (double)child->pid);
    lay_leaving();
    release_child(child);
}

static double opened_for(launch_session *session, int *opened) {
    double since = runtime_clock_milliseconds();
    cJSON *refusal = NULL;
    *opened = runtime_open_session(session, &refusal);
    if (refusal != NULL) {
        fprintf(stderr, "refused: %s\n", cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(refusal, "message")));
    }
    cJSON_Delete(refusal);
    return runtime_clock_milliseconds() - since;
}

/** Opens a session while another thread ends the opening after a moment; how long that took. */
static double opened_until_stopped(listener *told, const char *label) {
    runtime_caller caller = {told, hear, answer_stop};
    cJSON *layers = front_layer();
    launch_session session = session_for(layers, &caller);
    runtime_thread thread;
    int opened = 1;
    CHECK(runtime_thread_start(&thread, stop_opening, told));
    double lasted = opened_for(&session, &opened);
    runtime_thread_join(&thread);
    if (opened || !told->is_asked[RUNTIME_WAIT_OPENING] || lasted < STOP_AFTER_MILLISECONDS / 2) {
        fprintf(stderr, "%s: opened %d after %g ms\n", label, opened, lasted);
        check_failures++;
    }
    if (opened) {
        runtime_close_session(&session);
    }
    cJSON_Delete(layers);
    return lasted;
}

static void a_stop_ends_the_wait_for_a_layer_and_leaves_none(void) {
    listener told = {.lines = cJSON_CreateArray(), .lock = SPISOR_MUTEX_INIT};
    CHECK(opened_until_stopped(&told, "a layer that is not ready") < STOPPED_WITHIN_MILLISECONDS);
    CHECK(told.front_door > 0);
    CHECK(wait_until(is_gone, &told.front_door, STOPPED_WITHIN_MILLISECONDS));
    cJSON_Delete(told.lines);
}

static void a_stop_ends_the_wait_for_another_launch(void) {
    listener told = {.lines = cJSON_CreateArray(), .lock = SPISOR_MUTEX_INIT};
    char *problem = NULL;
    char *path = runtime_holders_path(state, FRONT, RUNTIME_LAUNCH_LOCK_EXTENSION, &problem);
    spisor_lock *lock = NULL;
    CHECK(spisor_try_lock_file(path, &lock) == SPISOR_OK);
    CHECK(opened_until_stopped(&told, "the lock of another launch") < STOPPED_WITHIN_MILLISECONDS);
    spisor_unlock(lock);
    spisor_memory_release(path);
    cJSON_Delete(told.lines);
}

/** An opening that is called off starts nothing beside a layer that saves, and still gives that its time. */
static void a_layer_that_leaves_keeps_its_time_though_the_opening_is_ended(void) {
    listener told = {.lines = cJSON_CreateArray(), .lock = SPISOR_MUTEX_INIT};
    child_process child = start_standing("3000");
    lay_serving(&child);
    lay_leaving();
    double lasted = opened_until_stopped(&told, "a layer that leaves");
    CHECK(lasted > 1000 && lasted < STOPPED_WITHIN_MILLISECONDS && told.is_asked[RUNTIME_WAIT_LEAVING]);
    CHECK(!runtime_process_is_alive((double)child.pid));
    end_standing(&child);
    cJSON_Delete(told.lines);
}

static void a_stop_ends_the_wait_for_a_layer_that_leaves(void) {
    listener told = {.lines = cJSON_CreateArray(), .lock = SPISOR_MUTEX_INIT};
    runtime_caller caller = {&told, hear, answer_stop};
    cJSON *layers = front_layer();
    launch_session session = session_for(layers, &caller);
    child_process child = start_standing(STANDS_LONG);
    runtime_thread thread;
    int opened = 0;
    lay_serving(&child);
    (void)opened_for(&session, &opened);
    CHECK(opened);
    if (opened) {
        lay_leaving();
        CHECK(runtime_thread_start(&thread, stop_leaving, &told));
        double since = runtime_clock_milliseconds();
        runtime_close_session(&session);
        double lasted = runtime_clock_milliseconds() - since;
        runtime_thread_join(&thread);
        CHECK(lasted > STOP_AFTER_MILLISECONDS / 2 && lasted < STOPPED_WITHIN_MILLISECONDS);
        CHECK(told.is_asked[RUNTIME_WAIT_LEAVING]);
        CHECK(runtime_process_is_alive((double)child.pid));
    }
    end_standing(&child);
    cJSON_Delete(layers);
    cJSON_Delete(told.lines);
}

/** Both streams of this process led into one file while it is on. */
typedef struct led_streams {
    FILE *file;
    int output;
    int error;
} led_streams;

static led_streams lead_streams(const char *path) {
    led_streams led = {fopen(path, "wb+"), duplicate(1), duplicate(2)};
    CHECK(led.file != NULL && led.output >= 0 && led.error >= 0);
    fflush(stdout);
    fflush(stderr);
    CHECK(duplicate_to(file_number(led.file), 1) >= 0 && duplicate_to(file_number(led.file), 2) >= 0);
    return led;
}

/** Leads them back; how many bytes were written meanwhile. */
static long give_streams_back(led_streams *led) {
    fflush(stdout);
    fflush(stderr);
    duplicate_to(led->output, 1);
    duplicate_to(led->error, 2);
    close_file(led->output);
    close_file(led->error);
    fseek(led->file, 0, SEEK_END);
    long written = ftell(led->file);
    fclose(led->file);
    return written;
}

static const char *line_of(const listener *told, int index) {
    return cJSON_GetStringValue(cJSON_GetArrayItem(told->lines, index));
}

#define WITH_FIX "spisor: said while the application runs|close \\x1b[2Jit"

static void every_line_goes_to_the_caller_and_none_to_a_stream(void) {
    listener told = {.lines = cJSON_CreateArray(), .lock = SPISOR_MUTEX_INIT};
    runtime_caller caller = {&told, hear, answer_stop};
    cJSON *layers = front_layer();
    cJSON *warnings = parsed_json("[\"the key is old\\u001b[31m\"]");
    cJSON *record = parsed_json("{\"imports\": [], \"required\": [], \"run\": {}}");
    launch_session session = session_for(layers, &caller);
    runtime_processes_publication publication = {state, FRONT, (double)current_process_id(), NULL, NULL, NULL, 0, record,
                                                 warnings, 0, 0};
    const char *parts[1] = {"spisor: said while the application runs"};
    cJSON *refusal = NULL;
    char path[1200];
    int opened = 0;
    snprintf(path, sizeof path, "%s/streams.txt", state);
    run_layer(FRONT, record);
    CHECK(runtime_processes_ready(&publication, &refusal));
    led_streams led = lead_streams(path);
    (void)opened_for(&session, &opened);
    if (opened) {
        runtime_hold_for_application(&session, (double)current_process_id(), 0);
        runtime_tell(&session, parts, 1);
        runtime_tell_with_fix(&session, parts, 1, "close \x1b[2Jit");
        runtime_tell_for_now(&session, parts, 1);
        runtime_close_session(&session);
    }
    long written = give_streams_back(&led);
    CHECK(opened);
    CHECK(written == 0);
    CHECK(cJSON_GetArraySize(told.lines) == 6);
    check_text(line_of(&told, 0), "spisor: the key is old\\x1b[31m", "a layer's warning");
    check_text(line_of(&told, 1), parts[0], "a line said while the application runs");
    check_text(line_of(&told, 2), WITH_FIX, "one with what to do about it, as one entry");
    check_text(line_of(&told, 3), "spisor: said while the application runs|passing",
               "one that is over once it was read");
    check_text(line_of(&told, 4), parts[0], "the first line once more after it");
    check_text(line_of(&told, 5), WITH_FIX, "and the entry, still one");
    runtime_withdraw_ready(state, FRONT, (double)current_process_id());
    lay_leaving();
    cJSON_Delete(refusal);
    cJSON_Delete(record);
    cJSON_Delete(warnings);
    cJSON_Delete(layers);
    cJSON_Delete(told.lines);
}

int main(int count, char **arguments) {
    spisor_value_tree manifest;
    runtime_testing_install install;
    spisor_json_use_library_allocator();
    if (count > 2 && strcmp(arguments[1], STAND) == 0) {
        runtime_pause_milliseconds((unsigned)strtoul(arguments[2], NULL, 10));
        return 0;
    }
    memset(&place, 0, sizeof place);
    start_parent("caller");
    laid_out home = lay_loader(&manifest, &install);
    state = places.state;
    place.state = places.state;
    place.cache = places.cache;
    place.portable = places.portable;
    place.environment = parsed_json("{}");
    every_line_goes_to_the_caller_and_none_to_a_stream();
    a_stop_ends_the_wait_for_a_layer_and_leaves_none();
    a_stop_ends_the_wait_for_another_launch();
    a_layer_that_leaves_keeps_its_time_though_the_opening_is_ended();
    a_stop_ends_the_wait_for_a_layer_that_leaves();
    remove_wire();
    cJSON_Delete(place.environment);
    release(&home);
    spisor_value_release(&manifest);
    ((const runtime_places_definition *)runtime_places_definition_of())->release_answer(NULL, &places);
    finish_parent();
    return check_summary("session_caller_test");
}
