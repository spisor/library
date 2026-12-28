#ifndef RUNTIME_COMMANDS_H
#define RUNTIME_COMMANDS_H

#include "cJSON.h"
#include "hosts_lock.h"
#include "spisor/status.h"

/**
 * The first file on the PATH environment carries that name starts, freed, the shim directory left out: on Windows
 * <directory>/<name><extension> for an extension of PATHEXT (.COM;.EXE;.BAT;.CMD when it is absent) or .PS1, which
 * PowerShell runs first, or <directory>/<name> when name already ends in one; on POSIX <directory>/<name> when it
 * is an executable file. Variable names are matched ignoring case on Windows, as the OS does.
 * Entries that are empty or not absolute are skipped, so nothing depends on the current directory.
 * NULL when there is none, with *out_of_memory set to 1 when memory ran out looking.
 */
char *runtime_command_holder_on_path(const cJSON *environment, const char *shims, const char *name,
                                     int *out_of_memory);

/** What a name that a program on the PATH holds is refused with. */
#define RUNTIME_TAKE_COMMAND_FIX \
    "install again with --take-command naming it to take it over, or leave it as it is"

/**
 * The files that start name before the shim directory's own does on the PATH environment carries, or would once it stands
 * on it: what taking name over moves aside, an array of paths. Empty on POSIX, where the shims come first; on Windows
 * each form of a program beside the one cmd runs too. NULL when memory runs out.
 */
cJSON *runtime_command_files_ahead(const cJSON *environment, const char *shims, const char *name);

/** Which of the commands service's operations runtime_commands_serve serves. */
typedef enum runtime_command_operation {
    RUNTIME_COMMAND_REQUEST,
    RUNTIME_COMMAND_RENAME,
    RUNTIME_COMMAND_DELETE,
    RUNTIME_COMMAND_ADD
} runtime_command_operation;

/** The bytes a command name answered by runtime_commands_serve takes at most, its NUL included. */
#define RUNTIME_COMMAND_NAME_SIZE 80

/**
 * One commands call for host under the absolute state, with what its operation reads: environment, an object of
 * variable names to values, home, name, target and arguments, an array of texts, for request and add; environment,
 * from and to for rename; name for delete; take_over whether the user approved a request taking its name over. What an
 * operation does not read is NULL or 0.
 */
typedef struct runtime_command_request {
    const char *state;
    const char *host;
    const cJSON *environment;
    const char *home;
    const char *name;
    const char *target;
    const cJSON *arguments;
    const char *from;
    const char *to;
    int take_over;
    /** On Windows the launcher the shim is a copy of, NULL for the one beside runtime. */
    const char *launcher;
    /** What has to hold once the lock is taken, or NULL. */
    const runtime_lock_condition *condition;
} runtime_command_request;

/**
 * Serves one commands operation for request. OK with `name` the name the command has, empty when there is none (a
 * delete, or a request finding its entry deleted): the caller's buffer, so nothing is allocated once the operation has
 * written; MALFORMED or REFUSED with the refusal filled; OUT_OF_MEMORY. runtime/commands.h says what each operation
 * does.
 *
 * @implNote The whole call holds runtime_hosts_lock once, and the changes it records are applied
 * with runtime_changes_apply_held, so a request racing a rename from elsewhere can lose neither the
 * entry nor its shim.
 */
spisor_status runtime_commands_serve(runtime_command_operation operation, const runtime_command_request *request,
                                     char name[RUNTIME_COMMAND_NAME_SIZE], spisor_refusal *refusal);


#endif
