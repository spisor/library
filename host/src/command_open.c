#include <stdlib.h>
#include <string.h>

#include "cli/output.h"
#include "cli/words.h"
#include "allocation.h"
#include "host_commands.h"
#include "host_context.h"
#include "host_output.h"
#include "interface_run.h"
#include "launch.h"
#include "loader_start.h"
#include "cli/terminal_question.h"

#define END_OF_WORDS "--"
#define ACTION_WORD "action"
#define LOADER_USAGE "this command takes providers, accounts, models, settings, or action with a plugin and its action"

static const char *const SCREENS[] = {"providers", "accounts", "models", "settings"};

/** 1 when a person can be shown an interface here: both streams a terminal, and one that can place text. */
static int can_show_interface(void) {
    const char *terminal = getenv("TERM");
    return cli_terminal_attached() && (terminal == NULL || strcmp(terminal, "dumb") != 0);
}

static const char *screen_named(const char *word) {
    for (size_t index = 0; index < sizeof SCREENS / sizeof SCREENS[0]; index++) {
        if (strcmp(SCREENS[index], word) == 0) {
            return SCREENS[index];
        }
    }
    return NULL;
}

/** Runs `action <loader_id> <words...>`, the words after the loader's own `action`. */
static int run_loader_action(const char *loader_id, int count, char **words) {
    char **arguments = spisor_memory_allocate(((size_t)count + 1) * sizeof *arguments);
    if (arguments == NULL) {
        return cli_refuse(NULL);
    }
    arguments[0] = (char *)loader_id;
    memcpy(arguments + 1, words, (size_t)count * sizeof *words);
    int code = host_command_action(count + 1, arguments);
    spisor_memory_release(arguments);
    return code;
}

/** @implNote Not cli_misuse, whose usage is spisor-host's, when the user typed a command of the loader's. */
static int refuse_words(const char *message) {
    cli_write(1, message);
    cli_write(1, "\n");
    return CLI_EXIT_MISUSED;
}

/** What follows the loader's own word: nothing or a screen for the interface, or an action to run. */
static int run_loader_words(const host_context *context, const char *loader_id, int count, char **words) {
    if (count > 0 && strcmp(words[0], ACTION_WORD) == 0) {
        return run_loader_action(loader_id, count - 1, words + 1);
    }
    const char *screen = count == 1 ? screen_named(words[0]) : NULL;
    if (count > 0 && screen == NULL) {
        return refuse_words(LOADER_USAGE);
    }
    if (!can_show_interface()) {
        return refuse_words("the interface needs a terminal to be shown in");
    }
    return host_run_interface(context, loader_id, screen, 0);
}

static int is_among(const cJSON *words, const char *word) {
    const cJSON *entry;
    cJSON_ArrayForEach(entry, words) {
        if (cJSON_IsString(entry) && strcmp(entry->valuestring, word) == 0) {
            return 1;
        }
    }
    return 0;
}

/**
 * Whether word is one the loader declared as its own.
 *
 * @implNote A loader that cannot be read owns no word, so the launch that follows says what is wrong with it.
 */
static int is_loader_word(const host_context *context, const char *loader_id, const char *word) {
    cJSON *refusal = NULL;
    cJSON *standard = host_registered_standard(context, loader_id, &refusal);
    int owned = is_among(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(standard, "pathCommands"),
                                                          "words"),
                         word);
    cJSON_Delete(standard);
    cJSON_Delete(refusal);
    return owned;
}

/**
 * @implNote Without a terminal a bare command is the application's, as an argument is: a script or a pipe would wait
 * forever at an interface nobody sees, and `echo question | cc` is a use the application has of its own.
 */
static int open_command(const host_context *context, const char *loader_id, int count, char **words) {
    if (count == 0) {
        return can_show_interface() ? host_run_interface(context, loader_id, NULL, 1)
                                    : host_launch(context, loader_id, 0, NULL);
    }
    if (strcmp(words[0], END_OF_WORDS) == 0) {
        return host_launch(context, loader_id, count - 1, words + 1);
    }
    if (words[0][0] != '-' && is_loader_word(context, loader_id, words[0])) {
        return run_loader_words(context, loader_id, count - 1, words + 1);
    }
    return host_launch(context, loader_id, count, words);
}

int host_command_open(int count, char **arguments) {
    if (count < 1 || arguments[0][0] == 0) {
        return cli_misuse("open needs the loader id");
    }
    host_context context;
    cJSON *refusal = NULL;
    int code = host_open_context(&context, &refusal) ? open_command(&context, arguments[0], count - 1, arguments + 1)
                                                    : cli_refuse_printably(refusal);
    host_close_context(&context);
    return code;
}
