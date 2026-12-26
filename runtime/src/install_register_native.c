#include "install_register_native.h"

#include <stdio.h>
#include <string.h>

#include "active_set.h"
#include "allocation.h"
#include "host_path.h"
#include "host_plugins.h"
#include "install_report.h"
#include "install_support.h"
#include "json_members.h"
#include "json_service.h"
#include "native_host.h"
#include "places.h"
#include "process_run.h"
#include "refusal_json.h"
#include "registry.h"
#include "run_result.h"
#include "runnable.h"
#include "spisor/file.h"
#include "spisor/json_file.h"
#include "text_builder.h"

#define MOST_MILLISECONDS 120000u
#define TRY_AGAIN_FIX "run spisor-host update to try again; if it stays so, report it to who made that host"

/** A native host being asked to register itself. */
typedef struct asked_host {
    const char *id;
    const char *version;
    const char *label;
    cJSON *manifest;
} asked_host;

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int report_refusal(runtime_install_run *run, const asked_host *host, cJSON *refusal) {
    return refusal != NULL && runtime_install_report_refusal(run->report, host->id, refusal);
}

/** Reports that the host's program did not register it; `ending` says how it ended and `errors` what it said. */
static int report_silent(runtime_install_run *run, const asked_host *host, const char *ending, const char *errors) {
    const char *parts[6] = {host->label, " could not be registered: its program ", ending,
                            errors[0] == 0 ? "" : ", saying: ", errors, ""};
    return report_refusal(run, host, spisor_refusal_json(parts, 6, TRY_AGAIN_FIX));
}

/** The program of the host, freed, made runnable; NULL when memory runs out. */
static char *program_of(const runtime_install_run *run, const asked_host *host) {
    char *key = runtime_executable_key(host->id, run->platform);
    const char *segments[5] = {run->cache, "bundles", host->id, host->version, key};
    char *program = key == NULL ? NULL : runtime_joined_segments(segments, 5);
    spisor_memory_release(key);
    if (program != NULL) {
        runtime_make_runnable(program);
    }
    return program;
}

/** One folder of the install: the flag its program is handed it by, and the variable a library would look it up in. */
typedef struct handed_folder {
    const char *flag;
    const char *variable;
    const char *path;
} handed_folder;

#define HANDED_FOLDERS 3

static void folders_of(const runtime_install_run *run, handed_folder folders[HANDED_FOLDERS]) {
    folders[0] = (handed_folder){"--portable", RUNTIME_PORTABLE_VARIABLE, run->portable};
    folders[1] = (handed_folder){"--state", RUNTIME_STATE_VARIABLE, run->state};
    folders[2] = (handed_folder){"--cache", RUNTIME_CACHE_VARIABLE, run->cache};
}

static cJSON *arguments_for(const runtime_install_run *run, const char *result) {
    handed_folder folders[HANDED_FOLDERS];
    cJSON *arguments = cJSON_CreateArray();
    int built = arguments != NULL && runtime_install_add_text(arguments, "register") &&
                runtime_install_add_text(arguments, "--result") && runtime_install_add_text(arguments, result);
    folders_of(run, folders);
    for (size_t index = 0; index < HANDED_FOLDERS; index++) {
        built = built && runtime_install_add_text(arguments, folders[index].flag) &&
                runtime_install_add_text(arguments, folders[index].path);
    }
    if (!built) {
        cJSON_Delete(arguments);
        return NULL;
    }
    return arguments;
}

/** Takes every spelling of the variable name out of environment, since Windows knows no case in it. */
static void drop_variable(cJSON *environment, const char *name) {
    while (cJSON_GetObjectItem(environment, name) != NULL) {
        cJSON_DeleteItemFromObject(environment, name);
    }
}

/**
 * The environment of the install with its own folders in it, so that what the program loads finds no other
 * installation either; NULL when memory runs out.
 */
static cJSON *environment_for(const runtime_install_run *run) {
    handed_folder folders[HANDED_FOLDERS];
    cJSON *environment = cJSON_Duplicate(run->environment, 1);
    int built = environment != NULL;
    folders_of(run, folders);
    for (size_t index = 0; index < HANDED_FOLDERS; index++) {
        drop_variable(environment, folders[index].variable);
        built = built && cJSON_AddStringToObject(environment, folders[index].variable, folders[index].path) != NULL;
    }
    if (!built) {
        cJSON_Delete(environment);
        return NULL;
    }
    return environment;
}

static int is_registered(const runtime_install_run *run, const asked_host *host, int *out_of_memory) {
    cJSON *registration = NULL;
    runtime_registry_answer loaded = runtime_registry_load(run->state, host->id, &registration);
    const char *version = runtime_json_text(registration, "version");
    int is_current = version != NULL && strcmp(version, host->version) == 0;
    *out_of_memory = loaded == RUNTIME_REGISTRY_OUT_OF_MEMORY;
    cJSON_Delete(registration);
    return is_current;
}

static int report_disabled(runtime_install_run *run, const asked_host *host, const cJSON *said) {
    cJSON *plugins = runtime_install_texts_with(member(host->manifest, "requires"),
                                                runtime_json_text(host->manifest, "frontDoor"));
    runtime_plugged_host plugged = {host->id, host->version, runtime_json_text(said, "home"), plugins};
    int reported = plugins != NULL && (plugged.home == NULL || runtime_report_disabled_plugins(run, &plugged));
    cJSON_Delete(plugins);
    return reported;
}

/** Adds what the program said to the report's loaders, with the id and label it is known by; 0 out of memory. */
static int report_said(runtime_install_run *run, const asked_host *host, const cJSON *said) {
    cJSON *row = cJSON_Duplicate(said, 1);
    cJSON_DeleteItemFromObjectCaseSensitive(row, "id");
    cJSON_DeleteItemFromObjectCaseSensitive(row, "label");
    int built = row != NULL && cJSON_AddStringToObject(row, "id", host->id) != NULL &&
                cJSON_AddStringToObject(row, "label", host->label) != NULL;
    if (!built || !cJSON_AddItemToArray(cJSON_GetObjectItemCaseSensitive(run->report, "loaders"), row)) {
        cJSON_Delete(row);
        return 0;
    }
    return 1;
}

/** Reports what the program, which ended with code, wrote as said and to its standard error; *done when it is over. */
static int report_answer(runtime_install_run *run, const asked_host *host, const cJSON *said, int64_t code,
                         const char *errors, int *done) {
    char ending[64];
    int out_of_memory = 0;
    snprintf(ending, sizeof ending, "ended with %lld", (long long)code);
    if (runtime_is_refusal(member(said, "refused"))) {
        return report_refusal(run, host, cJSON_Duplicate(member(said, "refused"), 1));
    }
    if (code != 0 || !cJSON_IsObject(said)) {
        return report_silent(run, host, code != 0 ? ending : "wrote no answer", errors);
    }
    *done = runtime_is_refusal(member(said, "missing")) || is_registered(run, host, &out_of_memory);
    if (out_of_memory) {
        return 0;
    }
    return *done ? report_said(run, host, said) && report_disabled(run, host, said)
                 : report_silent(run, host, "ended without having done it", errors);
}

/** What the program wrote to result, which is removed; NULL for nothing a JSON reader takes, or out of memory. */
static cJSON *take_answer(const char *result, int *out_of_memory) {
    char *text = runtime_take_result(result, 0, out_of_memory);
    spisor_json_file_state state = SPISOR_JSON_FILE_UNREADABLE;
    cJSON *said = text == NULL ? NULL : spisor_parse_json_text((const uint8_t *)text, strlen(text), &state);
    *out_of_memory = *out_of_memory || state == SPISOR_JSON_FILE_OUT_OF_MEMORY;
    spisor_memory_release(text);
    return said;
}

/** Starts the host's program, which writes its answer to the file result, and reports it. */
static int ask(runtime_install_run *run, const asked_host *host, const char *result, int *done) {
    char *program = program_of(run, host);
    cJSON *arguments = arguments_for(run, result);
    cJSON *environment = environment_for(run);
    runtime_reported_run reported = {program, arguments, environment, NULL, NULL, MOST_MILLISECONDS};
    int64_t code = 0;
    char *errors = NULL;
    char *problem = NULL;
    int cancelled = 0;
    int out_of_memory = 0;
    int ran = program != NULL && arguments != NULL && environment != NULL &&
              runtime_run_reporting_errors(&reported, &code, &errors, &cancelled, &problem);
    cJSON *said = take_answer(result, &out_of_memory);
    int reported_it = ran ? !out_of_memory && errors != NULL && report_answer(run, host, said, code, errors, done)
                          : problem != NULL && report_silent(run, host, "could not be run", problem);
    cJSON_Delete(said);
    spisor_memory_release(problem);
    spisor_memory_release(errors);
    cJSON_Delete(environment);
    cJSON_Delete(arguments);
    spisor_memory_release(program);
    return reported_it;
}

/** A path for the program's answer in the results folder, which is made; NULL also with *out_of_memory set. */
static char *result_path(const runtime_install_run *run, int *out_of_memory) {
    char *folder = runtime_joined(run->state, RUNTIME_RESULTS_FOLDER);
    *out_of_memory = folder == NULL || spisor_make_directories(folder) == SPISOR_OUT_OF_MEMORY;
    spisor_memory_release(folder);
    return *out_of_memory ? NULL : runtime_fresh_result_path(run->state, out_of_memory);
}

int runtime_install_finish_native_host(runtime_install_run *run, const cJSON *row, int *done) {
    asked_host host = {runtime_json_text(row, "id"), NULL, NULL, NULL};
    cJSON *refusal = NULL;
    host.version = runtime_active_version(run->draft, host.id);
    *done = host.version == NULL;
    if (*done) {
        return 1;
    }
    host.manifest = runtime_native_host(run->cache, host.id, host.version, &refusal);
    if (host.manifest == NULL) {
        return report_refusal(run, &host, refusal);
    }
    host.label = runtime_json_text(host.manifest, "label");
    int out_of_memory = 0;
    char *result = result_path(run, &out_of_memory);
    int asked = result != NULL ? ask(run, &host, result, done)
                               : !out_of_memory && report_refusal(run, &host,
                                                                  runtime_refusal(RUNTIME_UNNAMED_RESULT_MESSAGE,
                                                                                  RUNTIME_UNNAMED_RESULT_FIX));
    spisor_memory_release(result);
    cJSON_Delete(host.manifest);
    return asked;
}
