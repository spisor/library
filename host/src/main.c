#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "allocation.h"
#include "cache_refusal.h"
#include "host_commands.h"
#include "host_output.h"
#include "own_executable.h"
#include "spisor/json_allocation.h"

#if defined(_WIN32)
#include "host_arguments.h"
#include "host_child.h"
#endif

typedef int (*host_command)(int count, char **arguments);

typedef struct named_command {
    const char *name;
    host_command run;
} named_command;

static const named_command COMMANDS[] = {
    {"install", host_command_install}, {"status", host_command_status},  {"update", host_command_update},
    {"remove", host_command_remove},   {"launch", host_command_launch},  {"open", host_command_open},
    {"session", host_command_session}, {"hook", host_command_hook},
    {"background", host_command_background}, {"action", host_command_action}, {"ui", host_command_ui},
};

/** Names the first word alone, since what follows a misspelt command may be a secret. */
static int unknown_command(int count, char **arguments) {
    const char *parts[2] = {"unknown command: ", count == 0 ? "(none)" : arguments[0]};
    char *message = runtime_cache_text(parts, 2);
    int code = host_misuse(message == NULL ? "unknown command" : message);
    spisor_memory_release(message);
    return code;
}

int host_run_command_line(int count, char **arguments) {
    int taken = host_take_refused_exit(count, arguments);
    if (taken < 0) {
        return host_misuse("--refused-exit takes a code from 1 to 255");
    }
    count -= taken;
    arguments += taken;
    if (count >= 2 && strcmp(arguments[0], "catalog") == 0 && strcmp(arguments[1], "build") == 0) {
        return host_command_catalog_build(count - 2, arguments + 2);
    }
    if (count >= 2 && strcmp(arguments[0], "marketplace") == 0 && strcmp(arguments[1], "build") == 0) {
        return host_command_marketplace_build(count - 2, arguments + 2);
    }
    for (size_t index = 0; count >= 1 && index < sizeof COMMANDS / sizeof COMMANDS[0]; index++) {
        if (strcmp(arguments[0], COMMANDS[index].name) == 0) {
            return COMMANDS[index].run(count - 1, arguments + 1);
        }
    }
    return unknown_command(count, arguments);
}

#if defined(_WIN32)

int wmain(int count, wchar_t **wide) {
    host_take_errors_silently();
    spisor_json_use_library_allocator();
    host_name_program_by(host_own_executable);
    char **arguments = host_utf8_arguments(count, wide);
    if (arguments == NULL) {
        return host_misuse("an argument is not valid text");
    }
    int code = host_run_command_line(count - 1, arguments + 1);
    host_free_arguments(arguments, count);
    return code;
}

#else

int main(int count, char **arguments) {
    spisor_json_use_library_allocator();
    host_name_program_by(host_own_executable);
    return host_run_command_line(count - 1, arguments + 1);
}

#endif
