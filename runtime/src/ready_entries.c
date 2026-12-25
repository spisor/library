#include "ready_entries.h"

#include <string.h>

#include "action_declaration.h"
#include "allocation.h"
#include "cache_refusal.h"
#include "json_members.h"
#include "json_service.h"
#include "node_json_file.h"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

/** Why the entry cannot be picked for the action, a static text; NULL when it can. */
static const char *entry_problem(const cJSON *action, const cJSON *entry) {
    const cJSON *given = member(entry, "input");
    const cJSON *record = member(entry, "record");
    const cJSON *input;
    if (!runtime_json_is_nonempty_text(member(entry, "id")) || !runtime_json_is_nonempty_text(member(entry, "label"))) {
        return "has an entry without an id or a label";
    }
    if ((given != NULL && !cJSON_IsObject(given)) || (record != NULL && !cJSON_IsObject(record))) {
        return "has an entry whose input or record is no record";
    }
    cJSON_ArrayForEach(input, given) {
        if (!runtime_is_shown_input(action, input->string)) {
            return "has an entry that gives an input the action does not take, or a secret one";
        }
    }
    return NULL;
}

static const char *entries_problem(const cJSON *action, const cJSON *entries) {
    const cJSON *entry;
    const char *problem = cJSON_IsArray(entries) ? NULL : "has no list called ready";
    cJSON_ArrayForEach(entry, entries) {
        problem = problem != NULL ? problem : entry_problem(action, entry);
    }
    return problem;
}

static int say_problem(cJSON *ready, const char *path, const char *problem) {
    const char *parts[4] = {"the file ", path, " ", problem};
    char *said = runtime_cache_text(parts, 4);
    int told = said != NULL && cJSON_AddStringToObject(ready, "problem", said) != NULL;
    spisor_memory_release(said);
    return told;
}

/** The path of name beside the manifest; NULL when memory runs out. */
static char *beside(const char *manifest, const char *name) {
    const char *end = manifest;
    for (const char *at = manifest; *at != '\0'; at++) {
        end = *at == '/' || *at == '\\' ? at + 1 : end;
    }
    size_t length = (size_t)(end - manifest);
    char *path = spisor_memory_allocate(length + strlen(name) + 1);
    if (path != NULL) {
        memcpy(path, manifest, length);
        memcpy(path + length, name, strlen(name) + 1);
    }
    return path;
}

static int read_entries(const cJSON *action, cJSON *ready, const char *manifest) {
    int out_of_memory = 0;
    char *path = beside(manifest, runtime_json_text(ready, "file"));
    cJSON *file = path == NULL ? NULL : runtime_read_node_json(path, &out_of_memory);
    const char *problem = file == NULL ? "cannot be read" : entries_problem(action, member(file, "ready"));
    int read = 0;
    if (path != NULL && !out_of_memory && problem != NULL) {
        read = say_problem(ready, path, problem);
    } else if (file != NULL) {
        cJSON *entries = cJSON_DetachItemFromObjectCaseSensitive(file, "ready");
        read = runtime_add_owned(ready, "entries", entries);
    }
    cJSON_Delete(file);
    spisor_memory_release(path);
    return read;
}

int runtime_read_ready_entries(cJSON *description, const char *manifest) {
    const cJSON *action;
    cJSON_ArrayForEach(action, member(description, "actions")) {
        cJSON *ready = cJSON_GetObjectItemCaseSensitive(action, "ready");
        cJSON_DeleteItemFromObjectCaseSensitive(ready, "entries");
        cJSON_DeleteItemFromObjectCaseSensitive(ready, "problem");
        if (ready != NULL && runtime_ready_problem(action, ready) == NULL &&
            !read_entries(action, ready, manifest)) {
            return 0;
        }
    }
    return 1;
}

const char *runtime_ready_fault(const cJSON *description) {
    const cJSON *action;
    cJSON_ArrayForEach(action, member(description, "actions")) {
        const char *problem = runtime_json_text(member(action, "ready"), "problem");
        if (problem != NULL) {
            return problem;
        }
    }
    return NULL;
}

/** The value input gives the one that picks an entry of the action; NULL when the action has none or it is left out. */
static const cJSON *pick_of(const cJSON *ready, const cJSON *input) {
    const char *name = runtime_json_text(ready, "input");
    const cJSON *pick = name == NULL ? NULL : member(input, name);
    return runtime_json_is_nonempty_text(pick) ? pick : NULL;
}

static const cJSON *ready_of(const cJSON *description, const char *action) {
    return member(member(member(description, "actions"), action), "ready");
}

const cJSON *runtime_picked_entry(const cJSON *description, const char *action, const cJSON *input) {
    const cJSON *ready = ready_of(description, action);
    const cJSON *pick = pick_of(ready, input);
    const cJSON *entries = pick == NULL ? NULL : member(ready, "entries");
    const cJSON *entry;
    cJSON_ArrayForEach(entry, entries) {
        if (strcmp(member(entry, "id")->valuestring, pick->valuestring) == 0) {
            return entry;
        }
    }
    return NULL;
}

static cJSON *unknown_refusal(const cJSON *ready, const char *pick) {
    const char *problem = runtime_json_text(ready, "problem");
    if (problem != NULL) {
        return runtime_cache_refusal(&problem, 1, "repair the file in the plugin, or reinstall the plugin");
    }
    const char *parts[4] = {"there is no ", runtime_json_text(ready, "input"), " called ", pick};
    return runtime_cache_refusal(parts, 4, "pick one of those the plugin lists, or leave it out and give the inputs yourself");
}

int runtime_fill_from_entry(const cJSON *description, const char *action, cJSON *input, cJSON **refusal) {
    const cJSON *ready = ready_of(description, action);
    const cJSON *pick = pick_of(ready, input);
    const cJSON *entry = runtime_picked_entry(description, action, input);
    const cJSON *given;
    if (pick != NULL && entry == NULL) {
        *refusal = unknown_refusal(ready, pick->valuestring);
        return 0;
    }
    cJSON_ArrayForEach(given, member(entry, "input")) {
        if (member(input, given->string) == NULL && !runtime_add_owned(input, given->string, cJSON_Duplicate(given, 1))) {
            return 0;
        }
    }
    return 1;
}

static int add_listed(cJSON *list, const char *action, const cJSON *entry) {
    cJSON *listed = cJSON_CreateObject();
    const cJSON *said = member(entry, "said");
    int whole = listed != NULL && cJSON_AddStringToObject(listed, "action", action) != NULL &&
                cJSON_AddStringToObject(listed, "id", member(entry, "id")->valuestring) != NULL &&
                cJSON_AddStringToObject(listed, "label", member(entry, "label")->valuestring) != NULL &&
                (!cJSON_IsString(said) || cJSON_AddStringToObject(listed, "said", said->valuestring) != NULL) &&
                cJSON_AddItemToArray(list, listed);
    if (!whole) {
        cJSON_Delete(listed);
    }
    return whole;
}

cJSON *runtime_ready_list(const cJSON *description) {
    cJSON *list = cJSON_CreateArray();
    const cJSON *action;
    const cJSON *entry;
    cJSON_ArrayForEach(action, member(description, "actions")) {
        cJSON_ArrayForEach(entry, member(member(action, "ready"), "entries")) {
            if (list != NULL && !add_listed(list, action->string, entry)) {
                cJSON_Delete(list);
                return NULL;
            }
        }
    }
    return list;
}
