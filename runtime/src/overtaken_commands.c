#include "overtaken_commands.h"

#include "allocation.h"
#include "commands.h"
#include "json_members.h"
#include "text_builder.h"
#include "host_path.h"

/** Adds name to refused, saying that `file` answers it first; 0 when memory runs out. */
static int say_who_answers(cJSON *refused, const char *name, const char *file) {
    const char *parts[4] = {"the name ", name, " starts ", file};
    char *detail = spisor_joined_text(parts, 4);
    cJSON *entry = detail == NULL ? NULL : cJSON_CreateObject();
    int said = entry != NULL && cJSON_AddStringToObject(entry, "name", name) != NULL &&
               cJSON_AddStringToObject(entry, "detail", detail) != NULL &&
               cJSON_AddStringToObject(entry, "fix", RUNTIME_TAKE_COMMAND_FIX) != NULL &&
               cJSON_AddItemToArray(refused, entry);
    spisor_memory_release(detail);
    if (!said) {
        cJSON_Delete(entry);
    }
    return said;
}

int runtime_leave_out_overtaken(const cJSON *environment, const char *state, cJSON *registered) {
    cJSON *commands = cJSON_GetObjectItemCaseSensitive(registered, "commands");
    char *shims = runtime_joined(state, "bin");
    int told = shims != NULL;
    cJSON *name = commands == NULL ? NULL : commands->child;
    while (told && name != NULL) {
        cJSON *next = name->next;
        cJSON *files = runtime_command_files_ahead(environment, shims, name->valuestring);
        told = files != NULL;
        if (told && files->child != NULL) {
            told = say_who_answers(cJSON_GetObjectItemCaseSensitive(registered, "refusedCommands"), name->valuestring,
                                   files->child->valuestring);
            cJSON_Delete(cJSON_DetachItemViaPointer(commands, name));
        }
        cJSON_Delete(files);
        name = next;
    }
    spisor_memory_release(shims);
    return told;
}
