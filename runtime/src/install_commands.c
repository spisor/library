#include <string.h>

#include "allocation.h"
#include "refusal_json.h"
#include "hosts_layers.h"
#include "install_report.h"
#include "install_run.h"
#include "install_support.h"
#include "json_members.h"

/** What the catalog's loaders ask for: their command `names`, and whether `is_whole`, so none of them was unreadable. */
typedef struct known_commands {
    cJSON *names;
    int is_whole;
} known_commands;

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int add_names(known_commands *known, const cJSON *standard) {
    const cJSON *name;
    cJSON_ArrayForEach(name, member(member(standard, "pathCommands"), "requested")) {
        if (cJSON_IsString(name) && !runtime_install_holds(known->names, name->valuestring) &&
            !runtime_install_add_text(known->names, name->valuestring)) {
            return 0;
        }
    }
    return 1;
}

/**
 * Adds the commands of the loader id, whose bundle is fetched into the cache for it; 0 when memory runs out.
 *
 * @implNote Only a loader's own standard says which commands it asks for, and the catalog does not carry that. What
 * is fetched is what the install stores next, so what became of it goes on a report of its own, which nobody reads.
 */
static int add_commands_of(const runtime_install_run *run, const char *id, known_commands *known) {
    int out_of_memory = 0;
    cJSON *report = runtime_install_new_report();
    cJSON *target = report == NULL ? NULL : runtime_install_target(id);
    const char *version = target == NULL ? NULL
                                         : runtime_install_item(run->catalog, target, "host", run->cache, run->platform,
                                                                run->stop, report, &out_of_memory);
    cJSON *standard = version == NULL ? NULL : runtime_loader_standard(run->cache, id, version, &out_of_memory);
    known->is_whole = known->is_whole && standard != NULL;
    int added = target != NULL && !out_of_memory && add_names(known, standard);
    cJSON_Delete(standard);
    cJSON_Delete(target);
    cJSON_Delete(report);
    return added;
}

static int read_commands(const runtime_install_run *run, known_commands *known) {
    const cJSON *item;
    cJSON_ArrayForEach(item, member(run->catalog, "items")) {
        const char *kind = runtime_json_text(item, "kind");
        int is_loader = kind != NULL && strcmp(kind, "host") == 0 && member(item, "application") != NULL;
        if (is_loader && !add_commands_of(run, item->string, known)) {
            return 0;
        }
    }
    return 1;
}

/** The names joined by commas, freed; NULL when memory runs out. */
static char *joined(const cJSON *names) {
    const char *nothing[1] = {names->child == NULL ? "(none)" : ""};
    char *text = spisor_joined_text(nothing, 1);
    const cJSON *name;
    cJSON_ArrayForEach(name, names) {
        const char *parts[3] = {text, name == names->child ? "" : ", ", name->valuestring};
        char *longer = text == NULL ? NULL : spisor_joined_text(parts, 3);
        spisor_memory_release(text);
        text = longer;
    }
    return text;
}

static cJSON *unknown_refusal(const char *name, const cJSON *names) {
    char *listed = joined(names);
    const char *parts[4] = {"the choices take over the command ", name, ", which no loader asks for; the commands are ",
                            listed};
    cJSON *refusal = listed == NULL ? NULL : spisor_refusal_json(parts, 4, "name one of the loaders' commands");
    spisor_memory_release(listed);
    return refusal;
}

int runtime_install_knows_commands(const runtime_install_run *run, cJSON **refusal) {
    known_commands known = {NULL, 1};
    const cJSON *approved;
    if (cJSON_GetArraySize(run->approved_commands) == 0) {
        return 1;
    }
    known.names = cJSON_CreateArray();
    int knows = known.names != NULL && read_commands(run, &known);
    cJSON_ArrayForEach(approved, run->approved_commands) {
        if (knows && known.is_whole && !runtime_install_holds(known.names, approved->valuestring)) {
            *refusal = unknown_refusal(approved->valuestring, known.names);
            knows = 0;
        }
    }
    cJSON_Delete(known.names);
    return knows;
}
