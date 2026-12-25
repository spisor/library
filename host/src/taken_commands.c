#include "taken_commands.h"

#include <ctype.h>
#include <string.h>

#include "cli/output.h"
#include "allocation.h"
#include "refusal_json.h"
#include "commands.h"
#include "host_output.h"
#include "host_path.h"
#include "paths.h"

/** What stands on the user's PATH under a name: the program it starts now, and what taking it over moves aside. */
typedef struct taken_name {
    char *holder;
    cJSON *files;
} taken_name;

static void release_taken(taken_name *taken) {
    spisor_memory_release(taken->holder);
    cJSON_Delete(taken->files);
}

/** What holds name, its holder NULL when no program does or memory runs out. */
static taken_name look_up(const host_context *context, const char *name) {
    taken_name taken = {NULL, NULL};
    int out_of_memory = 0;
    char *shims = runtime_joined(context->state, "bin");
    if (shims != NULL) {
        taken.holder = runtime_command_holder_on_path(context->environment, shims, name, &out_of_memory);
        taken.files = runtime_command_files_ahead(context->environment, shims, name);
    }
    spisor_memory_release(shims);
    if (taken.files == NULL) {
        spisor_memory_release(taken.holder);
        taken.holder = NULL;
    }
    return taken;
}

static int is_yes(const char *answer) {
    char first = (char)tolower((unsigned char)answer[0]);
    return first == 'y' && (answer[1] == 0 || strcmp(answer + 1, "es") == 0 || strcmp(answer + 1, "ES") == 0);
}

/** The lines naming each file taking the name over moves, or what becomes of the program where none is moved. */
static char *what_it_moves(const cJSON *files) {
    const char *begin[1] = {files->child == NULL ? "What it starts now is kept"
                                                 : "These files are renamed for that:"};
    char *text = spisor_joined_text(begin, 1);
    const cJSON *file;
    cJSON_ArrayForEach(file, files) {
        const char *parts[3] = {text, "\n  ", file->valuestring};
        char *longer = text == NULL ? NULL : spisor_joined_text(parts, 3);
        spisor_memory_release(text);
        text = longer;
    }
    return text;
}

/** Whether the user has loader take name from what holds it; *can_ask is cleared when nobody could be asked. */
static int is_approved(const char *loader, const char *name, const taken_name *taken, host_question ask, void *asked,
                       int *can_ask) {
    char *moves = what_it_moves(taken->files);
    const char *parts[10] = {"The command ", name, " already starts ", taken->holder, ".\nLet ", loader,
                             " have it instead? ", moves,
                             taken->files->child == NULL ? " and comes back" : "\nThey get their names back",
                             " when that is removed. [y/N] "};
    char *question = moves == NULL ? NULL : spisor_joined_text(parts, 10);
    char *answer = question == NULL ? NULL : ask(question, asked);
    int approved = answer != NULL && is_yes(answer);
    *can_ask = answer != NULL;
    spisor_memory_release(answer);
    spisor_memory_release(question);
    spisor_memory_release(moves);
    return approved;
}

static int add_name(cJSON *names, const char *name) {
    cJSON *copy = cJSON_CreateString(name);
    if (copy == NULL || !cJSON_AddItemToArray(names, copy)) {
        cJSON_Delete(copy);
        return 0;
    }
    return 1;
}

/** Asks for each name of the loader's row held by a program; 0 when memory runs out. */
static int approve_of(const host_context *context, const cJSON *row, host_question ask, void *asked, int *can_ask,
                      cJSON *approved) {
    const cJSON *refused;
    cJSON_ArrayForEach(refused, cJSON_GetObjectItemCaseSensitive(row, "refusedCommands")) {
        const char *name = host_text(refused, "name");
        taken_name taken = !*can_ask || name == NULL ? (taken_name){NULL, NULL} : look_up(context, name);
        int is_taken = taken.holder != NULL && is_approved(host_text(row, "id"), name, &taken, ask, asked, can_ask);
        release_taken(&taken);
        if (is_taken && !add_name(approved, name)) {
            return 0;
        }
    }
    return 1;
}

cJSON *host_approve_taken_commands(const host_context *context, const cJSON *loaders, host_question ask, void *asked) {
    cJSON *approved = cJSON_CreateArray();
    int can_ask = 1;
    const cJSON *row;
    cJSON_ArrayForEach(row, loaders) {
        if (approved == NULL || !approve_of(context, row, ask, asked, &can_ask, approved)) {
            cJSON_Delete(approved);
            return NULL;
        }
    }
    return approved;
}

static int is_among(const cJSON *names, const char *name) {
    const cJSON *each;
    cJSON_ArrayForEach(each, names) {
        if (name != NULL && strcmp(each->valuestring, name) == 0) {
            return 1;
        }
    }
    return 0;
}

int host_report_names_left_out(const cJSON *loaders, const cJSON *asked) {
    int code = CLI_EXIT_DONE;
    const cJSON *row;
    cJSON_ArrayForEach(row, loaders) {
        const cJSON *refused;
        cJSON_ArrayForEach(refused, cJSON_GetObjectItemCaseSensitive(row, "refusedCommands")) {
            const char *name = host_text(refused, "name");
            const char *message = host_text(refused, "message");
            const char *parts[6] = {name, " does not start ", host_text(row, "id"), ": ", message, "\nfix: "};
            char *said = name == NULL || message == NULL ? NULL : spisor_joined_text(parts, 6);
            cli_write(1, said == NULL ? "" : said);
            char *fix = said == NULL ? NULL : host_shown_fix(host_text(refused, "fix"));
            cli_write(1, fix == NULL ? "" : fix);
            spisor_memory_release(fix);
            cli_write(1, said == NULL ? "" : "\n");
            spisor_memory_release(said);
            code = is_among(asked, name) ? CLI_EXIT_REFUSED : code;
        }
    }
    return code;
}
