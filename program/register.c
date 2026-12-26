#include <math.h>
#include <string.h>

#include "active_set.h"
#include "answer.h"
#include "catalog_time.h"
#include "definition_support.h"
#include "file_times.h"
#include "json_members.h"
#include "json_service.h"
#include "platform_key.h"
#include "program/state.h"
#include "program/take_back.h"
#include "runtime/hosts.h"
#include "spisor/allocation.h"
#include "text_builder.h"
#include "unfinished.h"

#define SERVICE_REVISION 1

/** Adds {<first>, message, fix} to rows; 0 when memory runs out. */
static int add_row(cJSON *rows, const char *name, const char *value, const char *message_name, const char *message,
                   const char *fix) {
    cJSON *row = cJSON_CreateObject();
    int built = row != NULL && runtime_json_add_text(row, name, value) &&
                runtime_json_add_text(row, message_name, message) && runtime_json_add_text(row, "fix", fix);
    if (!built || !cJSON_AddItemToArray(rows, row)) {
        cJSON_Delete(row);
        return 0;
    }
    return 1;
}

static int add_registered(cJSON *answer, const char *home, const runtime_install_register_loader_answer *registered) {
    cJSON *commands = cJSON_AddStringToObject(answer, "home", home) == NULL ? NULL
                                                                           : cJSON_AddArrayToObject(answer, "commands");
    cJSON *refused = commands == NULL ? NULL : cJSON_AddArrayToObject(answer, "refusedCommands");
    int added = refused != NULL;
    for (size_t index = 0; added && index < registered->command_count; index++) {
        added = cJSON_AddItemToArray(commands, cJSON_CreateString(registered->commands[index]));
    }
    for (size_t index = 0; added && index < registered->refused_command_count; index++) {
        const runtime_install_refused_command *row = &registered->refused_commands[index];
        added = add_row(refused, "name", row->name, "message", row->detail, row->fix);
    }
    return added;
}

static int add_settled(cJSON *answer, const runtime_changes_settle_answer *settled) {
    cJSON *entry = cJSON_AddObjectToObject(answer, "entry");
    cJSON *left = entry == NULL || cJSON_AddTrueToObject(entry, "written") == NULL ? NULL
                                                                                   : cJSON_AddArrayToObject(entry, "left");
    int added = left != NULL;
    for (size_t index = 0; added && index < settled->left_count; index++) {
        const runtime_change_left *row = &settled->left[index];
        added = add_row(left, "path", row->path, "reason", row->reason, row->fix);
    }
    return added;
}

/** The texts a provenance points at. */
typedef struct origin_texts {
    char os[32];
    char installed_at[RUNTIME_CATALOG_TIME_SIZE];
} origin_texts;

/** That the program came from the catalog into its folder, now, for this build's platform; 0 when that has no words. */
static int fill_origin(const spisor_program *program, origin_texts *texts, runtime_registry_provenance *origin) {
    const char *key = runtime_platform_key();
    size_t length = strcspn(key, "-");
    if (key[length] == '\0' || length >= sizeof texts->os ||
        !runtime_catalog_format_time(floor(runtime_now_milliseconds()), texts->installed_at)) {
        return 0;
    }
    memcpy(texts->os, key, length);
    texts->os[length] = '\0';
    origin->method = "catalog";
    origin->version = program->place.version;
    origin->location = program->place.folder;
    origin->os = texts->os;
    origin->architecture = key + length + 1;
    origin->installed_at = texts->installed_at;
    return 1;
}

/** Registers the host and asks for its commands, as answer says then; 0 as spisor_program_register. */
static int register_host(spisor_program *program, const spisor_program_registration *asked, cJSON *answer,
                         cJSON **refusal) {
    const runtime_hosts_definition *hosts = spisor_program_service(program, "hosts", SERVICE_REVISION, refusal);
    origin_texts texts;
    runtime_registry_provenance origin = SPISOR_INIT(runtime_registry_provenance);
    if (hosts == NULL || !fill_origin(program, &texts, &origin)) {
        return 0;
    }
    runtime_registration registration = SPISOR_INIT(runtime_registration);
    runtime_hosts_register_argument argument = SPISOR_INIT(runtime_hosts_register_argument);
    runtime_install_register_loader_answer registered = SPISOR_INIT(runtime_install_register_loader_answer);
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    runtime_variable *environment = runtime_variables_of_json(program->environment, &argument.environment_count);
    registration.id = program->place.id;
    registration.version = program->place.version;
    registration.home = asked->home;
    registration.provenance = &origin;
    registration.requires_command = asked->requires_command != 0;
    argument.registration = &registration;
    argument.environment = environment;
    argument.portable = program->portable;
    argument.state = program->state;
    argument.cache = program->cache;
    spisor_status status = environment == NULL ? SPISOR_OUT_OF_MEMORY
                                               : hosts->register_host(hosts->context, &argument, &registered, &why);
    int is_registered = status == SPISOR_OK && add_registered(answer, asked->home, &registered);
    *refusal = runtime_refusal_of(&why);
    hosts->release_refusal(hosts->context, &why);
    hosts->release_register_answer(hosts->context, &registered);
    spisor_memory_release(environment);
    return is_registered;
}

static runtime_changes_settle_argument entry_argument(const spisor_program *program,
                                                      const spisor_program_registration *asked) {
    runtime_changes_settle_argument argument = SPISOR_INIT(runtime_changes_settle_argument);
    argument.state = program->state;
    argument.host = program->place.id;
    argument.root = asked->root;
    argument.changes = asked->changes;
    argument.change_count = asked->change_count;
    argument.cache = program->cache;
    argument.version = program->place.version;
    return argument;
}

/** Whether nothing stands in the way of the entry asked says, before anything is written; 0 as spisor_program_register. */
static int may_settle(spisor_program *program, const spisor_program_registration *asked, cJSON **refusal) {
    const runtime_changes_definition *changes = spisor_program_service(program, "changes", CHANGES_REVISION, refusal);
    if (changes == NULL) {
        return 0;
    }
    runtime_changes_settle_argument argument = entry_argument(program, asked);
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    int is_free = changes->look(changes->context, &argument, &why) == SPISOR_OK;
    *refusal = runtime_refusal_of(&why);
    changes->release_refusal(changes->context, &why);
    return is_free;
}

/** Makes the entry what asked says; 0 as spisor_program_register. */
static int settle_entry(spisor_program *program, const spisor_program_registration *asked, cJSON *answer,
                        cJSON **refusal) {
    const runtime_changes_definition *changes = spisor_program_service(program, "changes", CHANGES_REVISION, refusal);
    if (changes == NULL) {
        return 0;
    }
    runtime_changes_settle_argument argument = entry_argument(program, asked);
    runtime_changes_settle_answer settled = SPISOR_INIT(runtime_changes_settle_answer);
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    int is_settled = changes->settle(changes->context, &argument, &settled, &why) == SPISOR_OK &&
                     add_settled(answer, &settled);
    *refusal = runtime_refusal_of(&why);
    changes->release_refusal(changes->context, &why);
    changes->release_settle_answer(changes->context, &settled);
    return is_settled;
}

/** Adds what was said meanwhile, for an install that shows no more of this program than its answer. */
static int add_said(spisor_program *program, cJSON *answer) {
    cJSON *lines = program_said_lines(&program->said);
    int is_silent = lines != NULL && lines->child == NULL;
    cJSON *said = lines == NULL || is_silent ? NULL : cJSON_AddArrayToObject(answer, "said");
    int added = said != NULL || is_silent;
    const cJSON *line;
    cJSON_ArrayForEach(line, lines) {
        added = added && add_row(said, "message", line->valuestring, "message", NULL, NULL);
    }
    cJSON_Delete(lines);
    return added;
}

/** Writes answer to the result once, when an install waits for one. */
static int answer_install(spisor_program *program, cJSON *answer, cJSON **refusal) {
    if (!program->is_registering || program->is_answered) {
        return 1;
    }
    program->is_answered = add_said(program, answer) && program_write_answer(program->result, answer, refusal);
    return program->is_answered;
}

void spisor_program_refuse(spisor_program *program, cJSON *refusal) {
    program_name_fix(program, refusal);
    if (program->is_registering && !program->is_answered) {
        program_write_refused(program->result, refusal);
        program->is_answered = 1;
    }
}

char *spisor_program_find_home(spisor_program *program, const spisor_program_home_place *places, size_t count,
                               cJSON **refusal) {
    char *home = spisor_program_home(program->environment, places, count, refusal);
    if (home == NULL) {
        spisor_program_refuse(program, *refusal);
    }
    return home;
}

/**
 * @implNote Only a first registration of an install looks first, being the one that is taken back when its entry is
 * refused: every command would else register it and take it back until the user mended the file. Any other stays, so
 * its program goes on. A refused look wrote nothing, so what is registered then is another start's.
 */
int spisor_program_register(spisor_program *program, const spisor_program_registration *registration, cJSON **answer,
                            cJSON **refusal) {
    cJSON *made = cJSON_CreateObject();
    int was_registered = program_is_registered(program, NULL);
    *refusal = NULL;
    int is_first = program->is_registering && was_registered == 0;
    int is_begun = made != NULL && (!is_first || may_settle(program, registration, refusal));
    int is_registered = is_begun && register_host(program, registration, made, refusal);
    program_reached("registered");
    int is_settled = is_registered && settle_entry(program, registration, made, refusal);
    program_reached("settled");
    int is_done = is_settled && answer_install(program, made, refusal);
    if (is_begun && !is_settled && program->is_registering) {
        program_settle_refused(program, was_registered, *refusal);
    }
    if (!is_done) {
        spisor_program_refuse(program, *refusal);
    }
    if (!is_done || answer == NULL) {
        cJSON_Delete(made);
        made = NULL;
    }
    if (answer != NULL) {
        *answer = made;
    }
    return is_done;
}

static int say_parts(spisor_program *program, const char *const *parts, size_t count) {
    char *line = spisor_joined_text(parts, count);
    if (line != NULL) {
        spisor_program_say(program, line);
    }
    spisor_memory_release(line);
    return line != NULL;
}

static int say_unfinished(spisor_program *program, const cJSON *refusal) {
    const char *parts[4] = {"the last install is not finished: ", runtime_json_text(refusal, "message"), ". ",
                            runtime_json_text(refusal, "fix")};
    return say_parts(program, parts, 4);
}

/** Says of each file in left, as add_settled lists them, why it was left; 0 when memory runs out. */
static int say_left(spisor_program *program, const cJSON *left) {
    int is_said = 1;
    const cJSON *row;
    cJSON_ArrayForEach(row, left) {
        const char *parts[5] = {runtime_json_text(row, "path"), ": ", runtime_json_text(row, "reason"), ". ",
                                runtime_json_text(row, "fix")};
        is_said = say_parts(program, parts, 5) && is_said;
    }
    return is_said;
}

/** Says of each command in refused, as add_registered lists them, why it could not be taken; 0 as say_left. */
static int say_refused_commands(spisor_program *program, const cJSON *refused) {
    int is_said = 1;
    const cJSON *row;
    cJSON_ArrayForEach(row, refused) {
        const char *parts[7] = {runtime_json_text(row, "name"), " does not start ",
                                runtime_json_text(program->manifest, "label"), ": ",
                                runtime_json_text(row, "message"), ". ", runtime_json_text(row, "fix")};
        is_said = say_parts(program, parts, 7) && is_said;
    }
    return is_said;
}

static int register_and_say(spisor_program *program, const spisor_program_registration *registration, cJSON **refusal) {
    cJSON *answer = NULL;
    int is_registered = spisor_program_register(program, registration, &answer, refusal);
    const cJSON *entry = cJSON_GetObjectItemCaseSensitive(answer, "entry");
    int is_said = say_refused_commands(program, cJSON_GetObjectItemCaseSensitive(answer, "refusedCommands")) &&
                  say_left(program, cJSON_GetObjectItemCaseSensitive(entry, "left"));
    cJSON_Delete(answer);
    return is_registered && is_said;
}

int spisor_program_finish_registration(spisor_program *program, const spisor_program_registration *registration,
                                       cJSON **refusal) {
    int out_of_memory = 0;
    *refusal = NULL;
    int is_current = program_is_registered(program, program->place.version);
    cJSON *set = is_current < 0 ? NULL : runtime_read_active_set(program->cache, &out_of_memory);
    int is_left = runtime_is_host_unfinished(set, program->place.id);
    cJSON_Delete(set);
    if (is_current < 0 || out_of_memory) {
        return 0;
    }
    if ((is_current && !is_left) || register_and_say(program, registration, refusal)) {
        return 1;
    }
    if (*refusal == NULL || program_is_registered(program, program->place.version) != 1 ||
        !say_unfinished(program, *refusal)) {
        return 0;
    }
    cJSON_Delete(*refusal);
    *refusal = NULL;
    return 1;
}

int spisor_program_report_missing(spisor_program *program, const char *message, const char *fix, cJSON **refusal) {
    cJSON *answer = cJSON_CreateObject();
    cJSON *missing = runtime_refusal(message, fix);
    *refusal = NULL;
    if (answer == NULL || missing == NULL || !cJSON_AddItemToObject(answer, "missing", missing)) {
        cJSON_Delete(missing);
        cJSON_Delete(answer);
        return 0;
    }
    int is_answered = answer_install(program, answer, refusal);
    cJSON_Delete(answer);
    return is_answered;
}
