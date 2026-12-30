#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "program/layers.h"

#include "allocation_failure.h"
#include "check.h"
#include "process_alive.h"
#include "program/environment.h"
#include "runtime/places.h"
#include "spisor/definition.h"
#include "spisor/json_allocation.h"
#if !defined(_WIN32)
#include "unreaped_child.h"
#endif

/**
 * @file
 * What the frame makes of each answer `layers.0` can give, from a service that answers as it is told; program_test has it
 * open a session with the real one.
 */

/** An id no system gives. */
#define ENDED_APPLICATION 2147483644

/** What the service answers, and what it was asked. */
typedef struct scene {
    int has_service;
    spisor_status opens;
    int is_stopped;
    spisor_status holds;
    spisor_status looks;
    spisor_status closes;
    int closings;
    int releases;
    int said;
    uint32_t was_kept;
} scene;

static scene now;

static spisor_status refuse_as(spisor_status status, spisor_refusal *refusal) {
    if (status == SPISOR_REFUSED) {
        refusal->detail = "the orchard is shut";
        refusal->fix = "come back at noon";
    }
    return status;
}

static spisor_status resolve(void *context, const runtime_places_resolve_argument *argument, runtime_places_answer *answer,
                             spisor_refusal *refusal) {
    (void)context;
    (void)argument;
    (void)refusal;
    answer->portable = "/portable";
    return SPISOR_OK;
}

static void release_places(void *context, runtime_places_answer *answer) {
    (void)context;
    (void)answer;
}

static void release_refusal(void *context, spisor_refusal *refusal) {
    (void)context;
    *refusal = (spisor_refusal)SPISOR_INIT(spisor_refusal);
}

static spisor_status open_session(void *context, const runtime_layers_open_argument *argument,
                                  const runtime_layers_caller *caller, runtime_layers_open_answer *answer,
                                  spisor_refusal *refusal) {
    (void)context;
    check_text(argument->loader, "quill-loader", "the loader");
    check_text(argument->version, "1.0.0", "the version that runs");
    check_text(argument->portable, "/portable", "the portable folder");
    CHECK(argument->environment_count == 1 && caller->say != NULL && caller->asks_to_stop != NULL);
    now.was_kept = argument->is_kept;
    answer->is_stopped = (uint32_t)now.is_stopped;
    answer->session = now.is_stopped || now.opens != SPISOR_OK ? NULL : (runtime_layers_session *)&now;
    answer->front_door.address = "http://127.0.0.1:1";
    return refuse_as(now.opens, refusal);
}

static spisor_status hold_for(void *context, runtime_layers_session *session, int64_t process, spisor_refusal *refusal) {
    (void)context;
    CHECK(session == (runtime_layers_session *)&now && process > 0);
    return refuse_as(now.holds, refusal);
}

static spisor_status look(void *context, runtime_layers_session *session, runtime_layers_look_answer *answer,
                          spisor_refusal *refusal) {
    (void)context;
    (void)session;
    (void)answer;
    return refuse_as(now.looks, refusal);
}

/** Closes at the second call where memory ran out at the first. */
static spisor_status close_session(void *context, runtime_layers_session *session, spisor_refusal *refusal) {
    (void)context;
    (void)session;
    return now.closings++ == 0 ? refuse_as(now.closes, refusal) : SPISOR_OK;
}

static spisor_status answer_note(void *context, const runtime_layers_note_argument *argument,
                                 runtime_layers_environment_answer *answer, spisor_refusal *refusal) {
    static const runtime_variable NOTED[] = {{"QUILL", "blue"}, {"SPISOR_LAUNCH", "the note"}};
    static const char *const KEPT[] = {"QUILL_KEY", "SPISOR_LAUNCH"};
    (void)context;
    (void)refusal;
    CHECK(argument->given_count > 0);
    answer->variables = NOTED;
    answer->variable_count = 2;
    answer->kept = KEPT;
    answer->kept_count = argument->users == NULL ? 2 : 0;
    return SPISOR_OK;
}

static void release_session(void *context, runtime_layers_session *session) {
    (void)context;
    CHECK(session == (runtime_layers_session *)&now);
    now.releases++;
}

static void release_open(void *context, runtime_layers_open_answer *answer) {
    (void)context;
    (void)answer;
}

static void release_look(void *context, runtime_layers_look_answer *answer) {
    (void)context;
    (void)answer;
}

static void release_environment(void *context, runtime_layers_environment_answer *answer) {
    (void)context;
    (void)answer;
}

static const runtime_places_definition PLACES = {.size = sizeof PLACES,
                                                 .resolve = resolve,
                                                 .release_answer = release_places,
                                                 .release_refusal = release_refusal};
static const runtime_layers_definition LAYERS = {.size = sizeof LAYERS,
                                                 .open = open_session,
                                                 .hold_for = hold_for,
                                                 .look = look,
                                                 .close = close_session,
                                                 .users_environment = answer_note,
                                                 .add_note = answer_note,
                                                 .release_session = release_session,
                                                 .release_open_answer = release_open,
                                                 .release_look_answer = release_look,
                                                 .release_environment_answer = release_environment,
                                                 .release_refusal = release_refusal};

/* The program's own part of the frame, which would need an install. */
const void *spisor_program_service(spisor_program *program, const char *id, uint32_t revision, cJSON **refusal) {
    (void)program;
    CHECK(revision == 1);
    *refusal = NULL;
    if (strcmp(id, "places") == 0) {
        return &PLACES;
    }
    check_text(id, "layers.0", "the service");
    if (!now.has_service) {
        *refusal = cJSON_CreateString("no such service");
    }
    return now.has_service ? &LAYERS : NULL;
}

static cJSON *own_environment;

const cJSON *spisor_program_environment(const spisor_program *program) {
    (void)program;
    return own_environment;
}

const char *spisor_program_version(const spisor_program *program) {
    (void)program;
    return "1.0.0";
}

const char *spisor_program_state(const spisor_program *program) {
    (void)program;
    return "/state";
}

const char *spisor_program_cache(const spisor_program *program) {
    (void)program;
    return "/cache";
}

static spisor_status say(void *context, const char *line, const char *fix, uint32_t is_passing) {
    CHECK(context == &now && !is_passing);
    check_text(line, "the orchard is shut", "what is said");
    check_text(fix, "come back at noon", "what to do about it");
    now.said++;
    return SPISOR_OK;
}

static spisor_status asks_to_stop(void *context, uint32_t wait) {
    (void)context;
    (void)wait;
    return SPISOR_OK;
}

static spisor_program_layers_launch launch_of(int is_kept) {
    return (spisor_program_layers_launch){"quill-loader", "quill", own_environment, is_kept};
}

static spisor_program_layers_outcome open_now(int is_kept, spisor_program_layers **layers, cJSON **refusal) {
    spisor_program_layers_launch launch = launch_of(is_kept);
    runtime_layers_caller caller = {sizeof caller, &now, say, asks_to_stop};
    return spisor_program_layers_open(NULL, &launch, &caller, layers, refusal);
}

static void expect_not_formed(spisor_program_layers_outcome expected, const char *message) {
    spisor_program_layers *layers = NULL;
    cJSON *refusal = NULL;
    CHECK(open_now(0, &layers, &refusal) == expected && layers == NULL);
    if (message == NULL) {
        CHECK(refusal == NULL);
    } else {
        check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(refusal, "message")), message, "the refusal");
    }
    cJSON_Delete(refusal);
    CHECK(now.releases == 0);
}

static void an_opening_ends_as_the_service_says(void) {
    now = (scene){.has_service = 1, .opens = SPISOR_REFUSED};
    expect_not_formed(SPISOR_PROGRAM_LAYERS_FAILED, "the orchard is shut");
    now = (scene){.has_service = 1, .opens = SPISOR_OUTCOME_UNKNOWN};
    expect_not_formed(SPISOR_PROGRAM_LAYERS_FAILED, "it cannot be known whether a service of quill did what it was asked");
    now = (scene){.has_service = 1, .opens = SPISOR_OUT_OF_MEMORY};
    expect_not_formed(SPISOR_PROGRAM_LAYERS_FAILED, NULL);
    now = (scene){.has_service = 1, .is_stopped = 1};
    expect_not_formed(SPISOR_PROGRAM_LAYERS_STOPPED, NULL);
    now = (scene){0};
    spisor_program_layers *layers = NULL;
    cJSON *refusal = NULL;
    CHECK(open_now(0, &layers, &refusal) == SPISOR_PROGRAM_LAYERS_FAILED && layers == NULL && refusal != NULL);
    cJSON_Delete(refusal);
}

static void a_session_is_closed_again_where_memory_ran_out(spisor_status first, int closings) {
    now = (scene){.has_service = 1, .closes = first};
    spisor_program_layers *layers = NULL;
    cJSON *refusal = NULL;
    CHECK(open_now(1, &layers, &refusal) == SPISOR_PROGRAM_LAYERS_FORMED && refusal == NULL && now.was_kept == 1);
    check_text(spisor_program_layers_door(layers)->address, "http://127.0.0.1:1", "its front door");
    spisor_program_layers_close(layers);
    CHECK(now.closings == closings && now.releases == 1);
    spisor_program_layers_close(NULL);
}

/** Has layers held for a child of this process that has ended and that nobody waited for yet, as an application is one. */
static void hold_for_unreaped(spisor_program_layers *layers) {
#if defined(_WIN32)
    (void)layers;
#else
    pid_t child = end_unreaped_child();
    spisor_program_layers_hold_for(layers, child);
    reap_child(child);
#endif
}

/** An application may end before it was held for, as one that only tells its version does, and then nobody is told a thing. */
static void a_hold_that_is_refused_is_said_and_a_look_is_not(void) {
    now = (scene){.has_service = 1, .holds = SPISOR_REFUSED, .looks = SPISOR_REFUSED};
    spisor_program_layers *layers = NULL;
    cJSON *refusal = NULL;
    runtime_layers_look_answer looked;
    CHECK(open_now(0, &layers, &refusal) == SPISOR_PROGRAM_LAYERS_FORMED);
    CHECK(!spisor_program_layers_look(layers, &looked) && looked.plugin_count == 0 && now.said == 0);
    spisor_program_layers_release_look(layers, &looked);
    spisor_program_layers_hold_for(layers, ENDED_APPLICATION);
    hold_for_unreaped(layers);
    CHECK(now.said == 0);
    spisor_program_layers_hold_for(layers, (int64_t)runtime_own_process_id());
    CHECK(now.said == 1);
    now.holds = now.looks = SPISOR_OK;
    spisor_program_layers_hold_for(layers, (int64_t)runtime_own_process_id());
    CHECK(now.said == 1 && spisor_program_layers_look(layers, &looked));
    spisor_program_layers_release_look(layers, &looked);
    spisor_program_layers_close(layers);
}

static void a_plugin_nothing_is_known_of_may_offer_anything(void) {
    static const char *const OFFERS[] = {"ink"};
    runtime_layers_plugin known = {"quill-ink", RUNTIME_LAYERS_SERVES, 1, OFFERS, 1};
    runtime_layers_plugin unknown = {"quill-new", RUNTIME_LAYERS_NOT_INSTALLED, 0, NULL, 0};
    CHECK(spisor_program_layers_may_offer(&known, "ink") && !spisor_program_layers_may_offer(&known, "paper"));
    CHECK(spisor_program_layers_may_offer(&unknown, "paper"));
}

static void what_a_launch_around_kept_is_told_apart_from_its_note(void) {
    now = (scene){.has_service = 1};
    spisor_program_layers_launch launch = launch_of(0);
    spisor_program_users_environment users;
    cJSON *refusal = NULL;
    CHECK(spisor_program_find_users_environment(NULL, &launch, &users, &refusal) && refusal == NULL);
    check_text(spisor_program_variable(users.variables, "QUILL"), "blue", "a variable of the user");
    CHECK(users.is_note_unreadable && cJSON_GetArraySize(users.kept) == 1);
    check_text(cJSON_GetStringValue(cJSON_GetArrayItem(users.kept, 0)), "QUILL_KEY", "the one kept");
    spisor_program_free_users_environment(&users);
    CHECK(spisor_program_is_launch_note("SPISOR_LAUNCH") && !spisor_program_is_launch_note("QUILL"));
}

/** Runs every operation that takes memory; whether each did what it is for. */
static int run_all(void) {
    spisor_program_layers *layers = NULL;
    cJSON *refusal = NULL;
    spisor_program_users_environment users;
    spisor_program_layers_launch launch = launch_of(0);
    int is_formed = open_now(0, &layers, &refusal) == SPISOR_PROGRAM_LAYERS_FORMED;
    CHECK(is_formed == (layers != NULL) && refusal == NULL);
    spisor_program_layers_close(layers);
    int is_known = spisor_program_find_users_environment(NULL, &launch, &users, &refusal);
    CHECK(refusal == NULL);
    spisor_program_free_users_environment(&users);
    int is_noted = spisor_program_add_launch_note(NULL, &launch, own_environment, own_environment, NULL, &refusal);
    CHECK(refusal == NULL && is_noted == (spisor_program_variable(own_environment, "SPISOR_LAUNCH") != NULL));
    return is_formed && is_known && is_noted;
}

static void memory_that_runs_out_refuses_nothing_and_leaves_nothing(allocation_failure_mode mode) {
    int is_whole = 0;
    for (uint64_t attempt = 1; !is_whole && attempt < 1000; attempt++) {
        int64_t before = spisor_memory_live_blocks();
        now = (scene){.has_service = 1};
        own_environment = cJSON_Parse("{\"QUILL\": \"red\"}");
        fail_allocation(mode, attempt);
        int is_done = run_all();
        is_whole = !spisor_memory_failed();
        spisor_memory_fail_at(0);
        CHECK(is_done == is_whole);
        cJSON_Delete(own_environment);
        CHECK(spisor_memory_live_blocks() == before);
    }
    CHECK(is_whole);
}

int main(void) {
    spisor_json_use_library_allocator();
    own_environment = cJSON_Parse("{\"QUILL\": \"red\"}");
    an_opening_ends_as_the_service_says();
    a_session_is_closed_again_where_memory_ran_out(SPISOR_OK, 1);
    a_session_is_closed_again_where_memory_ran_out(SPISOR_OUT_OF_MEMORY, 2);
    a_hold_that_is_refused_is_said_and_a_look_is_not();
    a_plugin_nothing_is_known_of_may_offer_anything();
    what_a_launch_around_kept_is_told_apart_from_its_note();
    cJSON_Delete(own_environment);
    in_every_failure_mode(memory_that_runs_out_refuses_nothing_and_leaves_nothing);
    return check_summary("program_layers_test");
}
