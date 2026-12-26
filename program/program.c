#include "program/program.h"

#include <string.h>

#include "active_set.h"
#include "answer.h"
#include "boot_hint.h"
#include "cli/options.h"
#include "cli/output.h"
#include "cli/words.h"
#include "host_advice.h"
#include "json_service.h"
#include "native_host.h"
#include "open_libraries.h"
#include "own_place.h"
#include "own_run.h"
#include "paths.h"
#include "places.h"
#include "process_environment.h"
#include "program/action.h"
#include "program/environment.h"
#include "program/state.h"
#include "refusal_json.h"
#include "runtime/places.h"
#include "same_place.h"
#include "spisor/allocation.h"
#include "spisor/path.h"
#include "text_copy.h"

#define HOSTS_REVISION 1
#define REGISTER_WORD "register"
#define REGISTER_FIX "have spisor-host install register this program"
#define AGAIN_MESSAGE "an update replaced the installed versions while this start began"
#define AGAIN_FIX "start it again"

/** A folder an install hands over: its flag, and the variable a library would look the folder up in. */
typedef struct handed_folder {
    const char *flag;
    const char *variable;
} handed_folder;

enum { HANDED_PORTABLE, HANDED_STATE, HANDED_CACHE, HANDED_FOLDERS };
enum { HANDED_RESULT = HANDED_FOLDERS, HANDED_OPTIONS };

static const handed_folder HANDED[HANDED_FOLDERS] = {{"portable", RUNTIME_PORTABLE_VARIABLE},
                                                     {"state", RUNTIME_STATE_VARIABLE},
                                                     {"cache", RUNTIME_CACHE_VARIABLE}};

static int is_absolute(const char *path) {
    return path != NULL && spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, path);
}

/** Has every library find the handed folders where it would look for those of the machine. */
static const char *put_folder(cJSON *environment, const handed_folder *folder, const char *path) {
    int is_put = spisor_program_set_variable(environment, folder->variable, path);
    return is_put ? spisor_program_variable(environment, folder->variable) : NULL;
}

/** Goes by the folders options name, each of which has to be there; 0 as spisor_program_open. */
static int take_folders(spisor_program *program, const cli_option *options, cJSON **refusal) {
    const char **places[HANDED_FOLDERS] = {&program->portable, &program->state, &program->cache};
    for (size_t index = 0; index < HANDED_FOLDERS; index++) {
        const char *path = cli_last_value(&options[index]);
        if (!is_absolute(path)) {
            const char *parts[3] = {REGISTER_WORD " needs --", HANDED[index].flag, " with the folder of the install"};
            *refusal = spisor_refusal_json(parts, 3, REGISTER_FIX);
            return 0;
        }
        *places[index] = put_folder(program->environment, &HANDED[index], path);
        if (*places[index] == NULL) {
            return 0;
        }
    }
    return 1;
}

/** Takes the file the answer goes to, so that a refusal reaches the install too. */
static int take_result(spisor_program *program, const cli_option *options, cJSON **refusal) {
    const char *result = cli_last_value(&options[HANDED_RESULT]);
    if (!is_absolute(result)) {
        *refusal = runtime_refusal(REGISTER_WORD " needs --result with the file its answer goes to", REGISTER_FIX);
        return 0;
    }
    program->result = spisor_copy_text(result);
    return program->result != NULL;
}

static int read_handed(spisor_program *program, int count, char **arguments, cJSON **refusal) {
    cli_option options[HANDED_OPTIONS] = {{HANDED[0].flag, NULL}, {HANDED[1].flag, NULL}, {HANDED[2].flag, NULL},
                                          {"result", NULL}};
    char *problem = NULL;
    int is_read = cli_parse_options(count, arguments, options, HANDED_OPTIONS, NULL, &problem);
    if (!is_read && problem != NULL) {
        *refusal = runtime_refusal(problem, REGISTER_FIX);
    }
    is_read = is_read && take_result(program, options, refusal) && take_folders(program, options, refusal);
    spisor_memory_release(problem);
    cli_free_options(options, HANDED_OPTIONS);
    return is_read;
}

static int read_places(spisor_program *program, cJSON **refusal) {
    if (!runtime_resolve_places_answer(program->environment, &program->places, refusal)) {
        return 0;
    }
    program->portable = program->places.portable;
    program->state = program->places.state;
    program->cache = program->places.cache;
    return 1;
}

/** Whether the program lies in the cache its folders name; 0 as spisor_program_open. */
static int lies_in_cache(const spisor_program *program, cJSON **refusal) {
    int is_same = runtime_is_same_place(program->place.cache, program->cache);
    if (is_same == 0) {
        const char *parts[4] = {"this program lies in ", program->place.cache, ", and the set it is to run with in ",
                                program->cache};
        *refusal = spisor_refusal_json(parts, 4, "start it by its command, from an environment that names one install");
    }
    return is_same == 1;
}

/** The libraries the set in use has this program load, {<id>: {version, directory, binary?}}; NULL as the hint. */
static cJSON *recorded_libraries(const spisor_program *program, int *out_of_memory) {
    cJSON *hint = runtime_read_boot_hint(program->cache, program->place.id, out_of_memory);
    cJSON *libraries = cJSON_DetachItemFromObjectCaseSensitive(hint, "libraries");
    cJSON_Delete(hint);
    return libraries;
}

/**
 * Whether the set in use still names the libraries read before.
 *
 * @implNote Asked once they are in the run record: an install that replaced one before that may have had it swept.
 */
static int are_libraries_current(const spisor_program *program, cJSON **refusal) {
    int out_of_memory = 0;
    cJSON *libraries = recorded_libraries(program, &out_of_memory);
    int is_same = libraries != NULL && cJSON_Compare(libraries, program->libraries, 1);
    *refusal = is_same || out_of_memory ? NULL : runtime_refusal(AGAIN_MESSAGE, AGAIN_FIX);
    cJSON_Delete(libraries);
    return is_same;
}

static int read_set(spisor_program *program, cJSON **refusal) {
    int out_of_memory = 0;
    if (!runtime_is_set_usable(program->cache, refusal) ||
        !runtime_is_version_in_use(program->cache, program->place.id, program->place.version, refusal)) {
        return 0;
    }
    program->manifest = runtime_native_host(program->cache, program->place.id, program->place.version, refusal);
    if (program->manifest == NULL) {
        return 0;
    }
    program->libraries = recorded_libraries(program, &out_of_memory);
    if (program->libraries == NULL && !out_of_memory) {
        const char *parts[2] = {"the set in use does not say which libraries belong to ", program->place.id};
        *refusal = spisor_refusal_json(parts, 2, RUNTIME_MEND_FIX);
    }
    return program->libraries != NULL && program_add_to_run(program, program->libraries, refusal) &&
           are_libraries_current(program, refusal);
}

static int open_program(spisor_program *program, int count, char **arguments, cJSON **refusal) {
    program->is_registering = count > 0 && strcmp(arguments[0], REGISTER_WORD) == 0;
    program->environment = spisor_process_environment();
    if (program->environment == NULL ||
        !(program->is_registering ? read_handed(program, count - 1, arguments + 1, refusal)
                                  : read_places(program, refusal)) ||
        !program_find_place(&program->place, refusal) || !lies_in_cache(program, refusal) ||
        !program_start_run(program, refusal)) {
        return 0;
    }
    program_reached("recorded");
    if (!read_set(program, refusal)) {
        return 0;
    }
    program_reached("read");
    return program_open_libraries(program, refusal);
}

void program_name_fix(const spisor_program *program, cJSON *refusal) {
    int out_of_memory = 0;
    const char *fix = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(refusal, "fix"));
    if (fix == NULL || program->cache == NULL || !runtime_names_host(fix)) {
        return;
    }
    char *executable = runtime_host_to_name(program->cache, &out_of_memory);
    if (executable != NULL) {
        runtime_name_every_fix(refusal, executable);
    }
    spisor_memory_release(executable);
}

static spisor_program *new_program(void) {
    spisor_program *program = spisor_memory_allocate_zeroed(1, sizeof *program);
    if (program == NULL) {
        return NULL;
    }
    const spisor_mutex unheld = SPISOR_MUTEX_INIT;
    const runtime_places_answer unresolved = SPISOR_INIT(runtime_places_answer);
    program->saying = unheld;
    program->run.mutex = unheld;
    program->places = unresolved;
    program->said = cJSON_CreateArray();
    if (program->said == NULL) {
        spisor_memory_release(program);
        return NULL;
    }
    return program;
}

int spisor_program_open(spisor_program **program, int count, char **arguments, cJSON **refusal) {
    *refusal = NULL;
    *program = new_program();
    if (*program == NULL) {
        return 0;
    }
    if (open_program(*program, count, arguments, refusal)) {
        return 1;
    }
    program_name_fix(*program, *refusal);
    if ((*program)->result != NULL) {
        program_write_refused((*program)->result, *refusal);
    }
    spisor_program_close(*program);
    *program = NULL;
    return 0;
}

int spisor_program_is_registering(const spisor_program *program) {
    return program->is_registering;
}

const cJSON *spisor_program_manifest(const spisor_program *program) {
    return program->manifest;
}

const char *spisor_program_folder(const spisor_program *program) {
    return program->place.folder;
}

const cJSON *spisor_program_environment(const spisor_program *program) {
    return program->environment;
}

const char *spisor_program_state(const spisor_program *program) {
    return program->state;
}

const char *spisor_program_cache(const spisor_program *program) {
    return program->cache;
}

static int run_action(spisor_program *program, const program_action *action) {
    cJSON *refusal = NULL;
    const runtime_hosts_definition *hosts = spisor_program_service(program, "hosts", HOSTS_REVISION, &refusal);
    if (hosts == NULL) {
        return cli_refuse(refusal);
    }
    const program_action_caller caller = {program->environment, program->state, hosts, NULL, NULL, NULL};
    return program_run_action(&caller, action);
}

int spisor_program_action(spisor_program *program, int count, char **arguments) {
    program_action action;
    int code = program_read_action(&action, program->place.id, count, arguments);
    if (code == CLI_EXIT_DONE) {
        code = run_action(program, &action);
    }
    program_free_action(&action);
    return code;
}

static void write_line(const char *line) {
    cli_write(1, line);
    cli_write(1, "\n");
}

void spisor_program_say(spisor_program *program, const char *text) {
    char *line = cli_printable(text);
    if (line == NULL) {
        return;
    }
    spisor_mutex_lock(&program->saying);
    write_line(line);
    cJSON *kept = cJSON_CreateString(line);
    if (!cJSON_AddItemToArray(program->said, kept)) {
        cJSON_Delete(kept);
    }
    spisor_mutex_unlock(&program->saying);
    spisor_memory_release(line);
}

void spisor_program_say_again(spisor_program *program) {
    const cJSON *line;
    spisor_mutex_lock(&program->saying);
    cJSON_ArrayForEach(line, program->said) {
        write_line(line->valuestring);
    }
    spisor_mutex_unlock(&program->saying);
}

void spisor_program_close(spisor_program *program) {
    if (program == NULL) {
        return;
    }
    program_close_libraries(program);
    program_finish_run(program);
    const runtime_places_definition *places = runtime_places_definition_of();
    places->release_answer(places->context, &program->places);
    program_free_place(&program->place);
    cJSON_Delete(program->libraries);
    cJSON_Delete(program->manifest);
    cJSON_Delete(program->environment);
    cJSON_Delete(program->said);
    spisor_memory_release(program->result);
    spisor_memory_release(program);
}
