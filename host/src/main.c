#include "cli/output.h"
#include "cli/words.h"
#include "allocation.h"
#include "host_commands.h"
#include "host_output.h"
#include "cli/own_executable.h"
#include "spisor/json_allocation.h"

#if defined(_WIN32)
#include "cli/arguments.h"
#include "cli/child.h"
#endif

static const cli_word CATALOG[] = {
    {"build",
     "[--plugin <directory>]... [--host <directory>[@<platform>]]... [--library <id>=<directory>@<platform>]... "
     "--out <directory>",
     "builds a catalog of plugins, hosts and libraries in a folder", host_command_catalog_build, NULL, 0},
};

static const cli_word MARKETPLACE[] = {
    {"build", "--list <path> --out <path> [--token-env <variable> --token-host <host>]",
     "builds the copy of a list of plugins that others publish", host_command_marketplace_build, NULL, 0},
};

static const cli_word WORDS[] = {
    {"install",
     "--catalog <path or url> [--plugin <id>]... [--host <id>]... [--application <id>=<method|skip>]... "
     "[--take-command <name>]...\n"
     "--name <[marketplace/]name> --application <id> [--accept <id>] [--accept-rewrite <commit>] "
     "[--accept-number <account>=<number>,...] [--accept-at <place>,...]",
     "installs what a catalog lists, or one plugin by its name", host_command_install, NULL, 0},
    {"status", "[--json]", "says which hosts there are, what is installed and what is damaged",
     host_command_status, NULL, 0},
    {"update", NULL, "moves everything to the newest set the catalog lists", host_command_update, NULL, 0},
    {"remove", "<host-id>", "takes a host out and undoes its changes", host_command_remove, NULL, 0},
    {"open", "<loader-id> [-- arguments for the application | words]...",
     "shows the interface of a loader, or starts its application", host_command_open, NULL, 0},
    {"launch", "<loader-id> [arguments for the application]...", "starts the application of a loader",
     host_command_launch, NULL, 0},
    {"session", "<loader-id> --for <process id>", "holds the session of a loader for a program that runs already",
     host_command_session, NULL, 0},
    {"action", "<host-id> <plugin> <action> [--input <name>=<value>]... [--allow <address>]",
     "runs an action of a plugin; a secret is asked for, or read from standard input, and never given as --input",
     host_command_action, NULL, 0},
    {"background", "<host-id>", "runs a background host by hand", host_command_background, NULL, 0},
    {"ui", "[<loader-id>]", "shows the interface in this terminal", host_command_ui, NULL, 0},
    {"hook", "<loader-id> <event> [<member>]", "answers a hook of an application", host_command_hook, NULL, 0},
    {"catalog", NULL, "what is done with a catalog", NULL, CATALOG, sizeof CATALOG / sizeof *CATALOG},
    {"marketplace", NULL, "what is done with a list of plugins", NULL, MARKETPLACE,
     sizeof MARKETPLACE / sizeof *MARKETPLACE},
};

int host_run_command_line(int count, char **arguments) {
    return cli_run_words(WORDS, sizeof WORDS / sizeof *WORDS, count, arguments);
}

#if defined(_WIN32)

int wmain(int count, wchar_t **wide) {
    cli_take_errors_silently();
    spisor_json_use_library_allocator();
    host_name_program_by(cli_own_executable);
    char **arguments = cli_utf8_arguments(count, wide);
    if (arguments == NULL) {
        return cli_misuse("an argument is not valid text");
    }
    int code = host_run_command_line(count - 1, arguments + 1);
    cli_free_arguments(arguments, count);
    return code;
}

#else

int main(int count, char **arguments) {
    spisor_json_use_library_allocator();
    host_name_program_by(cli_own_executable);
    return host_run_command_line(count - 1, arguments + 1);
}

#endif
