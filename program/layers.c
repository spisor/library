#include "program/layers.h"

#include <string.h>

#include "environment_names.h"
#include "host_path.h"
#include "process_alive.h"
#include "program/environment.h"
#include "program/portable.h"
#include "program/service_refusal.h"
#include "spisor/allocation.h"

#define SERVICE "layers.0"
#define SERVICE_REVISION 1
#define NOTE_VARIABLE "SPISOR_LAUNCH"

struct spisor_program_layers {
    const runtime_layers_definition *service;
    runtime_layers_caller caller;
    runtime_layers_open_answer opened;
};

static const runtime_layers_definition *find_service(spisor_program *program, cJSON **refusal) {
    *refusal = NULL;
    return spisor_program_service(program, SERVICE, SERVICE_REVISION, refusal);
}

/** Why service declined with status, NULL for OK; it releases why. */
static cJSON *refusal_of(const runtime_layers_definition *service, const spisor_program_layers_launch *launch,
                         spisor_status status, spisor_refusal *why) {
    cJSON *refusal = status == SPISOR_OK ? NULL : spisor_program_service_refusal(launch->command, status, why);
    service->release_refusal(service->context, why);
    return refusal;
}

static spisor_program_layers *layers_for(const runtime_layers_definition *service, const runtime_layers_caller *caller) {
    spisor_program_layers *layers = spisor_memory_allocate_zeroed(1, sizeof *layers);
    if (layers != NULL) {
        layers->service = service;
        layers->caller = *caller;
        layers->opened.size = sizeof layers->opened;
    }
    return layers;
}

static void free_layers(spisor_program_layers *layers) {
    layers->service->release_open_answer(layers->service->context, &layers->opened);
    spisor_memory_release(layers);
}

static spisor_status open_for(spisor_program *program, const spisor_program_layers_launch *launch, const char *portable,
                              spisor_program_layers *layers, spisor_refusal *why) {
    const runtime_layers_definition *service = layers->service;
    runtime_layers_open_argument argument = SPISOR_INIT(runtime_layers_open_argument);
    runtime_variable *variables = spisor_program_variables(launch->environment, &argument.environment_count);
    argument.loader = launch->loader;
    argument.version = spisor_program_version(program);
    argument.portable = portable;
    argument.state = spisor_program_state(program);
    argument.cache = spisor_program_cache(program);
    argument.environment = variables;
    argument.is_kept = launch->is_kept != 0;
    spisor_status status = variables == NULL ? SPISOR_OUT_OF_MEMORY
                                             : service->open(service->context, &argument, &layers->caller,
                                                             &layers->opened, why);
    spisor_memory_release(variables);
    return status;
}

spisor_program_layers_outcome spisor_program_layers_open(spisor_program *program,
                                                         const spisor_program_layers_launch *launch,
                                                         const runtime_layers_caller *caller,
                                                         spisor_program_layers **layers, cJSON **refusal) {
    char *portable = NULL;
    const runtime_layers_definition *service = find_service(program, refusal);
    *layers = NULL;
    if (service == NULL || !spisor_program_find_portable(program, launch->command, &portable, refusal)) {
        return SPISOR_PROGRAM_LAYERS_FAILED;
    }
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    spisor_program_layers *opened = layers_for(service, caller);
    spisor_status status = opened == NULL ? SPISOR_OUT_OF_MEMORY : open_for(program, launch, portable, opened, &why);
    spisor_memory_release(portable);
    *refusal = refusal_of(service, launch, status, &why);
    if (status == SPISOR_OK && !opened->opened.is_stopped) {
        *layers = opened;
        return SPISOR_PROGRAM_LAYERS_FORMED;
    }
    if (opened != NULL) {
        free_layers(opened);
    }
    return status == SPISOR_OK ? SPISOR_PROGRAM_LAYERS_STOPPED : SPISOR_PROGRAM_LAYERS_FAILED;
}

const runtime_layers_front_door *spisor_program_layers_door(const spisor_program_layers *layers) {
    return &layers->opened.front_door;
}

void spisor_program_layers_hold_for(spisor_program_layers *layers, int64_t pid) {
    const runtime_layers_definition *service = layers->service;
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    spisor_status status = service->hold_for(service->context, layers->opened.session, pid, &why);
    if (status != SPISOR_OK && why.detail != NULL && runtime_process_is_alive((double)pid)) {
        (void)layers->caller.say(layers->caller.context, why.detail, why.fix, 0);
    }
    service->release_refusal(service->context, &why);
}

int spisor_program_layers_look(spisor_program_layers *layers, runtime_layers_look_answer *looked) {
    const runtime_layers_definition *service = layers->service;
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    *looked = (runtime_layers_look_answer)SPISOR_INIT(runtime_layers_look_answer);
    spisor_status status = service->look(service->context, layers->opened.session, looked, &why);
    service->release_refusal(service->context, &why);
    return status == SPISOR_OK;
}

void spisor_program_layers_release_look(spisor_program_layers *layers, runtime_layers_look_answer *looked) {
    layers->service->release_look_answer(layers->service->context, looked);
}

int spisor_program_layers_may_offer(const runtime_layers_plugin *plugin, const char *capability) {
    for (size_t index = 0; index < plugin->offer_count; index++) {
        if (strcmp(plugin->offers[index], capability) == 0) {
            return 1;
        }
    }
    return !plugin->is_known;
}

/** @implNote Closing says OUT_OF_MEMORY while a hold may be left, and is then to be asked again. */
void spisor_program_layers_close(spisor_program_layers *layers) {
    if (layers == NULL) {
        return;
    }
    const runtime_layers_definition *service = layers->service;
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    if (service->close(service->context, layers->opened.session, &why) == SPISOR_OUT_OF_MEMORY) {
        service->release_refusal(service->context, &why);
        (void)service->close(service->context, layers->opened.session, &why);
    }
    service->release_refusal(service->context, &why);
    service->release_session(service->context, layers->opened.session);
    free_layers(layers);
}

int spisor_program_is_launch_note(const char *name) {
    return spisor_environment_names_match(RUNTIME_HOST_IS_WINDOWS, name, NOTE_VARIABLE);
}

static cJSON *environment_of(const runtime_variable *variables, size_t count) {
    cJSON *environment = cJSON_CreateObject();
    for (size_t index = 0; environment != NULL && index < count; index++) {
        if (cJSON_AddStringToObject(environment, variables[index].name, variables[index].value) == NULL) {
            cJSON_Delete(environment);
            return NULL;
        }
    }
    return environment;
}

static int add_name(cJSON *names, const char *name) {
    cJSON *added = cJSON_CreateString(name);
    if (added == NULL || !cJSON_AddItemToArray(names, added)) {
        cJSON_Delete(added);
        return 0;
    }
    return 1;
}

/** Has users hold what the service answered; 0 when memory runs out. */
static int take_users(const runtime_layers_environment_answer *answer, spisor_program_users_environment *users) {
    users->variables = environment_of(answer->variables, answer->variable_count);
    users->kept = cJSON_CreateArray();
    int is_taken = users->variables != NULL && users->kept != NULL;
    for (size_t index = 0; is_taken && index < answer->kept_count; index++) {
        int is_note = spisor_program_is_launch_note(answer->kept[index]);
        users->is_note_unreadable |= is_note;
        is_taken = is_note || add_name(users->kept, answer->kept[index]);
    }
    return is_taken;
}

int spisor_program_find_users_environment(spisor_program *program, const spisor_program_layers_launch *launch,
                                          spisor_program_users_environment *users, cJSON **refusal) {
    const runtime_layers_definition *service = find_service(program, refusal);
    runtime_layers_note_argument argument = SPISOR_INIT(runtime_layers_note_argument);
    runtime_layers_environment_answer answer = SPISOR_INIT(runtime_layers_environment_answer);
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    *users = (spisor_program_users_environment){NULL, NULL, 0};
    if (service == NULL) {
        return 0;
    }
    runtime_variable *given = spisor_program_variables(launch->environment, &argument.given_count);
    argument.loader = launch->loader;
    argument.given = given;
    spisor_status status = given == NULL ? SPISOR_OUT_OF_MEMORY
                                         : service->users_environment(service->context, &argument, &answer, &why);
    int is_known = status == SPISOR_OK && take_users(&answer, users);
    *refusal = refusal_of(service, launch, status, &why);
    service->release_environment_answer(service->context, &answer);
    spisor_memory_release(given);
    return is_known;
}

void spisor_program_free_users_environment(spisor_program_users_environment *users) {
    cJSON_Delete(users->variables);
    cJSON_Delete(users->kept);
    *users = (spisor_program_users_environment){NULL, NULL, 0};
}

/** The texts of names, borrowed, their list freed by the caller; NULL when memory runs out. */
static const char **texts_of(const cJSON *names, size_t *count) {
    const char **texts = spisor_memory_allocate_zeroed((size_t)cJSON_GetArraySize(names) + 1, sizeof *texts);
    const cJSON *name;
    *count = 0;
    cJSON_ArrayForEach(name, names) {
        if (texts != NULL) {
            texts[(*count)++] = name->valuestring;
        }
    }
    return texts;
}

static void drop_note(cJSON *environment) {
    cJSON *variable = environment->child;
    while (variable != NULL) {
        cJSON *next = variable->next;
        if (spisor_program_is_launch_note(variable->string)) {
            cJSON_Delete(cJSON_DetachItemViaPointer(environment, variable));
        }
        variable = next;
    }
}

/** Has environment hold the note of noted, or none where that has none; 0 when memory runs out. */
static int take_note(const runtime_layers_environment_answer *noted, cJSON *environment) {
    for (size_t index = 0; index < noted->variable_count; index++) {
        const runtime_variable *variable = &noted->variables[index];
        if (spisor_program_is_launch_note(variable->name)) {
            return spisor_program_set_variable(environment, variable->name, variable->value);
        }
    }
    drop_note(environment);
    return 1;
}

int spisor_program_add_launch_note(spisor_program *program, const spisor_program_layers_launch *launch, cJSON *environment,
                                   const cJSON *users, const cJSON *secrets, cJSON **refusal) {
    const runtime_layers_definition *service = find_service(program, refusal);
    runtime_layers_note_argument argument = SPISOR_INIT(runtime_layers_note_argument);
    runtime_layers_environment_answer noted = SPISOR_INIT(runtime_layers_environment_answer);
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    if (service == NULL) {
        return 0;
    }
    runtime_variable *given = spisor_program_variables(environment, &argument.given_count);
    runtime_variable *before = spisor_program_variables(users, &argument.users_count);
    const char **names = texts_of(secrets, &argument.secret_count);
    argument.loader = launch->loader;
    argument.given = given;
    argument.users = before;
    argument.secrets = names;
    spisor_status status = given == NULL || before == NULL || names == NULL
                               ? SPISOR_OUT_OF_MEMORY
                               : service->add_note(service->context, &argument, &noted, &why);
    int is_added = status == SPISOR_OK && take_note(&noted, environment);
    *refusal = refusal_of(service, launch, status, &why);
    service->release_environment_answer(service->context, &noted);
    spisor_memory_release((void *)names);
    spisor_memory_release(before);
    spisor_memory_release(given);
    return is_added;
}
