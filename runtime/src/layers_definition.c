#include "runtime/layers.h"

#include <stdio.h>
#include <string.h>

#include "answer_storage.h"
#include "definition_support.h"
#include "json_members.h"
#include "launch_note.h"
#include "layers_look.h"
#include "layers_session.h"
#include "process_alive.h"
#include "refusal_json.h"

#define HEADER "the layers header"
#define CALLER_SHAPE SPISOR_SHAPE_THROUGH(runtime_layers_caller, asks_to_stop)
#define OPEN_SHAPE SPISOR_SHAPE_THROUGH(runtime_layers_open_argument, is_kept)
#define OPEN_ANSWER_SHAPE SPISOR_SHAPE_THROUGH(runtime_layers_open_answer, storage)
#define LOOK_ANSWER_SHAPE SPISOR_SHAPE_THROUGH(runtime_layers_look_answer, storage)
#define NOTE_SHAPE SPISOR_SHAPE_THROUGH(runtime_layers_note_argument, secret_count)
#define ENVIRONMENT_ANSWER_SHAPE SPISOR_SHAPE_THROUGH(runtime_layers_environment_answer, storage)

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int is_caller(const runtime_layers_caller *caller) {
    return caller != NULL && spisor_has_shape(caller->size, CALLER_SHAPE) && caller->say != NULL &&
           caller->asks_to_stop != NULL;
}

static spisor_status check_open(const runtime_layers_open_argument *argument, spisor_refusal *refusal) {
    spisor_status status = runtime_check_host_id(refusal, argument->loader, HEADER);
    if (status != SPISOR_OK) {
        return status;
    }
    if (!runtime_is_text(argument->version)) {
        return runtime_refuse_member(refusal, "version", HEADER);
    }
    const char *const places[3] = {argument->portable, argument->state, argument->cache};
    static const char *const names[3] = {"portable", "state", "cache"};
    for (size_t index = 0; index < 3; index++) {
        if (!runtime_is_place(places[index])) {
            return runtime_refuse_place(refusal, names[index]);
        }
    }
    return SPISOR_OK;
}

/** Copies the text object holds under name into the storage, NULL for none; 0 when memory runs out. */
static int copy_member(void **storage, const cJSON *object, const char *name, const char **copy) {
    return runtime_storage_copy(storage, runtime_json_text(object, name), copy);
}

static void overwrite(const char *text) {
    if (text != NULL) {
        spisor_overwrite((char *)text, strlen(text));
    }
}

static void release_open_answer(void *context, runtime_layers_open_answer *answer) {
    (void)context;
    if (answer != NULL && spisor_has_shape(answer->size, OPEN_ANSWER_SHAPE) && answer->storage != NULL) {
        overwrite(answer->front_door.asked_address);
        overwrite(answer->front_door.authorization);
        runtime_release_stored_answer(answer, OPEN_ANSWER_SHAPE);
    }
}

/** The value tree of what the front door's plugin declares, none for what no tree carries; 0 when memory runs out. */
static int fill_declared(void **storage, const cJSON *declared, const spisor_value **value) {
    return runtime_storage_value(storage, declared, value) != SPISOR_OUT_OF_MEMORY;
}

/** Fills the front door, nothing of it for a session that was stopped; 0 when memory runs out. */
static int fill_front_door(const cJSON *found, runtime_layers_open_answer *answer) {
    runtime_layers_front_door *front_door = &answer->front_door;
    void **storage = &answer->storage;
    front_door->is_missing = cJSON_IsTrue(member(found, "missing")) ? 1 : 0;
    return copy_member(storage, found, "why", &front_door->why_missing) &&
           copy_member(storage, found, "address", &front_door->address) &&
           copy_member(storage, found, "askedAddress", &front_door->asked_address) &&
           copy_member(storage, found, "authorization", &front_door->authorization) &&
           fill_declared(storage, member(found, "config"), &front_door->config) &&
           fill_declared(storage, member(found, "access"), &front_door->access);
}

/** Answers session, watched from then on, NULL for one that was stopped; it is closed again when memory runs out. */
static spisor_status answer_opened(runtime_layers_session *session, runtime_layers_open_answer *answer) {
    cJSON *found = session == NULL ? NULL : runtime_layers_front_door_of(session);
    int is_filled = runtime_start_storage(&answer->storage) == SPISOR_OK && (session == NULL || found != NULL) &&
                    fill_front_door(found, answer);
    runtime_free_front_door(found);
    if (!is_filled) {
        release_open_answer(NULL, answer);
        runtime_free_layers_session(session);
        return SPISOR_OUT_OF_MEMORY;
    }
    answer->is_stopped = session == NULL ? 1 : 0;
    answer->session = session;
    if (session != NULL) {
        runtime_watch_layers(session);
    }
    return SPISOR_OK;
}

static spisor_status refuse_inside(spisor_refusal *refusal) {
    return runtime_refuse_json(refusal, runtime_refusal(
                                            "a session of layers takes no call from inside `say` or `asks_to_stop`",
                                            "return from it first, then call"));
}

static spisor_status open_session(void *context, const runtime_layers_open_argument *argument,
                                  const runtime_layers_caller *caller, runtime_layers_open_answer *answer,
                                  spisor_refusal *refusal) {
    (void)context;
    if (argument == NULL || !spisor_has_shape(argument->size, OPEN_SHAPE) || !is_caller(caller) ||
        !SPISOR_IS_EMPTY_ANSWER(answer, OPEN_ANSWER_SHAPE)) {
        return spisor_refuse_shape(refusal, "layers' open");
    }
    if (runtime_is_inside_caller()) {
        return refuse_inside(refusal);
    }
    SPISOR_CLEAR_ANSWER(answer, OPEN_ANSWER_SHAPE);
    spisor_status status = check_open(argument, refusal);
    cJSON *environment = NULL;
    if (status == SPISOR_OK) {
        status = runtime_environment_json(argument->environment, argument->environment_count, &environment);
        status = status == SPISOR_MALFORMED ? runtime_refuse_environment(refusal) : status;
    }
    if (status != SPISOR_OK) {
        return status;
    }
    runtime_layers_opening opening = {.program = caller, .environment = environment, .portable = argument->portable,
                                      .state = argument->state, .cache = argument->cache, .loader_id = argument->loader,
                                      .version = argument->version, .is_kept = argument->is_kept != 0,
                                      .is_watched_later = 1};
    runtime_layers_session *session = NULL;
    cJSON *why = NULL;
    runtime_layers_end end = runtime_open_layers(&opening, &session, &why);
    cJSON_Delete(environment);
    return end == RUNTIME_LAYERS_FAILED ? runtime_refuse_json(refusal, why) : answer_opened(session, answer);
}

static spisor_status refuse_closed(spisor_refusal *refusal) {
    return runtime_refuse_json(refusal, runtime_refusal("the session of layers was closed", "open another one"));
}

static spisor_status refuse_process(spisor_refusal *refusal, int64_t process, const char *why, const char *fix) {
    char id[32];
    snprintf(id, sizeof id, "%lld", (long long)process);
    const char *parts[3] = {"process ", id, why};
    return runtime_refuse_json(refusal, spisor_refusal_json(parts, 3, fix));
}

static spisor_status hold_for(void *context, runtime_layers_session *session, int64_t process,
                              spisor_refusal *refusal) {
    (void)context;
    if (session == NULL || process <= 0) {
        return runtime_refuse_member(refusal, session == NULL ? "session" : "process", HEADER);
    }
    if (runtime_is_inside_caller()) {
        return refuse_inside(refusal);
    }
    if (!session->is_open) {
        return refuse_closed(refusal);
    }
    if ((double)process == session->launch.holder) {
        return refuse_process(refusal, process, " is this program, which holds the session already",
                              "hold it for the process of the application");
    }
    double started = runtime_process_start((double)process);
    if (!runtime_may_be_process((double)process, started)) {
        return refuse_process(refusal, process, " does not run any more", "hold the session for a process that runs");
    }
    runtime_hold_layers_for(session, (double)process, started);
    return SPISOR_OK;
}

static int fill_layers(const cJSON *looked, runtime_layers_look_answer *answer) {
    const cJSON *found = member(looked, "layers");
    runtime_layers_layer *layers = NULL;
    if (!runtime_storage_take_array(&answer->storage, (size_t)cJSON_GetArraySize(found), sizeof *layers,
                                    (void **)&layers)) {
        return 0;
    }
    answer->layers = layers;
    const cJSON *layer;
    cJSON_ArrayForEach(layer, found) {
        runtime_layers_layer *filled = &layers[answer->layer_count++];
        filled->run = (uint32_t)cJSON_GetNumberValue(member(layer, "run"));
        if (!copy_member(&answer->storage, layer, "language", &filled->language)) {
            return 0;
        }
    }
    return 1;
}

static int fill_plugins(const cJSON *looked, runtime_layers_look_answer *answer) {
    const cJSON *found = member(looked, "plugins");
    runtime_layers_plugin *plugins = NULL;
    if (!runtime_storage_take_array(&answer->storage, (size_t)cJSON_GetArraySize(found), sizeof *plugins,
                                    (void **)&plugins)) {
        return 0;
    }
    answer->plugins = plugins;
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, found) {
        runtime_layers_plugin *filled = &plugins[answer->plugin_count++];
        const cJSON *offers = member(plugin, "offers");
        filled->standing = (uint32_t)cJSON_GetNumberValue(member(plugin, "standing"));
        filled->is_known = offers == NULL ? 0 : 1;
        if (!copy_member(&answer->storage, plugin, "id", &filled->id) ||
            !runtime_storage_texts(&answer->storage, offers, &filled->offers, &filled->offer_count)) {
            return 0;
        }
    }
    return 1;
}

static spisor_status fill_look(const cJSON *looked, void *filled) {
    runtime_layers_look_answer *answer = filled;
    return runtime_start_storage(&answer->storage) == SPISOR_OK && fill_layers(looked, answer) &&
                   fill_plugins(looked, answer)
               ? SPISOR_OK
               : SPISOR_OUT_OF_MEMORY;
}

static spisor_status look(void *context, runtime_layers_session *session, runtime_layers_look_answer *answer,
                          spisor_refusal *refusal) {
    (void)context;
    if (!SPISOR_IS_EMPTY_COUNTED_ANSWER(answer, LOOK_ANSWER_SHAPE, answer->layer_count | answer->plugin_count)) {
        return spisor_refuse_shape(refusal, "layers' look");
    }
    if (session == NULL) {
        return runtime_refuse_member(refusal, "session", HEADER);
    }
    if (runtime_is_inside_caller()) {
        return refuse_inside(refusal);
    }
    if (!session->is_open) {
        return refuse_closed(refusal);
    }
    return runtime_serve_answered(runtime_look_at_layers(session), NULL, fill_look, answer, LOOK_ANSWER_SHAPE, refusal);
}

static spisor_status close_session(void *context, runtime_layers_session *session, spisor_refusal *refusal) {
    (void)context;
    if (session == NULL) {
        return runtime_refuse_member(refusal, "session", HEADER);
    }
    if (runtime_is_inside_caller()) {
        return refuse_inside(refusal);
    }
    return runtime_close_layers(session) ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
}

static spisor_status fill_environment(const cJSON *environment, void *filled) {
    runtime_layers_environment_answer *answer = filled;
    runtime_variable *variables = NULL;
    if (runtime_start_storage(&answer->storage) != SPISOR_OK ||
        !runtime_storage_take_array(&answer->storage, (size_t)cJSON_GetArraySize(environment), sizeof *variables,
                                    (void **)&variables)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    answer->variables = variables;
    const cJSON *variable;
    cJSON_ArrayForEach(variable, environment) {
        runtime_variable *copy = &variables[answer->variable_count++];
        if (!runtime_storage_copy(&answer->storage, variable->string, &copy->name) ||
            !runtime_storage_copy(&answer->storage, variable->valuestring, &copy->value)) {
            return SPISOR_OUT_OF_MEMORY;
        }
    }
    return SPISOR_OK;
}

static int is_note_call(const runtime_layers_note_argument *argument, const runtime_layers_environment_answer *answer) {
    return argument != NULL && spisor_has_shape(argument->size, NOTE_SHAPE) &&
           SPISOR_IS_EMPTY_COUNTED_ANSWER(answer, ENVIRONMENT_ANSWER_SHAPE, answer->variable_count | answer->kept_count);
}

/** variables as JSON, refused as an environment that is none. */
static spisor_status read_environment(const runtime_variable *variables, size_t count, cJSON **json,
                                      spisor_refusal *refusal) {
    spisor_status status = runtime_environment_json(variables, count, json);
    return status == SPISOR_MALFORMED ? runtime_refuse_environment(refusal) : status;
}

static spisor_status users_environment(void *context, const runtime_layers_note_argument *argument,
                                       runtime_layers_environment_answer *answer, spisor_refusal *refusal) {
    (void)context;
    if (!is_note_call(argument, answer)) {
        return spisor_refuse_shape(refusal, "layers' users_environment");
    }
    cJSON *given = NULL;
    cJSON *users = NULL;
    cJSON *kept = NULL;
    spisor_status status = read_environment(argument->given, argument->given_count, &given, refusal);
    if (status == SPISOR_OK) {
        users = runtime_users_environment(given);
        kept = runtime_unrestored_names(given);
        status = users != NULL && kept != NULL ? fill_environment(users, answer) : SPISOR_OUT_OF_MEMORY;
    }
    if (status == SPISOR_OK && !runtime_storage_texts(&answer->storage, kept, &answer->kept, &answer->kept_count)) {
        status = SPISOR_OUT_OF_MEMORY;
    }
    if (status == SPISOR_OUT_OF_MEMORY) {
        runtime_release_stored_answer(answer, ENVIRONMENT_ANSWER_SHAPE);
    }
    cJSON_Delete(kept);
    cJSON_Delete(users);
    cJSON_Delete(given);
    return status;
}

/** The names as JSON; MALFORMED, refused, for one that is no text. */
static spisor_status read_secrets(const runtime_layers_note_argument *argument, cJSON **names, spisor_refusal *refusal) {
    if (argument->secrets == NULL && argument->secret_count != 0) {
        return runtime_refuse_member(refusal, "secrets", HEADER);
    }
    *names = cJSON_CreateArray();
    for (size_t index = 0; index < argument->secret_count; index++) {
        if (!runtime_is_text(argument->secrets[index])) {
            return runtime_refuse_member(refusal, "secrets", HEADER);
        }
        cJSON *name = cJSON_CreateString(argument->secrets[index]);
        if (!cJSON_AddItemToArray(*names, name)) {
            cJSON_Delete(name);
            return SPISOR_OUT_OF_MEMORY;
        }
    }
    return *names == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
}

static spisor_status add_note(void *context, const runtime_layers_note_argument *argument,
                              runtime_layers_environment_answer *answer, spisor_refusal *refusal) {
    (void)context;
    if (!is_note_call(argument, answer)) {
        return spisor_refuse_shape(refusal, "layers' add_note");
    }
    cJSON *given = NULL;
    cJSON *users = NULL;
    cJSON *secrets = NULL;
    spisor_status status = runtime_check_host_id(refusal, argument->loader, HEADER);
    if (status == SPISOR_OK) {
        status = read_environment(argument->given, argument->given_count, &given, refusal);
    }
    if (status == SPISOR_OK) {
        status = read_environment(argument->users, argument->users_count, &users, refusal);
    }
    if (status == SPISOR_OK) {
        status = read_secrets(argument, &secrets, refusal);
    }
    if (status == SPISOR_OK) {
        status = runtime_add_launch_note(given, users, secrets, argument->loader) ? fill_environment(given, answer)
                                                                                  : SPISOR_OUT_OF_MEMORY;
        if (status != SPISOR_OK) {
            runtime_release_stored_answer(answer, ENVIRONMENT_ANSWER_SHAPE);
        }
    }
    cJSON_Delete(secrets);
    cJSON_Delete(users);
    cJSON_Delete(given);
    return status;
}

static void release_session(void *context, runtime_layers_session *session) {
    (void)context;
    if (session != NULL && !session->is_open && !runtime_is_inside_caller()) {
        runtime_free_layers_session(session);
    }
}

static void release_look_answer(void *context, runtime_layers_look_answer *answer) {
    (void)context;
    runtime_release_stored_answer(answer, LOOK_ANSWER_SHAPE);
}

static void release_environment_answer(void *context, runtime_layers_environment_answer *answer) {
    (void)context;
    runtime_release_stored_answer(answer, ENVIRONMENT_ANSWER_SHAPE);
}

static const runtime_layers_definition definition = {
    sizeof(runtime_layers_definition),
    NULL,
    open_session,
    hold_for,
    look,
    close_session,
    users_environment,
    add_note,
    release_session,
    release_open_answer,
    release_look_answer,
    release_environment_answer,
    spisor_release_refusal,
};

RUNTIME_DEFINITION_API const void *runtime_layers_definition_of(void) {
    return &definition;
}
