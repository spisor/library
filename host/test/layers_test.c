/**
 * @file
 * The layers of a session as a program of its own has them, through runtime's `layers.0`: this process opens, looks,
 * holds and closes, and the layers are those of a real install, the front door in one and the provider it calls in the
 * other.
 */

#include "session/session_world.h"

#include "answer_storage.h"
#include "cli/own_executable.h"
#include "json_members.h"
#include "launch_environment.h"
#include "layers_session.h"
#include "process_alive.h"
#include "runtime/layers.h"
#include "session_entry.h"
#include "session_layers.h"
#include "session_look.h"
#include "spisor/json_value.h"
#include "thread.h"

#if !defined(_WIN32)
#include <signal.h>

#include "unreaped_child.h"
#endif

#define STAND "stand"
#define STANDS_LONG "120000"
/** How long a session that is told to stop, or to close while nothing hangs, may take. */
#define STOPPED_WITHIN_MILLISECONDS 8000.0
#define VERSION "1.0.0"

/**
 * Whom the session is opened for: what it heard, the wait it wants ended once the front door runs, whether it is kept
 * in a say while `is_shut`, and how often it was asked.
 */
typedef struct listener {
    const host_world *world;
    spisor_mutex lock;
    runtime_condition changed;
    char heard[8192];
    int is_shut;
    int is_kept;
    int is_inside;
    int ends_opening;
    volatile int asked;
    double front_door;
} listener;

static const runtime_layers_definition *service(void) {
    return runtime_layers_definition_of();
}

static spisor_status hear(void *context, const char *line, const char *fix, uint32_t is_passing) {
    listener *told = context;
    (void)is_passing;
    spisor_mutex_lock(&told->lock);
    told->is_inside = told->is_shut;
    while (told->is_shut) {
        runtime_condition_wait(&told->changed, &told->lock);
    }
    size_t used = strlen(told->heard);
    snprintf(told->heard + used, sizeof told->heard - used, "%s%s%s\n", line, fix == NULL ? "" : "|",
             fix == NULL ? "" : fix);
    spisor_mutex_unlock(&told->lock);
    return SPISOR_OK;
}

static void set_gate(listener *told, int is_shut) {
    spisor_mutex_lock(&told->lock);
    told->is_shut = is_shut;
    runtime_condition_wake_all(&told->changed);
    spisor_mutex_unlock(&told->lock);
}

static int is_say_kept(listener *told) {
    spisor_mutex_lock(&told->lock);
    int is_kept = told->is_inside;
    spisor_mutex_unlock(&told->lock);
    return is_kept;
}

static spisor_status answer_stop(void *context, uint32_t wait) {
    listener *told = context;
    told->asked++;
    if (told->ends_opening && wait == RUNTIME_LAYERS_WAIT_OPENING && told->front_door == 0) {
        told->front_door = (double)layer_pid(told->world, LOADER_ID);
    }
    return told->ends_opening && told->front_door != 0 ? SPISOR_REFUSED : SPISOR_OK;
}

static listener new_listener(const host_world *world) {
    return (listener){.world = world, .lock = SPISOR_MUTEX_INIT, .changed = RUNTIME_CONDITION_INIT};
}

/** Opens the session of the world's loader at version. */
static spisor_status open_for(const host_world *world, listener *told, const char *version,
                              runtime_layers_open_answer *answer, spisor_refusal *refusal) {
    cJSON *environment = world_environment(world);
    size_t count = 0;
    runtime_variable *variables = runtime_variables_of_json(environment, &count);
    runtime_layers_open_argument argument = {sizeof argument, LOADER_ID, version, world->base.portable,
                                             world->base.state, world->base.cache, variables, count, (uint32_t)told->is_kept};
    runtime_layers_caller caller = {sizeof caller, told, hear, answer_stop};
    spisor_status status = service()->open(service()->context, &argument, &caller, answer, refusal);
    spisor_memory_release(variables);
    cJSON_Delete(environment);
    return status;
}

static runtime_layers_session *open_session(const host_world *world, listener *told) {
    runtime_layers_open_answer answer = SPISOR_INIT(runtime_layers_open_answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    spisor_status status = open_for(world, told, VERSION, &answer, &refusal);
    if (status != SPISOR_OK || answer.is_stopped || answer.session == NULL) {
        fprintf(stderr, "not opened, %d: %s\n", (int)status, refusal.detail == NULL ? "" : refusal.detail);
        check_failures++;
    }
    CHECK(!answer.front_door.is_missing);
    runtime_layers_session *session = answer.session;
    service()->release_open_answer(service()->context, &answer);
    service()->release_open_answer(service()->context, &answer);
    service()->release_refusal(service()->context, &refusal);
    service()->release_refusal(service()->context, &refusal);
    return session;
}

static runtime_layers_look_answer look_at(runtime_layers_session *session) {
    runtime_layers_look_answer looked = SPISOR_INIT(runtime_layers_look_answer);
    CHECK(service()->look(service()->context, session, &looked, NULL) == SPISOR_OK);
    return looked;
}

static void release_look(runtime_layers_look_answer *looked) {
    service()->release_look_answer(service()->context, looked);
}

/** The number of the run of language's layer, 0 while it does not serve. */
static uint32_t run_of(const runtime_layers_look_answer *looked, const char *language) {
    for (size_t index = 0; index < looked->layer_count; index++) {
        if (strcmp(looked->layers[index].language, language) == 0) {
            return looked->layers[index].run;
        }
    }
    return 0;
}

static const runtime_layers_plugin *plugin_of(const runtime_layers_look_answer *looked, const char *id) {
    for (size_t index = 0; index < looked->plugin_count; index++) {
        if (strcmp(looked->plugins[index].id, id) == 0) {
            return &looked->plugins[index];
        }
    }
    return NULL;
}

static int stands(const runtime_layers_look_answer *looked, const char *id, uint32_t standing) {
    const runtime_layers_plugin *plugin = plugin_of(looked, id);
    return plugin != NULL && plugin->standing == standing;
}

static void expect_offers(const runtime_layers_look_answer *looked, const char *id, const char *offered) {
    const runtime_layers_plugin *plugin = plugin_of(looked, id);
    CHECK(plugin != NULL && plugin->is_known);
    CHECK(plugin != NULL && plugin->offer_count == 1 && strcmp(plugin->offers[0], offered) == 0);
}

/** Waits until id stands so, as often as is looked; 0 when it does not. */
static int comes_to_stand(runtime_layers_session *session, const char *id, uint32_t standing) {
    double since = runtime_now_milliseconds();
    int is_so = 0;
    while (!is_so && runtime_now_milliseconds() - since < 2 * REPAIR_MILLISECONDS) {
        runtime_layers_look_answer looked = look_at(session);
        is_so = stands(&looked, id, standing);
        release_look(&looked);
        runtime_pause_milliseconds(is_so ? 0 : 10);
    }
    return is_so;
}

static void close_session(runtime_layers_session *session) {
    CHECK(service()->close(service()->context, session, NULL) == SPISOR_OK);
}

static void release_session(runtime_layers_session *session) {
    service()->release_session(service()->context, session);
}

static child_process start_standing(void) {
    const char *arguments[2] = {STAND, STANDS_LONG};
    char *self = cli_own_executable();
    child_process child = start_child(self, arguments, 2, 0, NULL);
    CHECK(child.pid > 0);
    spisor_memory_release(self);
    return child;
}

static void expect_second_is_refused(const host_world *world, listener *told) {
    runtime_layers_open_answer answer = SPISOR_INIT(runtime_layers_open_answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    CHECK(open_for(world, told, VERSION, &answer, &refusal) == SPISOR_REFUSED);
    CHECK(answer.session == NULL && answer.storage == NULL);
    expect_contains(refusal.detail, "one at a time", "a second session of one process");
    service()->release_refusal(service()->context, &refusal);
}

static void expect_nothing_after_close(runtime_layers_session *session) {
    runtime_layers_look_answer looked = SPISOR_INIT(runtime_layers_look_answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    CHECK(service()->look(service()->context, session, &looked, &refusal) == SPISOR_REFUSED);
    service()->release_refusal(service()->context, &refusal);
    CHECK(service()->hold_for(service()->context, session, 1, &refusal) == SPISOR_REFUSED);
    expect_contains(refusal.detail, "closed", "a hold of a closed session");
    service()->release_refusal(service()->context, &refusal);
    close_session(session);
}

static int is_held(const host_world *world, double process) {
    return runtime_is_held_by(world->base.state, PROVIDER_IDENTITY, process) &&
           runtime_is_held_by(world->base.state, LOADER_ID, process);
}

static void expect_hold_refused(runtime_layers_session *session, int64_t process, const char *why) {
    char named[32];
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    snprintf(named, sizeof named, "process %lld ", (long long)process);
    CHECK(service()->hold_for(service()->context, session, process, &refusal) == SPISOR_REFUSED);
    expect_contains(refusal.detail, named, "whom a refused hold names");
    expect_contains(refusal.detail, why, "why a hold is refused");
    CHECK(refusal.fix != NULL);
    service()->release_refusal(service()->context, &refusal);
}

static int64_t ended_process(void) {
    child_process ended = start_standing();
    int64_t process = (int64_t)ended.pid;
    kill_child(&ended);
    release_child(&ended);
    CHECK(gone_within((long)process, STOP_ALLOWANCE));
    return process;
}

/** An application is a child of this process, so it may have ended with nobody having waited for it yet. */
static void expect_unreaped_refused(runtime_layers_session *session) {
#if defined(_WIN32)
    (void)session;
#else
    pid_t child = end_unreaped_child();
    expect_hold_refused(session, child, "does not run any more");
    reap_child(child);
#endif
}

/** Else the session's own hold goes with the next one, or a process that got an ended one's id keeps the layers. */
static void a_session_is_held_for_one_running_process_at_a_time_beside_this_one(void) {
    host_world world;
    install_session_world(&world, "service-holds");
    listener told = new_listener(&world);
    runtime_layers_session *session = open_session(&world, &told);
    double own = session->launch.holder;
    child_process first = start_standing();
    child_process second = start_standing();
    expect_hold_refused(session, (int64_t)own, "is this program");
    expect_hold_refused(session, ended_process(), "does not run any more");
    expect_unreaped_refused(session);
    CHECK(service()->hold_for(service()->context, session, (int64_t)first.pid, NULL) == SPISOR_OK);
    CHECK(is_held(&world, (double)first.pid) && is_held(&world, own));
    CHECK(service()->hold_for(service()->context, session, (int64_t)second.pid, NULL) == SPISOR_OK);
    CHECK(is_held(&world, (double)second.pid) && is_held(&world, own));
    CHECK(!runtime_is_held_by(world.base.state, PROVIDER_IDENTITY, (double)first.pid));
    CHECK(!runtime_is_held_by(world.base.state, LOADER_ID, (double)first.pid));
    double since = runtime_process_start((double)first.pid);
    CHECK(since != 0);
    runtime_hold_layers_for(session, (double)first.pid, since - 3600000);
    CHECK(!runtime_is_held_by(world.base.state, PROVIDER_IDENTITY, (double)first.pid));
    close_session(session);
    release_session(session);
    kill_child(&first);
    release_child(&first);
    kill_child(&second);
    release_child(&second);
    end_world(&world);
}

/** A caller that calls its session from inside what the session calls, once in each of them. */
typedef struct inner_caller {
    runtime_layers_session *session;
    int refused_in_say;
    int refused_in_ask;
    int said;
    int asked;
} inner_caller;

/** How many of the calls a session refuses from inside were refused, 4 for all of them. */
static int refused_inside(runtime_layers_session *session) {
    runtime_layers_look_answer looked = SPISOR_INIT(runtime_layers_look_answer);
    runtime_layers_open_answer answer = SPISOR_INIT(runtime_layers_open_answer);
    runtime_layers_open_argument argument = {sizeof argument, LOADER_ID, VERSION, NULL, NULL, NULL, NULL, 0, 0};
    runtime_layers_caller caller = {sizeof caller, NULL, hear, answer_stop};
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    int refused = service()->close(service()->context, session, &refusal) == SPISOR_REFUSED;
    expect_contains(refusal.detail, "from inside", "a call from inside");
    service()->release_refusal(service()->context, &refusal);
    refused += service()->look(service()->context, session, &looked, NULL) == SPISOR_REFUSED;
    refused += service()->hold_for(service()->context, session, 1, NULL) == SPISOR_REFUSED;
    refused += service()->open(service()->context, &argument, &caller, &answer, NULL) == SPISOR_REFUSED;
    service()->release_session(service()->context, session);
    return refused;
}

static spisor_status call_in_say(void *context, const char *line, const char *fix, uint32_t is_passing) {
    inner_caller *caller = context;
    (void)line;
    (void)fix;
    (void)is_passing;
    if (caller->session != NULL && caller->said++ == 0) {
        caller->refused_in_say = refused_inside(caller->session);
    }
    return SPISOR_OK;
}

static spisor_status call_in_ask(void *context, uint32_t wait) {
    inner_caller *caller = context;
    if (caller->session != NULL && wait == RUNTIME_LAYERS_WAIT_LEAVING && caller->asked++ == 0) {
        caller->refused_in_ask = refused_inside(caller->session);
    }
    return SPISOR_OK;
}

/** Such a call would wait for itself for ever, or close a session that is being closed. */
static void a_call_from_inside_say_or_a_question_is_refused(void) {
    host_world world;
    const char *parts[1] = {"spisor: said while the session is open"};
    install_session_world(&world, "service-inside");
    inner_caller inner = {0};
    size_t count = 0;
    cJSON *environment = world_environment(&world);
    runtime_variable *variables = runtime_variables_of_json(environment, &count);
    runtime_layers_open_argument argument = {sizeof argument, LOADER_ID, VERSION, world.base.portable, world.base.state,
                                             world.base.cache, variables, count, 0};
    runtime_layers_caller caller = {sizeof caller, &inner, call_in_say, call_in_ask};
    runtime_layers_open_answer answer = SPISOR_INIT(runtime_layers_open_answer);
    CHECK(service()->open(service()->context, &argument, &caller, &answer, NULL) == SPISOR_OK);
    inner.session = answer.session;
    runtime_tell(&inner.session->launch, parts, 1);
    runtime_await_all_said(inner.session);
    CHECK(inner.refused_in_say == 4);
    write_in(world.base.root, "activations.txt." PROVIDER ".leave", "500");
    close_session(inner.session);
    CHECK(inner.asked > 0 && inner.refused_in_ask == 4);
    expect_nothing_after_close(inner.session);
    release_session(inner.session);
    service()->release_open_answer(service()->context, &answer);
    spisor_memory_release(variables);
    cJSON_Delete(environment);
    end_world(&world);
}

/** A release never waits, so it cannot close: what is still open stays so, and goes on. */
static void an_open_session_is_not_released(void) {
    host_world world;
    long process = 0;
    install_session_world(&world, "service-open");
    listener told = new_listener(&world);
    runtime_layers_session *session = open_session(&world, &told);
    release_session(session);
    CHECK(reaches_the_provider(&process));
    expect_second_is_refused(&world, &told);
    close_session(session);
    release_session(session);
    end_world(&world);
}

static void write_slowly(void *context, const char *line, const char *fix, int is_passing) {
    (void)line;
    (void)fix;
    (void)is_passing;
    runtime_pause_milliseconds(300);
    ++*(volatile int *)context;
}

static int go_on(void *context, runtime_wait wait) {
    (void)context;
    (void)wait;
    return 0;
}

/** Else a warning lands on the screen of the application, or below the refusal it explains. */
static void everything_is_told_before_the_application_starts_or_is_refused(void) {
    host_world world;
    const char *parts[1] = {"spisor: a warning"};
    volatile int written = 0;
    install_session_world(&world, "service-told");
    cJSON *environment = world_environment(&world);
    runtime_caller caller = {(void *)&written, write_slowly, go_on};
    runtime_layers_opening opening = {.caller = &caller, .environment = environment, .portable = world.base.portable,
                                      .state = world.base.state, .cache = world.base.cache, .loader_id = LOADER_ID,
                                      .is_watched_later = 1};
    runtime_layers_session *session = NULL;
    cJSON *refusal = NULL;
    CHECK(runtime_open_layers(&opening, &session, &refusal) == RUNTIME_LAYERS_OPENED);
    loader_start loader = {cJSON_CreateObject(), cJSON_CreateArray(),
                           cJSON_Parse("{\"application\": {\"proxy\": {\"baseUrlVariable\": \"ACME_URL\"}}}"), NULL};
    launch_models models;
    int before = written;
    runtime_tell(&session->launch, parts, 1);
    runtime_tell(&session->launch, parts, 1);
    cJSON *handed = host_session_environment(session, &loader, &models, &refusal);
    CHECK(handed == NULL && refusal != NULL);
    CHECK(written == before + 2);
    host_end_launch_models(&models);
    cJSON_Delete(handed);
    cJSON_Delete(refusal);
    cJSON_Delete(loader.standard);
    cJSON_Delete(loader.plugins);
    cJSON_Delete(loader.registration);
    runtime_free_layers_session(session);
    cJSON_Delete(environment);
    end_world(&world);
}

/** Opens a session while the layer of the last one takes its time to leave, and gives what was said of that. */
static void expect_said_of_leaving(int is_kept, const char *label) {
    host_world world;
    window last;
    install_session_world(&world, label);
    listener told = new_listener(&world);
    told.is_kept = is_kept;
    write_in(world.base.root, "activations.txt." PROVIDER ".leave", "4000");
    open_window(&world, &last, "last");
    close_window(&world, &last);
    CHECK(begins_to_leave(&world, "activations.txt", PROVIDER));
    write_in(world.base.root, "activations.txt." PROVIDER ".leave", "0");
    runtime_layers_session *session = open_session(&world, &told);
    close_session(session);
    release_session(session);
    expect_contains(told.heard, "as it may be saving something", label);
    CHECK((strstr(told.heard, "Ctrl+C") == NULL) == is_kept);
    end_world(&world);
}

static void a_kept_session_offers_nobody_to_end_a_wait(void) {
    expect_said_of_leaving(1, "service-kept");
    expect_said_of_leaving(0, "service-unkept");
}

static void a_session_is_opened_looked_at_held_and_closed(void) {
    host_world world;
    long process = 0;
    install_session_world(&world, "service");
    listener told = new_listener(&world);
    runtime_layers_session *session = open_session(&world, &told);
    CHECK(reaches_the_provider(&process));
    expect_second_is_refused(&world, &told);
    runtime_layers_look_answer looked = look_at(session);
    CHECK(looked.layer_count == 2 && run_of(&looked, "c") == 1 && run_of(&looked, SECOND_LANGUAGE) == 1);
    CHECK(stands(&looked, CONSUMER, RUNTIME_LAYERS_SERVES) && stands(&looked, PROVIDER, RUNTIME_LAYERS_SERVES));
    expect_offers(&looked, PROVIDER, "session.numbers");
    release_look(&looked);
    release_look(&looked);
    looked = look_at(session);
    CHECK(run_of(&looked, "c") == 1 && run_of(&looked, SECOND_LANGUAGE) == 1);
    release_look(&looked);
    child_process application = start_standing();
    CHECK(service()->hold_for(service()->context, session, (int64_t)application.pid, NULL) == SPISOR_OK);
    CHECK(runtime_is_held_by(world.base.state, PROVIDER_IDENTITY, (double)application.pid));
    long front = layer_pid(&world, LOADER_ID);
    close_session(session);
    expect_nothing_after_close(session);
    CHECK(!runtime_is_held_by(world.base.state, PROVIDER_IDENTITY, (double)application.pid));
    expect_session_ended(&world, front, process);
    release_session(session);
    kill_child(&application);
    release_child(&application);
    end_world(&world);
}

static void a_stop_ends_an_opening_and_leaves_no_layer(void) {
    host_world world;
    install_session_world(&world, "service-stop");
    listener told = new_listener(&world);
    runtime_layers_open_answer answer = SPISOR_INIT(runtime_layers_open_answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    told.ends_opening = 1;
    write_in(world.base.root, "activations.txt." CONSUMER ".slow", "30000");
    double since = runtime_now_milliseconds();
    CHECK(open_for(&world, &told, VERSION, &answer, &refusal) == SPISOR_OK);
    CHECK(runtime_now_milliseconds() - since < START_TIMEOUT);
    CHECK(answer.is_stopped == 1 && answer.session == NULL && answer.front_door.address == NULL);
    CHECK(told.front_door != 0 && gone_within((long)told.front_door, STOP_ALLOWANCE));
    service()->release_open_answer(service()->context, &answer);
    service()->release_refusal(service()->context, &refusal);
    end_world(&world);
}

/**
 * @implNote What a start records of a loader is written as it switches, so a refusal that came later would show there.
 */
static void a_version_that_is_not_in_use_is_refused_and_nothing_switched(void) {
    host_world world;
    install_session_world(&world, "service-version");
    listener told = new_listener(&world);
    runtime_layers_open_answer answer = SPISOR_INIT(runtime_layers_open_answer);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    char *path = runtime_joined(world.base.state, "bundles/" LOADER_ID ".json");
    char *before = read_text_file(path);
    CHECK(open_for(&world, &told, "0.9.0", &answer, &refusal) == SPISOR_REFUSED);
    check_text(refusal.fix, "start it again", "what to do about it");
    CHECK(answer.session == NULL && layer_pid(&world, LOADER_ID) == 0);
    char *after = read_text_file(path);
    CHECK((before == NULL) == (after == NULL) && (before == NULL || strcmp(before, after) == 0));
    spisor_memory_release(after);
    spisor_memory_release(before);
    spisor_memory_release(path);
    service()->release_refusal(service()->context, &refusal);
    end_world(&world);
}

/** A layer that ended is waited for and serves again as another run. */
static void a_layer_that_ended_comes_back_as_another_run(void) {
    host_world world;
    install_session_world(&world, "service-run");
    listener told = new_listener(&world);
    runtime_layers_session *session = open_session(&world, &told);
    runtime_layers_look_answer looked = look_at(session);
    uint32_t before = run_of(&looked, SECOND_LANGUAGE);
    release_look(&looked);
    kill_pid(layer_pid(&world, PROVIDER_IDENTITY));
    CHECK(comes_to_stand(session, PROVIDER, RUNTIME_LAYERS_AWAITED));
    CHECK(comes_to_stand(session, PROVIDER, RUNTIME_LAYERS_SERVES));
    CHECK(repaired_after() >= 0);
    looked = look_at(session);
    CHECK(run_of(&looked, SECOND_LANGUAGE) > before);
    release_look(&looked);
    close_session(session);
    release_session(session);
    end_world(&world);
}

/** Looks without a pause until the plugin id stands so; 0 when it does not. */
static int comes_to_stand_unpaused(runtime_layers_session *session, const char *id, uint32_t standing) {
    double since = runtime_now_milliseconds();
    int is_so = 0;
    while (!is_so && check_failures == 0 && runtime_now_milliseconds() - since < 2 * REPAIR_MILLISECONDS) {
        runtime_layers_look_answer looked = look_at(session);
        is_so = stands(&looked, id, standing);
        release_look(&looked);
    }
    return is_so;
}

/** @implNote Each start of the front door replaces the list of layers, from the second on one that is freed by it. */
static void a_look_goes_on_while_the_front_door_is_started_again(void) {
    host_world world;
    install_session_world(&world, "service-front");
    listener told = new_listener(&world);
    runtime_layers_session *session = open_session(&world, &told);
    for (int round = 0; round < 3; round++) {
        kill_pid(layer_pid(&world, LOADER_ID));
        CHECK(comes_to_stand_unpaused(session, CONSUMER, RUNTIME_LAYERS_AWAITED));
        CHECK(comes_to_stand_unpaused(session, CONSUMER, RUNTIME_LAYERS_SERVES));
    }
    close_session(session);
    release_session(session);
    end_world(&world);
}

static void open_and_close(void *context) {
    listener *told = context;
    runtime_layers_session *session = open_session(told->world, told);
    close_session(session);
    release_session(session);
}

/** @implNote A session that forms waits with the launch lock held for the layer of the last one to leave, and says so. */
static void a_say_that_does_not_return_keeps_no_other_launch_from_forming_the_session(void) {
    host_world world;
    window last;
    window other;
    runtime_thread opener;
    install_session_world(&world, "service-say");
    listener told = new_listener(&world);
    write_in(world.base.root, "activations.txt." PROVIDER ".leave", "6000");
    open_window(&world, &last, "last");
    close_window(&world, &last);
    CHECK(begins_to_leave(&world, "activations.txt", PROVIDER));
    write_in(world.base.root, "activations.txt." PROVIDER ".leave", "0");
    set_gate(&told, 1);
    CHECK(runtime_thread_start(&opener, open_and_close, &told));
    double since = runtime_now_milliseconds();
    while (!is_say_kept(&told) && runtime_now_milliseconds() - since < START_TIMEOUT) {
        runtime_pause_milliseconds(10);
    }
    CHECK(is_say_kept(&told));
    open_window(&world, &other, "beside");
    close_window(&world, &other);
    CHECK(is_say_kept(&told));
    set_gate(&told, 0);
    runtime_thread_join(&opener);
    expect_contains(told.heard, PROVIDER, "what was said while nobody took it");
    end_world(&world);
}

/** Else what the repair starts after the close would stay without anybody to hold it. */
static void a_close_during_a_repair_leaves_no_layer(void) {
    host_world world;
    install_session_world(&world, "service-repair");
    listener told = new_listener(&world);
    runtime_layers_session *session = open_session(&world, &told);
    write_in(world.base.root, "activations.txt." PROVIDER ".slow", "3000");
    long front = layer_pid(&world, LOADER_ID);
    kill_pid(layer_pid(&world, PROVIDER_IDENTITY));
    CHECK(comes_to_stand(session, PROVIDER, RUNTIME_LAYERS_AWAITED));
    double since = runtime_now_milliseconds();
    while (layer_pid(&world, PROVIDER_IDENTITY) == 0 && runtime_now_milliseconds() - since < REPAIR_MILLISECONDS) {
        runtime_pause_milliseconds(10);
    }
    long again = layer_pid(&world, PROVIDER_IDENTITY);
    CHECK(again != 0);
    close_session(session);
    release_session(session);
    expect_session_ended(&world, front, again);
    end_world(&world);
}

static void what_is_enabled_since_is_told_apart(void) {
    host_world world;
    const char *extra[] = {"--plugin", OWN_PROVIDER, NULL};
    install_session_world(&world, "service-since");
    listener told = new_listener(&world);
    runtime_layers_session *session = open_session(&world, &told);
    set_portable(&world.base, "plugins." OWN_PROVIDER ".enabled", cJSON_CreateTrue());
    runtime_layers_look_answer looked = look_at(session);
    CHECK(stands(&looked, OWN_PROVIDER, RUNTIME_LAYERS_NOT_INSTALLED));
    CHECK(plugin_of(&looked, OWN_PROVIDER) != NULL && !plugin_of(&looked, OWN_PROVIDER)->is_known);
    release_look(&looked);
    CHECK(world_install(&world, extra, world.bin) == 0);
    looked = look_at(session);
    CHECK(stands(&looked, OWN_PROVIDER, RUNTIME_LAYERS_INSTALLED_SINCE));
    expect_offers(&looked, OWN_PROVIDER, "session.numbers");
    CHECK(stands(&looked, PROVIDER, RUNTIME_LAYERS_SERVES));
    release_look(&looked);
    close_session(session);
    release_session(session);
    end_world(&world);
}

/** Installs the front door as version, whose description says that number wherever it speaks of settings. */
static void install_front_door(host_world *world, const char *version) {
    char described[512];
    snprintf(described, sizeof described,
             "{\"consumes\": [\"session.numbers\"]}, \"config\": {\"defaults\": {\"mark\": \"%s\"}}, "
             "\"access\": [{\"kind\": \"network\", \"target\": \"%s\", \"mode\": \"connect\", \"why\": \"to ask\"}]",
             version, version);
    list_numbers_plugin(world, CONSUMER, version, "c", described);
    write_catalog(&world->base);
    CHECK(world_install(world, NULL, world->bin) == 0);
}

#define DOOR_AUTHORIZATION "Bearer acme-placeholder"

/** Installs the front door as version, which lets in only who has the session's secret at the port it listens on. */
static void install_guarded_door(host_world *world, const char *version) {
    char described[1024];
    snprintf(described, sizeof described,
             "{\"consumes\": [\"session.numbers\"]}, \"config\": {\"defaults\": {\"port\": %u, \"key\": \"" DOOR_AUTHORIZATION
             "\"}}, \"access\": [{\"kind\": \"port\", \"target\": \"setting:port\", \"mode\": \"listen\", \"why\": \"to "
             "serve\"}], \"frontDoor\": {\"placeholderAuthorization\": \"setting:key\", \"entry\": \"path\"}",
             (unsigned)front_door_port);
    list_numbers_plugin(world, CONSUMER, version, "c", described);
    write_catalog(&world->base);
    CHECK(world_install(world, NULL, world->bin) == 0);
}

static int is_overwritten(const char *text, size_t length) {
    for (size_t index = 0; index < length; index++) {
        if (text[index] != 0) {
            return 0;
        }
    }
    return length > 0;
}

/** @implNote The answer released is one of this test's own storage, since what the service freed cannot be read. */
static void a_released_answer_keeps_no_secret(void) {
    char asked[] = "http://127.0.0.1:1/secret";
    char authorization[] = DOOR_AUTHORIZATION;
    runtime_layers_open_answer answer = SPISOR_INIT(runtime_layers_open_answer);
    CHECK(runtime_start_storage(&answer.storage) == SPISOR_OK);
    answer.front_door.asked_address = asked;
    answer.front_door.authorization = authorization;
    service()->release_open_answer(service()->context, &answer);
    CHECK(is_overwritten(asked, sizeof asked - 1) && is_overwritten(authorization, sizeof authorization - 1));
    CHECK(answer.storage == NULL && answer.front_door.asked_address == NULL);
}

static void a_guarded_front_door_is_told_with_its_secret_apart(void) {
    host_world world;
    char address[64];
    int out_of_memory = 0;
    install_session_world(&world, "service-guarded");
    install_guarded_door(&world, "1.1.0");
    listener told = new_listener(&world);
    runtime_layers_open_answer answer = SPISOR_INIT(runtime_layers_open_answer);
    CHECK(open_for(&world, &told, VERSION, &answer, NULL) == SPISOR_OK && answer.session != NULL);
    char *entry = runtime_read_entry(world.base.state, LOADER_ID, &out_of_memory);
    CHECK(entry != NULL && strlen(entry) == RUNTIME_ENTRY_DIGITS);
    char *asked = entry == NULL ? NULL : runtime_address_with_entry(answer.front_door.address, entry);
    snprintf(address, sizeof address, "http://127.0.0.1:%u", (unsigned)front_door_port);
    check_text(answer.front_door.address, address, "the address for people");
    check_text(answer.front_door.asked_address, asked, "the address for the application");
    CHECK(entry != NULL && answer.front_door.asked_address != NULL &&
          strstr(answer.front_door.asked_address, entry) != NULL);
    check_text(answer.front_door.authorization, DOOR_AUTHORIZATION, "the authorization");
    CHECK(answer.front_door.why_missing == NULL);
    runtime_free_entry(asked);
    runtime_free_entry(entry);
    runtime_layers_session *session = answer.session;
    service()->release_open_answer(service()->context, &answer);
    close_session(session);
    release_session(session);
    end_world(&world);
}

/**
 * The version a start left can be gone back to, which a second switch of the same start would forget.
 *
 * @implNote The second window joins the layers of the first, since a layer that starts switches too.
 */
static void a_launch_switches_versions_once(void) {
    host_world world;
    window opened;
    window joining;
    install_session_world(&world, "service-once");
    install_front_door(&world, "1.1.0");
    open_window(&world, &opened, "before");
    set_portable(&world.base, "plugins." CONSUMER ".pin", cJSON_CreateString("1.0.0"));
    open_window(&world, &joining, "since");
    cJSON *recorded = json_in(world.base.state, "bundles/" LOADER_ID ".json");
    const cJSON *rollback = cJSON_GetObjectItemCaseSensitive(recorded, "rollback");
    check_text(text_at(rollback, CONSUMER), "1.1.0", "the version before, kept to go back to");
    cJSON_Delete(recorded);
    close_window(&world, &joining);
    close_window(&world, &opened);
    end_world(&world);
}

static void check_json(const spisor_value *value, const char *format, const char *version, const char *label) {
    char expected[256];
    snprintf(expected, sizeof expected, format, version);
    cJSON *said = NULL;
    CHECK(value != NULL && spisor_json_of_value(value, &said) == SPISOR_OK);
    char *text = said == NULL ? NULL : cJSON_PrintUnformatted(said);
    check_text(text, expected, label);
    cJSON_free(text);
    cJSON_Delete(said);
}

static void expect_front_runs(const host_world *world, const char *version, const char *label) {
    char *folder = runtime_joined(world->base.state, "bundles/runs/" LOADER_ID);
    spisor_directory_listing files = {NULL, 0};
    char writer[32];
    char running[64];
    int found = 0;
    snprintf(writer, sizeof writer, "%ld.", layer_pid(world, LOADER_ID));
    snprintf(running, sizeof running, "\"" CONSUMER "\":\"%s\"", version);
    CHECK(spisor_list_directory(folder, &files) == SPISOR_OK);
    for (size_t index = 0; index < files.count; index++) {
        if (strncmp(files.entries[index].name, writer, strlen(writer)) == 0) {
            char *path = runtime_joined(folder, files.entries[index].name);
            char *record = read_text_file(path);
            expect_contains(record, running, label);
            spisor_memory_release(record);
            spisor_memory_release(path);
            found++;
        }
    }
    CHECK(found == 1);
    spisor_free_directory_listing(&files);
    spisor_memory_release(folder);
}

/** Opens and ends a session whose front door is to describe itself as version does. */
static void expect_described(const host_world *world, const char *version, const char *label) {
    listener told = new_listener(world);
    runtime_layers_open_answer answer = SPISOR_INIT(runtime_layers_open_answer);
    CHECK(open_for(world, &told, VERSION, &answer, NULL) == SPISOR_OK && answer.session != NULL);
    expect_front_runs(world, version, label);
    check_json(answer.front_door.config, "{\"defaults\":{\"mark\":\"%s\"}}", version, label);
    check_json(answer.front_door.access,
               "[{\"kind\":\"network\",\"target\":\"%s\",\"mode\":\"connect\",\"why\":\"to ask\"}]", version, label);
    runtime_layers_session *session = answer.session;
    service()->release_open_answer(service()->context, &answer);
    close_session(session);
    release_session(session);
}

/** The front door's layer of the last session is gone, so the next one starts what the settings say then. */
static void await_front_gone(const host_world *world) {
    CHECK(gone_within(layer_pid(world, LOADER_ID), END_MILLISECONDS));
}

static void the_front_door_says_its_settings_in_the_version_that_runs(const char *plugins, const char *label) {
    host_world world;
    window opened;
    install_session_world_requiring(&world, label, plugins);
    install_front_door(&world, "1.1.0");
    open_window(&world, &opened, "running");
    install_front_door(&world, "1.2.0");
    expect_described(&world, "1.1.0", "beside a window that runs the version of before");
    close_window(&world, &opened);
    await_front_gone(&world);
    set_portable(&world.base, "plugins." CONSUMER ".pin", cJSON_CreateString("1.1.0"));
    expect_described(&world, "1.1.0", "pinned below another version that is installed");
    await_front_gone(&world);
    set_portable(&world.base, "plugins." CONSUMER ".pin", cJSON_CreateString("1.2.0"));
    expect_described(&world, "1.2.0", "pinned to that one");
    end_world(&world);
}

static const char *value_of(const runtime_layers_environment_answer *answer, const char *name) {
    for (size_t index = 0; index < answer->variable_count; index++) {
        if (strcmp(answer->variables[index].name, name) == 0) {
            return answer->variables[index].value;
        }
    }
    return NULL;
}

static void the_users_environment_is_told_without_a_session(void) {
    static const runtime_variable USERS[] = {{"HOME", "/me"}, {"ACME_PROXY", "intra"}};
    static const runtime_variable GIVEN[] = {{"HOME", "/me"}, {"ACME_PROXY", "intra,local"}, {"ACME_MODEL", "m"}};
    runtime_layers_note_argument argument = {sizeof argument, LOADER_ID, GIVEN, 3, USERS, 2, NULL, 0};
    runtime_layers_environment_answer noted = SPISOR_INIT(runtime_layers_environment_answer);
    runtime_layers_environment_answer users = SPISOR_INIT(runtime_layers_environment_answer);
    CHECK(service()->add_note(service()->context, &argument, &noted, NULL) == SPISOR_OK);
    CHECK(noted.variable_count == 4);
    argument.given = noted.variables;
    argument.given_count = noted.variable_count;
    CHECK(service()->users_environment(service()->context, &argument, &users, NULL) == SPISOR_OK);
    CHECK(users.variable_count == 2);
    check_text(value_of(&users, "ACME_PROXY"), "intra", "what the user had where the launch set something");
    service()->release_environment_answer(service()->context, &users);
    service()->release_environment_answer(service()->context, &users);
    service()->release_environment_answer(service()->context, &noted);
}

/** A launch that replaces a kept variable and names no secret of its own. */
static void expect_kept_secret_unnamed(const runtime_layers_environment_answer *users) {
    static const runtime_variable GIVEN[] = {{"HOME", "/me"}, {"ACME_TOKEN", "inner"}};
    runtime_layers_note_argument argument = {sizeof argument, LOADER_ID, GIVEN, 2, users->variables, users->variable_count,
                                             NULL, 0};
    runtime_layers_environment_answer noted = SPISOR_INIT(runtime_layers_environment_answer);
    CHECK(service()->add_note(service()->context, &argument, &noted, NULL) == SPISOR_OK);
    const char *note = value_of(&noted, "SPISOR_LAUNCH");
    CHECK(note != NULL && strstr(note, "ACME_TOKEN") != NULL && strstr(note, "session-token") == NULL &&
          strstr(note, "inner") == NULL);
    service()->release_environment_answer(service()->context, &noted);
}

static void a_secret_named_by_the_program_is_noted_without_its_values(void) {
    static const runtime_variable USERS[] = {{"HOME", "/me"}, {"ACME_KEY", "users-key"}};
    static const runtime_variable GIVEN[] = {{"HOME", "/me"}, {"ACME_KEY", ""}, {"ACME_TOKEN", "session-token"}};
    static const char *const SECRETS[] = {"ACME_KEY", "ACME_TOKEN"};
    static const char *const NAMELESS[] = {NULL};
    runtime_layers_note_argument argument = {sizeof argument, LOADER_ID, GIVEN, 3, USERS, 2, SECRETS, 2};
    runtime_layers_environment_answer noted = SPISOR_INIT(runtime_layers_environment_answer);
    runtime_layers_environment_answer users = SPISOR_INIT(runtime_layers_environment_answer);
    CHECK(service()->add_note(service()->context, &argument, &noted, NULL) == SPISOR_OK);
    const char *note = value_of(&noted, "SPISOR_LAUNCH");
    CHECK(note != NULL && strstr(note, "ACME_KEY") != NULL && strstr(note, "users-key") == NULL &&
          strstr(note, "session-token") == NULL);
    CHECK(noted.kept_count == 0);
    argument.given = noted.variables;
    argument.given_count = noted.variable_count;
    CHECK(service()->users_environment(service()->context, &argument, &users, NULL) == SPISOR_OK);
    check_text(value_of(&users, "ACME_KEY"), "", "a secret the launch emptied");
    CHECK(users.kept_count == 2 && strcmp(users.kept[0], "ACME_KEY") == 0 && strcmp(users.kept[1], "ACME_TOKEN") == 0);
    expect_kept_secret_unnamed(&users);
    service()->release_environment_answer(service()->context, &users);
    service()->release_environment_answer(service()->context, &noted);
    argument.given = GIVEN;
    argument.given_count = 3;
    argument.secrets = NULL;
    CHECK(service()->add_note(service()->context, &argument, &noted, NULL) == SPISOR_MALFORMED);
    argument.secrets = NAMELESS;
    argument.secret_count = 1;
    CHECK(service()->add_note(service()->context, &argument, &noted, NULL) == SPISOR_MALFORMED);
}

/** A program that names nothing itself, inside a launch whose note is broken. */
static void beside_a_broken_note_no_value_is_noted(void) {
    static const runtime_variable FOUND[] = {{"ACME_TOKEN", "outer-secret"}, {"SPISOR_LAUNCH", "{"}};
    static const runtime_variable GIVEN[] = {{"ACME_TOKEN", "inner"}};
    runtime_layers_note_argument argument = {sizeof argument, LOADER_ID, FOUND, 2, NULL, 0, NULL, 0};
    runtime_layers_environment_answer users = SPISOR_INIT(runtime_layers_environment_answer);
    runtime_layers_environment_answer noted = SPISOR_INIT(runtime_layers_environment_answer);
    CHECK(service()->users_environment(service()->context, &argument, &users, NULL) == SPISOR_OK);
    CHECK(users.kept_count == 1 && strcmp(users.kept[0], "SPISOR_LAUNCH") == 0);
    argument.given = GIVEN;
    argument.given_count = 1;
    argument.users = users.variables;
    argument.users_count = users.variable_count;
    CHECK(service()->add_note(service()->context, &argument, &noted, NULL) == SPISOR_OK);
    const char *note = value_of(&noted, "SPISOR_LAUNCH");
    CHECK(note != NULL && strstr(note, "ACME_TOKEN") != NULL && strstr(note, "outer-secret") == NULL);
    service()->release_environment_answer(service()->context, &noted);
    service()->release_environment_answer(service()->context, &users);
}

static void a_call_without_what_it_needs_is_malformed(void) {
    runtime_layers_open_argument argument = {sizeof argument, LOADER_ID, VERSION, NULL, NULL, NULL, NULL, 0, 0};
    runtime_layers_caller deaf = {sizeof deaf, NULL, NULL, answer_stop};
    runtime_layers_caller caller = {sizeof caller, NULL, hear, answer_stop};
    runtime_layers_open_answer answer = SPISOR_INIT(runtime_layers_open_answer);
    CHECK(service()->open(service()->context, &argument, &deaf, &answer, NULL) == SPISOR_MALFORMED);
    CHECK(service()->open(service()->context, &argument, &caller, &answer, NULL) == SPISOR_MALFORMED);
    CHECK(service()->close(service()->context, NULL, NULL) == SPISOR_MALFORMED);
    service()->release_session(service()->context, NULL);
}

#if !defined(_WIN32)
static volatile sig_atomic_t signals_taken;
static pthread_t main_thread;

static void take_signal(int number) {
    (void)number;
    signals_taken += pthread_equal(pthread_self(), main_thread) ? 1 : 0;
}

static void send_signals(void *unused) {
    (void)unused;
    for (int index = 0; index < 20; index++) {
        kill(getpid(), SIGTERM);
        runtime_pause_milliseconds(20);
    }
}

/** A thread of the session's that took one would keep it from the wait the program's own handler is to end. */
static void a_program_gets_its_own_signals_while_a_session_opens(void) {
    host_world world;
    runtime_thread sender;
    struct sigaction taken = {0};
    struct sigaction before;
    install_session_world(&world, "service-signals");
    listener told = new_listener(&world);
    main_thread = pthread_self();
    taken.sa_handler = take_signal;
    taken.sa_flags = SA_RESTART;
    sigaction(SIGTERM, &taken, &before);
    CHECK(runtime_thread_start_beside_signals(&sender, send_signals, NULL));
    runtime_layers_session *session = open_session(&world, &told);
    runtime_thread_join(&sender);
    CHECK(signals_taken > 0);
    close_session(session);
    release_session(session);
    sigaction(SIGTERM, &before, NULL);
    end_world(&world);
}
#endif

static int stand(const char *milliseconds) {
    runtime_pause_milliseconds((unsigned)atoi(milliseconds));
    return 0;
}

static void the_front_door_beside_another_layer_says_its_settings(void) {
    the_front_door_says_its_settings_in_the_version_that_runs(TWO_LAYERS, "service-described");
}

static void a_front_door_alone_says_its_settings(void) {
    the_front_door_says_its_settings_in_the_version_that_runs(ONE_LAYER, "service-described-alone");
}

typedef struct layers_case {
    const char *name;
    void (*run)(void);
} layers_case;

#define CASE(name) {#name, name}

static const layers_case cases[] = {
    CASE(a_call_without_what_it_needs_is_malformed),
    CASE(the_users_environment_is_told_without_a_session),
    CASE(beside_a_broken_note_no_value_is_noted),
    CASE(a_secret_named_by_the_program_is_noted_without_its_values),
    CASE(a_released_answer_keeps_no_secret),
    CASE(a_session_is_held_for_one_running_process_at_a_time_beside_this_one),
    CASE(a_call_from_inside_say_or_a_question_is_refused),
    CASE(an_open_session_is_not_released),
    CASE(everything_is_told_before_the_application_starts_or_is_refused),
    CASE(a_kept_session_offers_nobody_to_end_a_wait),
    CASE(a_guarded_front_door_is_told_with_its_secret_apart),
    CASE(a_launch_switches_versions_once),
    CASE(a_session_is_opened_looked_at_held_and_closed),
    CASE(a_stop_ends_an_opening_and_leaves_no_layer),
    CASE(a_version_that_is_not_in_use_is_refused_and_nothing_switched),
    CASE(a_layer_that_ended_comes_back_as_another_run),
    CASE(a_look_goes_on_while_the_front_door_is_started_again),
    CASE(a_say_that_does_not_return_keeps_no_other_launch_from_forming_the_session),
    CASE(a_close_during_a_repair_leaves_no_layer),
    CASE(what_is_enabled_since_is_told_apart),
    CASE(the_front_door_beside_another_layer_says_its_settings),
    CASE(a_front_door_alone_says_its_settings),
#if !defined(_WIN32)
    CASE(a_program_gets_its_own_signals_while_a_session_opens),
#endif
};

/** Every case, or the one the argument names. */
int main(int count, char **arguments) {
    int ran = 0;
    if (count == 3 && strcmp(arguments[1], STAND) == 0) {
        return stand(arguments[2]);
    }
    user_path_guard guard;
#if defined(_WIN32)
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
#endif
    guard_user_path(&guard);
    for (size_t index = 0; index < sizeof cases / sizeof *cases; index++) {
        if (count < 2 || strcmp(arguments[1], cases[index].name) == 0) {
            cases[index].run();
            ran++;
        }
    }
    CHECK(ran > 0);
    expect_user_path_unchanged(&guard);
    return check_summary("layers_test");
}
