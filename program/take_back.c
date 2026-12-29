#include "program/take_back.h"

#include <string.h>

#include "directory_tree.h"
#include "file_times.h"
#include "host_references.h"
#include "json_members.h"
#include "json_service.h"
#include "registry.h"
#include "run_records.h"
#include "runtime/changes.h"
#include "runtime/registry.h"
#include "spisor/allocation.h"
#include "text_builder.h"

#define REGISTRY_REVISION 2

int program_is_registered(const spisor_program *program, const char *version) {
    cJSON *registration = NULL;
    runtime_registry_answer loaded = runtime_registry_load(program->state, program->place.id, &registration);
    const char *registered = runtime_json_text(registration, "version");
    int is_registered = loaded != RUNTIME_REGISTRY_ABSENT &&
                        (version == NULL || (registered != NULL && strcmp(registered, version) == 0));
    cJSON_Delete(registration);
    return loaded == RUNTIME_REGISTRY_OUT_OF_MEMORY ? -1 : is_registered;
}

/** Whether no other process runs the program; 0 also when that cannot be told. */
static int runs_alone(const spisor_program *program) {
    int has_newer = 0;
    int count = 0;
    cJSON *runs = runtime_live_runs(program->state, runtime_now_milliseconds(), &has_newer);
    const cJSON *run;
    cJSON_ArrayForEach(run, runs) {
        count += cJSON_HasObjectItem(run, program->place.id) ? 1 : 0;
    }
    int is_alone = runs != NULL && !has_newer && count <= 1;
    cJSON_Delete(runs);
    return is_alone;
}

/** Reverses every change recorded for the program, adding to said what the user made of one; 0 with *refusal set. */
static int reverse_changes(spisor_program *program, spisor_text *said, cJSON **refusal) {
    const runtime_changes_definition *changes = spisor_program_service(program, "changes", CHANGES_REVISION, refusal);
    if (changes == NULL) {
        return 0;
    }
    runtime_changes_reverse_argument argument = SPISOR_INIT(runtime_changes_reverse_argument);
    runtime_changes_reverse_answer answer = SPISOR_INIT(runtime_changes_reverse_answer);
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    argument.state = program->state;
    argument.host = program->place.id;
    int is_reversed = changes->reverse(changes->context, &argument, &answer, &why) == SPISOR_OK;
    for (size_t index = 0; index < answer.drifted_count; index++) {
        spisor_text_add(said, "; ");
        spisor_text_add(said, answer.drifted[index].detail);
    }
    *refusal = runtime_refusal_of(&why);
    changes->release_refusal(changes->context, &why);
    changes->release_reverse_answer(changes->context, &answer);
    return is_reversed;
}

static int forget(spisor_program *program, cJSON **refusal) {
    const runtime_registry_definition *registry =
        spisor_program_service(program, "registry", REGISTRY_REVISION, refusal);
    if (registry == NULL) {
        return 0;
    }
    runtime_registry_forget_argument argument = SPISOR_INIT(runtime_registry_forget_argument);
    runtime_registry_forget_answer answer = SPISOR_INIT(runtime_registry_forget_answer);
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    argument.state = program->state;
    argument.cache = program->cache;
    argument.id = program->place.id;
    int is_forgotten = registry->forget(registry->context, &argument, &answer, &why) == SPISOR_OK;
    *refusal = runtime_refusal_of(&why);
    registry->release_refusal(registry->context, &why);
    return is_forgotten;
}

/** Deletes which versions the program runs, or adds to said that it could not. */
static void drop_references(const spisor_program *program, spisor_text *said) {
    char *problem = NULL;
    char *path = runtime_host_references_path(program->state, program->place.id, &problem);
    if (path == NULL || runtime_remove_file_entry(path) != RUNTIME_ENTRY_DONE) {
        spisor_text_add(said, "; " RUNTIME_REFERENCES_FILE " stays");
    }
    spisor_memory_release(path);
    spisor_memory_release(problem);
}

static int needs_plugins(const spisor_program *program) {
    return runtime_json_text(program->manifest, "frontDoor") != NULL ||
           cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(program->manifest, "requires")) > 0;
}

static void take_back(spisor_program *program, const char *label, spisor_text *said) {
    cJSON *refusal = NULL;
    spisor_text kept;
    spisor_text_start(&kept);
    int is_taken_back = reverse_changes(program, &kept, &refusal) && forget(program, &refusal);
    if (is_taken_back) {
        drop_references(program, &kept);
    }
    spisor_text_add(said, is_taken_back ? "; what was registered of " : "; ");
    spisor_text_add(said, label);
    spisor_text_add(said, is_taken_back ? " is taken back" : " could not be taken back completely");
    if (refusal != NULL) {
        spisor_text_add(said, ": ");
        spisor_text_add(said, runtime_json_text(refusal, "message"));
    }
    if (is_taken_back && needs_plugins(program)) {
        spisor_text_add(said, ", but for the settings of its plugins");
    }
    char *rest = spisor_text_finish(&kept);
    spisor_text_add(said, rest == NULL ? "" : rest);
    spisor_memory_release(rest);
    cJSON_Delete(refusal);
}

/** Whether a registration of the program is there that nobody can read. */
static int is_unreadable(const spisor_program *program) {
    cJSON *registration = NULL;
    runtime_registry_answer loaded = runtime_registry_load(program->state, program->place.id, &registration);
    cJSON_Delete(registration);
    return loaded == RUNTIME_REGISTRY_UNREADABLE || loaded == RUNTIME_REGISTRY_INVALID;
}

void program_settle_refused(spisor_program *program, int was_registered, cJSON *refusal) {
    const char *message = runtime_json_text(refusal, "message");
    const char *label = runtime_json_text(program->manifest, "label");
    int is_unread = message != NULL && label != NULL && is_unreadable(program);
    if (message == NULL || label == NULL ||
        (!is_unread && program_is_registered(program, program->place.version) != 1)) {
        return;
    }
    spisor_text said;
    spisor_text_start(&said);
    spisor_text_add(&said, message);
    if (is_unread) {
        spisor_text_add(&said, "; what was registered of ");
        spisor_text_add(&said, label);
        spisor_text_add(&said, " stays, since its registration cannot be read");
    } else if (was_registered == 0 && runs_alone(program)) {
        take_back(program, label, &said);
    } else {
        spisor_text_add(&said, "; ");
        spisor_text_add(&said, label);
        spisor_text_add(&said, " stays registered with its commands, and its next start tries again");
    }
    char *whole = spisor_text_finish(&said);
    cJSON *text = whole == NULL ? NULL : cJSON_CreateString(whole);
    if (text != NULL && !cJSON_ReplaceItemInObjectCaseSensitive(refusal, "message", text)) {
        cJSON_Delete(text);
    }
    spisor_memory_release(whole);
}
