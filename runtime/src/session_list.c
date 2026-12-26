#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "session_list.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "allocation.h"
#include "cache_locate.h"
#include "refusal_json.h"
#include "directory_listing.h"
#include "directory_tree.h"
#include "host_path.h"
#include "host_references.h"
#include "hosts_layers.h"
#include "json_members.h"
#include "json_service.h"
#include "kept_format.h"
#include "record_head.h"
#include "node_json_file.h"
#include "pause.h"
#include "plugin_choices.h"
#include "process_alive.h"
#include "session_endpoint.h"
#include "spisor/file.h"
#include "thread.h"

#define LIST_EXTENSION ".plugins"
#define FOLDER_FIX "remove the folder that stands there, then try again"
#define LIST_FIX "close the program that has it open, or check that SPISOR_STATE names a writable folder, then try again"
#define WRITING_MILLISECONDS 500
#define TRY_AGAIN_MILLISECONDS 50

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int lists(const cJSON *texts, const char *text) {
    const cJSON *each;
    cJSON_ArrayForEach(each, texts) {
        if (cJSON_IsString(each) && strcmp(each->valuestring, text) == 0) {
            return 1;
        }
    }
    return 0;
}

int runtime_session_provides(const cJSON *entry, const char *service) {
    return lists(member(entry, "provides"), service);
}

static int add_text(cJSON *texts, const cJSON *each) {
    cJSON *copy = cJSON_IsString(each) ? cJSON_CreateString(each->valuestring) : NULL;
    return !cJSON_IsString(each) || (copy != NULL && cJSON_AddItemToArray(texts, copy));
}

static int add_texts(cJSON *texts, const cJSON *more) {
    const cJSON *each;
    cJSON_ArrayForEach(each, more) {
        if (!add_text(texts, each)) {
            return 0;
        }
    }
    return 1;
}

static int add_unread(cJSON *described, const char *id, const char *why) {
    return cJSON_AddStringToObject(cJSON_AddObjectToObject(described, id), "unread", why) != NULL;
}

/** Adds what the manifest of the plugin located says of it; 0 when memory runs out. */
static int add_described(cJSON *described, const cJSON *located) {
    int out_of_memory = 0;
    const char *id = runtime_json_text(located, "id");
    cJSON *manifest = runtime_read_node_json(runtime_json_text(located, "manifest"), &out_of_memory);
    const char *language = runtime_json_text(manifest, "language");
    if (language == NULL) {
        cJSON_Delete(manifest);
        return !out_of_memory && add_unread(described, id, "its plugin.json names no language");
    }
    cJSON *entry = cJSON_AddObjectToObject(described, id);
    cJSON *provided = cJSON_AddArrayToObject(entry, "provides");
    int added = provided != NULL && cJSON_AddStringToObject(entry, "language", language) != NULL &&
                add_texts(provided, member(member(manifest, "capabilities"), "provides")) &&
                add_texts(provided, member(member(manifest, "services"), "provides"));
    cJSON_Delete(manifest);
    return added;
}

/** Adds the chosen plugins of run that are not installed as it names them; 0 when memory runs out. */
static int add_gone(cJSON *described, const cJSON *run, const cJSON *chosen) {
    const cJSON *planned;
    cJSON_ArrayForEach(planned, run) {
        if (member(chosen, planned->string) != NULL && member(described, planned->string) == NULL &&
            !add_unread(described, planned->string, "it is not installed")) {
            return 0;
        }
    }
    return 1;
}

cJSON *runtime_session_describe(const char *cache, const cJSON *run, const cJSON *chosen) {
    cJSON *located = runtime_cache_locate_plugins(cache, run);
    cJSON *described = located == NULL ? NULL : cJSON_CreateObject();
    int built = described != NULL;
    const cJSON *each;
    cJSON_ArrayForEach(each, member(located, "located")) {
        built = built && add_described(described, each);
    }
    cJSON_ArrayForEach(each, member(located, "problems")) {
        const char *id = runtime_json_text(each, "id");
        built = built && (member(chosen, id) == NULL || add_unread(described, id, runtime_json_text(each, "detail")));
    }
    built = built && add_gone(described, run, chosen);
    cJSON_Delete(located);
    if (!built) {
        cJSON_Delete(described);
        return NULL;
    }
    return described;
}

static char *list_folder(const char *state) {
    return runtime_joined(state, "wire");
}

/** The list's path, freed; NULL when memory runs out or host_id names no plain file. */
static char *list_path(const char *state, const char *host_id) {
    const char *name[2] = {host_id, LIST_EXTENSION};
    char *folder = runtime_is_plain_host_id(host_id) ? list_folder(state) : NULL;
    char *file = folder == NULL ? NULL : spisor_joined_text(name, 2);
    char *path = file == NULL ? NULL : runtime_joined(folder, file);
    spisor_memory_release(file);
    spisor_memory_release(folder);
    return path;
}

static int is_session_list(const cJSON *list) {
    const cJSON *entry;
    int shaped = cJSON_GetArraySize(member(list, "planned")) > 0 && cJSON_IsObject(member(list, "planned")) &&
                 cJSON_IsObject(member(list, "missing"));
    cJSON_ArrayForEach(entry, member(list, "planned")) {
        shaped = shaped && (runtime_json_text(entry, "unread") != NULL ||
                            (runtime_json_text(entry, "language") != NULL && cJSON_IsArray(member(entry, "provides"))));
    }
    return shaped;
}

cJSON *runtime_session_list(const char *state, const char *host_id, int *out_of_memory) {
    char *path = list_path(state, host_id);
    *out_of_memory = path == NULL;
    cJSON *list = path == NULL ? NULL : runtime_read_node_json(path, out_of_memory);
    if (list != NULL && (!runtime_is_known_format(list) || !is_session_list(list))) {
        cJSON_Delete(list);
        list = NULL;
    }
    spisor_memory_release(path);
    return list;
}

/**
 * @implNote On Windows a file another program has open, a scanner for a moment too, cannot be replaced, and one try there
 * waits for that itself, so the time counts for all tries and not the tries.
 */
static spisor_status write_list(const char *path, const cJSON *list) {
    char *text = cJSON_PrintUnformatted(list);
    spisor_status status = text == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_REFUSED;
    double until = runtime_clock_milliseconds() + WRITING_MILLISECONDS;
    while (status == SPISOR_REFUSED) {
        status = spisor_replace_private_file(path, (const uint8_t *)text, strlen(text));
        if (runtime_clock_milliseconds() >= until) {
            break;
        }
        runtime_pause_milliseconds(status == SPISOR_REFUSED ? TRY_AGAIN_MILLISECONDS : 0);
    }
    cJSON_free(text);
    return status;
}

int runtime_write_session_list(const char *state, const char *host_id, const cJSON *list, cJSON **refusal) {
    *refusal = NULL;
    char *folder = list_folder(state);
    char *path = list_path(state, host_id);
    int made = folder != NULL && path != NULL && runtime_is_newer_session_running(state, host_id, refusal) == 0 &&
               runtime_make_users_folder(folder, refusal);
    spisor_status status = made ? write_list(path, list) : SPISOR_OUT_OF_MEMORY;
    if (status == SPISOR_REFUSED) {
        const char *parts[2] = {"what the session runs could not be written at ", path};
        *refusal = spisor_refusal_json(parts, 2, runtime_probe_entry(path) == RUNTIME_ENTRY_DIRECTORY ? FOLDER_FIX : LIST_FIX);
    }
    spisor_memory_release(path);
    spisor_memory_release(folder);
    return status == SPISOR_OK;
}

/** Whether name is that of a list kept for a process that does not run any more. */
static int is_ended_list(const char *name, const char *host_id) {
    size_t length = strlen(host_id);
    char pid[32];
    char started[32];
    char rest[16];
    return strncmp(name, host_id, length) == 0 &&
           sscanf(name + length, ".%31[0-9]-%31[0-9]%15s", pid, started, rest) == 3 && strcmp(rest, LIST_EXTENSION) == 0 &&
           !runtime_is_process(strtod(pid, NULL), strtod(started, NULL));
}

void runtime_forget_ended_lists(const char *state, const char *host_id) {
    spisor_directory_listing listing = {NULL, 0};
    char *folder = list_folder(state);
    if (folder != NULL && spisor_list_directory(folder, &listing) == SPISOR_OK) {
        for (size_t index = 0; index < listing.count; index++) {
            char *path = is_ended_list(listing.entries[index].name, host_id) ? runtime_joined(folder, listing.entries[index].name)
                                                                             : NULL;
            if (path != NULL) {
                spisor_remove_file_in_place(path);
            }
            spisor_memory_release(path);
        }
    }
    spisor_free_directory_listing(&listing);
    spisor_memory_release(folder);
}

cJSON *runtime_describe_installed(const char *cache, const cJSON *installed, const char *id, int *out_of_memory) {
    const cJSON *versions = member(installed, id);
    const cJSON *version = cJSON_GetArrayItem(versions, cJSON_GetArraySize(versions) - 1);
    cJSON *run = cJSON_CreateObject();
    int named = run != NULL && (version == NULL || cJSON_AddStringToObject(run, id, version->valuestring) != NULL);
    cJSON *described = named ? runtime_session_describe(cache, run, NULL) : NULL;
    cJSON *entry = cJSON_DetachItemFromObjectCaseSensitive(described, id);
    *out_of_memory = described == NULL;
    cJSON_Delete(described);
    cJSON_Delete(run);
    return entry;
}

cJSON *runtime_chosen_plugins(const cJSON *settings) {
    cJSON *candidates = runtime_plugin_candidates(settings, NULL);
    cJSON *chosen = candidates == NULL ? NULL : cJSON_CreateObject();
    const cJSON *candidate;
    cJSON_ArrayForEach(candidate, candidates) {
        if (chosen != NULL && cJSON_AddTrueToObject(chosen, runtime_json_text(candidate, "id")) == NULL) {
            cJSON_Delete(chosen);
            chosen = NULL;
        }
    }
    cJSON_Delete(candidates);
    return chosen;
}

/** The list of what chosen names, plugins, {id: version}, being those that are installed; NULL when memory runs out. */
static cJSON *list_of(const char *cache, const cJSON *chosen, const cJSON *plugins) {
    cJSON *list = cJSON_CreateObject();
    cJSON *planned = runtime_session_describe(cache, plugins, chosen);
    cJSON *missing = cJSON_Duplicate(chosen, 1);
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, plugins) {
        cJSON_DeleteItemFromObjectCaseSensitive(missing, plugin->string);
    }
    int planned_added = runtime_add_owned(list, "planned", planned);
    int missing_added = runtime_add_owned(list, "missing", missing);
    if (!planned_added || !missing_added) {
        cJSON_Delete(list);
        return NULL;
    }
    return list;
}

cJSON *runtime_new_session_list(const cJSON *places, const char *host_id, cJSON **refusal) {
    runtime_loader_layers layers;
    *refusal = NULL;
    if (!runtime_read_loader_layers(places, host_id, &layers, refusal)) {
        return NULL;
    }
    cJSON *chosen = runtime_chosen_plugins(layers.settings);
    cJSON *list = chosen == NULL ? NULL : list_of(runtime_json_text(places, "cache"), chosen, layers.plugins);
    cJSON_Delete(chosen);
    runtime_free_loader_layers(&layers);
    return list;
}

int runtime_begin_session_list(const cJSON *places, const char *host_id, int *is_other, cJSON **refusal) {
    const char *state = runtime_json_text(places, "state");
    int out_of_memory = 0;
    cJSON *list = runtime_new_session_list(places, host_id, refusal);
    cJSON *before = list == NULL ? NULL : runtime_session_list(state, host_id, &out_of_memory);
    *is_other = !cJSON_Compare(list, before, 1);
    int begun = list != NULL && !out_of_memory &&
                (!*is_other || runtime_write_session_list(state, host_id, list, refusal));
    cJSON_Delete(before);
    cJSON_Delete(list);
    return begun;
}

int runtime_extend_session_list(cJSON *list, const char *cache, const cJSON *run, int *is_longer) {
    cJSON *planned = cJSON_GetObjectItemCaseSensitive(list, "planned");
    cJSON *described = runtime_session_describe(cache, run, NULL);
    int extended = described != NULL;
    *is_longer = 0;
    while (extended && described->child != NULL) {
        cJSON *entry = cJSON_DetachItemViaPointer(described, described->child);
        if (member(planned, entry->string) != NULL) {
            cJSON_Delete(entry);
            continue;
        }
        cJSON_DeleteItemFromObjectCaseSensitive(cJSON_GetObjectItemCaseSensitive(list, "missing"), entry->string);
        *is_longer = 1;
        extended = runtime_add_owned(planned, entry->string, entry);
    }
    cJSON_Delete(described);
    return extended;
}
