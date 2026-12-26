#include <string.h>

#include "cli/output.h"
#include "cli/words.h"
#include "command_caller.h"
#include "refusal_json.h"
#include "host_commands.h"
#include "host_context.h"
#include "host_output.h"
#include "launch_note.h"
#include "loader_start.h"
#include "spisor/allocation.h"

#define SESSION_START "session-start"
#define TOLD_AT_LAUNCH "told-at-launch"

static int answer(const char *loader_id, const char *event, cJSON **refusal) {
    if (strcmp(event, SESSION_START) != 0) {
        cJSON *quoted = cJSON_CreateString(event);
        char *printed = quoted == NULL ? NULL : cJSON_PrintUnformatted(quoted);
        const char *parts[3] = {"the hook event ", printed == NULL ? event : printed, " is not one this host answers"};
        *refusal = spisor_refusal_json(parts, 3, "run the hook with one of: " SESSION_START ", " TOLD_AT_LAUNCH);
        cJSON_free(printed);
        cJSON_Delete(quoted);
        return 0;
    }
    host_context context;
    loader_start loader;
    memset(&loader, 0, sizeof loader);
    int answered = host_open_context(&context, refusal) && host_start_loader(&context, &host_command_caller, loader_id, &loader, refusal);
    host_finish_loader(&loader);
    host_close_context(&context);
    return answered;
}

/** Prints {<member_name>: what the launch of loader_id told} when it told anything. */
static int print_told(const char *loader_id, const char *member_name, cJSON **refusal) {
    host_context context;
    int opened = host_open_context(&context, refusal);
    char *told = opened ? host_told_at_launch(context.environment, loader_id) : NULL;
    cJSON *output = told == NULL ? NULL : cJSON_CreateObject();
    if (output != NULL && cJSON_AddStringToObject(output, member_name, told) != NULL) {
        host_print_json(output);
    }
    cJSON_Delete(output);
    spisor_memory_release(told);
    host_close_context(&context);
    return opened;
}

/**
 * Answers one event of the application's own plugin mechanism for loader_id: starts the loader as every
 * start does, registering it and requesting its commands again and recording the version it runs, and
 * starts no process at all.
 *
 * `told-at-launch <member>` prints what the launch told the user before the application drew over it, as a JSON object
 * holding it under that member, which the application shows its user; nothing when it told nothing.
 *
 * @implNote Silent on success and exiting 0 whatever happens, because the application runs this as it
 * starts: an application reads a start hook's stdout as context, and a spisor problem must never stop
 * the application starting. A refusal is written to stderr with its fix.
 */
int host_command_hook(int count, char **arguments) {
    int is_told = count > 1 && strcmp(arguments[1], TOLD_AT_LAUNCH) == 0;
    if (count != (is_told ? 3 : 2)) {
        return cli_misuse("hook needs exactly a loader id and an event, and " TOLD_AT_LAUNCH " a member name");
    }
    cJSON *refusal = NULL;
    if (!(is_told ? print_told(arguments[0], arguments[2], &refusal) : answer(arguments[0], arguments[1], &refusal))) {
        cli_print_refusal(refusal);
        cJSON_Delete(refusal);
    }
    return CLI_EXIT_DONE;
}
