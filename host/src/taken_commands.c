#include "taken_commands.h"

#include <ctype.h>
#include <string.h>

#include "allocation.h"
#include "cache_refusal.h"
#include "commands.h"
#include "host_output.h"
#include "host_path.h"
#include "paths.h"

/** The program on the user's PATH that holds name, freed; NULL when none does. */
static char *program_holding(const host_context *context, const char *name) {
    int out_of_memory = 0;
    char *shims = runtime_joined(context->state, "bin");
    char *holder = shims == NULL ? NULL
                                 : runtime_command_holder_on_path(context->environment, shims, name, &out_of_memory);
    spisor_memory_release(shims);
    return holder;
}

static int is_yes(const char *answer) {
    char first = (char)tolower((unsigned char)answer[0]);
    return first == 'y' && (answer[1] == 0 || strcmp(answer + 1, "es") == 0 || strcmp(answer + 1, "ES") == 0);
}

/** Whether the user has loader take name from holder; *can_ask is cleared when nobody could be asked. */
static int is_approved(const char *loader, const char *name, const char *holder, host_question ask, void *asked,
                       int *can_ask) {
    const char *parts[7] = {"The command ", name, " already starts ", holder, ".\nLet ", loader,
                            " have it instead? What it starts now is kept and comes back when that is removed. [y/N] "};
    char *question = runtime_cache_text(parts, 7);
    char *answer = question == NULL ? NULL : ask(question, asked);
    int approved = answer != NULL && is_yes(answer);
    *can_ask = answer != NULL;
    spisor_memory_release(answer);
    spisor_memory_release(question);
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
        char *holder = !*can_ask || name == NULL ? NULL : program_holding(context, name);
        int is_taken = holder != NULL && is_approved(host_text(row, "id"), name, holder, ask, asked, can_ask);
        spisor_memory_release(holder);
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
