#include "install_entries.h"

#include <stdlib.h>
#include <string.h>

#include "active_set.h"
#include "allocation.h"
#include "boot_stub.h"
#include "cache_refusal.h"
#include "catalog_patterns.h"
#include "catalog_text.h"
#include "changes.h"
#include "directory_tree.h"
#include "entry_leftovers.h"
#include "entry_template.h"
#include "host_advice.h"
#include "hosts_lock.h"
#include "install_support.h"
#include "install_run.h"
#include "json_service.h"
#include "loader_issues.h"
#include "paths.h"
#include "spisor/json_write.h"
#include "spisor/path.h"
#include "json_members.h"
#include "host_path.h"

#define ENTRY_ROOT_TEMPLATE "{{entryRoot}}"
#define ENTRY_FIX                                                                                            \
    "send {\"places\": {\"state\": \"<absolute directory>\", \"cache\": \"<absolute directory>\"}, \"loader\": " \
    "{\"id\", \"application\": {\"id\", \"label\", \"entry\"}, \"home\": \"<absolute directory>\", "       \
    "\"language\"?: \"<the front door's language>\"}}"
#define DOORLESS_FIX "require the plugin that holds the loader's front door in its standard, then install it again"

typedef struct entry_loader {
    const cJSON *places;
    const char *state;
    const char *cache;
    const char *id;
    const char *application;
    const char *label;
    const char *home;
    const cJSON *entry;
    const char *language;
} entry_loader;

/** The paths the placeholders stand for, owned here, and the values that lend them out. */
typedef struct entry_context {
    char *entries;
    char *entry_root;
    char *boot;
    char *hint;
    char *language_host;
    char *bundles;
    char *mend_fix;
    runtime_entry_values values;
} entry_context;

static void finish_context(entry_context *context) {
    spisor_memory_release(context->entries);
    spisor_memory_release(context->entry_root);
    spisor_memory_release(context->boot);
    spisor_memory_release(context->hint);
    spisor_memory_release(context->language_host);
    spisor_memory_release(context->bundles);
    spisor_memory_release(context->mend_fix);
}

/**
 * Sets the front door's language host, `<language>-host`, its bundles and the file its hint is in, all empty for a loader
 * naming no language, whose entry names none, as runtime_install_entry refuses one first; 0 when memory runs out.
 */
static int start_layer_paths(entry_context *context, const entry_loader *loader) {
    const char *suffix[2] = {loader->language, "-host"};
    if (loader->language == NULL) {
        context->hint = runtime_catalog_copy("");
        context->language_host = runtime_catalog_copy("");
        context->bundles = runtime_catalog_copy("");
    } else {
        context->language_host = runtime_cache_text(suffix, 2);
        const char *bundle_segments[3] = {loader->cache, "bundles", context->language_host};
        context->hint = runtime_active_set_path(loader->cache);
        context->bundles = context->language_host == NULL ? NULL : runtime_joined_segments(bundle_segments, 3);
    }
    return context->hint != NULL && context->language_host != NULL && context->bundles != NULL;
}

static int start_context(entry_context *context, const entry_loader *loader) {
    const char *entries_segments[2] = {loader->state, "entries"};
    const char *root_segments[3] = {loader->state, "entries", loader->id};
    context->entries = runtime_joined_segments(entries_segments, 2);
    context->entry_root = runtime_joined_segments(root_segments, 3);
    context->boot = runtime_boot_stub_path(loader->cache);
    context->mend_fix = runtime_runnable_mend_fix(loader->cache);
    int laid_out = start_layer_paths(context, loader);
    runtime_entry_values values = {loader->home, context->entry_root, loader->id, context->boot,
                                   RUNTIME_ECOSYSTEM_HOST_ID, context->hint, context->language_host, context->bundles,
                                   context->mend_fix};
    context->values = values;
    return laid_out && context->entries != NULL && context->entry_root != NULL && context->boot != NULL &&
           context->mend_fix != NULL;
}

static int add_change(cJSON *changes, cJSON *change) {
    if (change == NULL || !cJSON_AddItemToArray(changes, change)) {
        cJSON_Delete(change);
        return 0;
    }
    return 1;
}

static int add_directory(cJSON *changes, char *path) {
    cJSON *change = path == NULL ? NULL : cJSON_CreateObject();
    int built = change != NULL && cJSON_AddStringToObject(change, "kind", "directory") != NULL &&
                cJSON_AddStringToObject(change, "path", path) != NULL;
    spisor_memory_release(path);
    if (!built) {
        cJSON_Delete(change);
        return 0;
    }
    return add_change(changes, change);
}

static int add_file(cJSON *changes, char *path, char *content) {
    cJSON *change = path == NULL || content == NULL ? NULL : cJSON_CreateObject();
    int built = change != NULL && cJSON_AddStringToObject(change, "kind", "file") != NULL &&
                cJSON_AddStringToObject(change, "path", path) != NULL &&
                cJSON_AddStringToObject(change, "content", content) != NULL;
    spisor_memory_release(path);
    spisor_memory_release(content);
    if (!built) {
        cJSON_Delete(change);
        return 0;
    }
    return add_change(changes, change);
}

/** JSON.stringify(value, null, 2) and a newline; value is freed. */
static char *json_content(cJSON *value) {
    char *pretty = value == NULL ? NULL : spisor_json_stringify_pretty(value);
    cJSON_Delete(value);
    const char *parts[2] = {pretty, "\n"};
    char *content = pretty == NULL ? NULL : runtime_cache_text(parts, 2);
    spisor_memory_release(pretty);
    return content;
}

/** The declared path with its placeholders filled, in the platform's own form. */
static char *expanded_path(const char *template_text, const runtime_entry_values *values) {
    char *expanded = runtime_entry_expand(template_text, values);
    const char *segments[1] = {expanded};
    char *path = expanded == NULL ? NULL : runtime_joined_segments(segments, 1);
    spisor_memory_release(expanded);
    return path;
}

static int expand_strings_in(cJSON *value, const runtime_entry_values *values) {
    if (cJSON_IsString(value)) {
        char *expanded = runtime_entry_expand(value->valuestring, values);
        char *set = expanded == NULL ? NULL : cJSON_SetValuestring(value, expanded);
        spisor_memory_release(expanded);
        return set != NULL;
    }
    cJSON *child;
    cJSON_ArrayForEach(child, value) {
        if (!expand_strings_in(child, values)) {
            return 0;
        }
    }
    return 1;
}

/** A copy of template_value with every string value filled, a member's name left as it stands. */
static cJSON *expanded_json(const cJSON *template_value, const runtime_entry_values *values) {
    cJSON *copy = cJSON_Duplicate(template_value, 1);
    if (copy != NULL && !expand_strings_in(copy, values)) {
        cJSON_Delete(copy);
        return NULL;
    }
    return copy;
}

static int declares_entry_root(const cJSON *directories) {
    const cJSON *directory;
    cJSON_ArrayForEach(directory, directories) {
        if (strncmp(directory->valuestring, ENTRY_ROOT_TEMPLATE, strlen(ENTRY_ROOT_TEMPLATE)) == 0) {
            return 1;
        }
    }
    return 0;
}

/**
 * @implNote The directory above entryRoot is this runtime's own layout, so an entry cannot declare it and removal must
 * still take it.
 */
static int add_directories(const entry_context *context, const cJSON *directories, cJSON *changes) {
    if (declares_entry_root(directories) && !add_directory(changes, runtime_catalog_copy(context->entries))) {
        return 0;
    }
    const cJSON *directory;
    cJSON_ArrayForEach(directory, directories) {
        if (!add_directory(changes, expanded_path(directory->valuestring, &context->values))) {
            return 0;
        }
    }
    return 1;
}

static int add_files(const entry_context *context, const cJSON *files, cJSON *changes) {
    const cJSON *file;
    cJSON_ArrayForEach(file, files) {
        const cJSON *json = cJSON_GetObjectItemCaseSensitive(file, "json");
        const char *text = runtime_json_text(file, "text");
        char *content = json != NULL ? json_content(expanded_json(json, &context->values))
                                     : (text == NULL ? NULL : runtime_entry_expand(text, &context->values));
        if (!add_file(changes, expanded_path(runtime_json_text(file, "path"), &context->values), content)) {
            return 0;
        }
    }
    return 1;
}

static cJSON *setting_change(const entry_context *context, const cJSON *setting) {
    char *file = expanded_path(runtime_json_text(setting, "file"), &context->values);
    cJSON *key = expanded_json(cJSON_GetObjectItemCaseSensitive(setting, "key"), &context->values);
    cJSON *value = expanded_json(cJSON_GetObjectItemCaseSensitive(setting, "value"), &context->values);
    cJSON *change = file == NULL || key == NULL || value == NULL ? NULL : cJSON_CreateObject();
    int built = change != NULL && cJSON_AddStringToObject(change, "kind", "json-key") != NULL &&
                cJSON_AddStringToObject(change, "file", file) != NULL;
    spisor_memory_release(file);
    if (!built) {
        cJSON_Delete(key);
        cJSON_Delete(value);
        cJSON_Delete(change);
        return NULL;
    }
    int key_added = cJSON_AddItemToObject(change, "key", key);
    int value_added = key_added && cJSON_AddItemToObject(change, "value", value);
    if (!key_added) {
        cJSON_Delete(key);
    }
    if (!value_added) {
        cJSON_Delete(value);
    }
    if (!value_added || cJSON_AddBoolToObject(change, "create", 1) == NULL) {
        cJSON_Delete(change);
        return NULL;
    }
    return change;
}

static int add_settings(const entry_context *context, const cJSON *settings, cJSON *changes) {
    const cJSON *setting;
    cJSON_ArrayForEach(setting, settings) {
        if (!add_change(changes, setting_change(context, setting))) {
            return 0;
        }
    }
    return 1;
}

static int add_declared_changes(const entry_loader *loader, cJSON *changes) {
    entry_context context;
    int built = start_context(&context, loader) &&
                add_directories(&context, cJSON_GetObjectItemCaseSensitive(loader->entry, "directories"), changes) &&
                add_files(&context, cJSON_GetObjectItemCaseSensitive(loader->entry, "files"), changes) &&
                add_settings(&context, cJSON_GetObjectItemCaseSensitive(loader->entry, "settings"), changes);
    finish_context(&context);
    return built;
}

/** Applies one change, keeping its sequence when it was recorded; 0 with *refusal set, or NULL for memory. */
static int apply_one(const entry_loader *loader, const cJSON *change, runtime_changes_journal *journal,
                     cJSON *sequences, cJSON **refusal) {
    runtime_changes_outcome outcome = runtime_changes_apply_journaled(loader->state, loader->id, change, journal);
    int applied = outcome.answer == RUNTIME_CHANGES_RECORDED || outcome.answer == RUNTIME_CHANGES_UNNEEDED;
    int is_new = outcome.answer == RUNTIME_CHANGES_RECORDED && outcome.sequence > 0;
    *refusal = applied ? NULL : runtime_changes_refusal(&outcome);
    return applied && (!is_new || cJSON_AddItemToArray(sequences, cJSON_CreateNumber((double)outcome.sequence)));
}

static cJSON *applied(const entry_loader *loader, const cJSON *changes, runtime_changes_journal *journal,
                      cJSON **refusal) {
    cJSON *sequences = cJSON_CreateArray();
    for (const cJSON *change = sequences == NULL ? NULL : changes->child; change != NULL; change = change->next) {
        if (!apply_one(loader, change, journal, sequences, refusal)) {
            cJSON_Delete(sequences);
            return NULL;
        }
    }
    return sequences;
}

static cJSON *written(cJSON *sequences, const cJSON *entry) {
    cJSON *answer = sequences == NULL ? NULL : cJSON_CreateObject();
    int in_process = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "runsInProcess"));
    if (answer == NULL || cJSON_AddTrueToObject(answer, "written") == NULL ||
        (in_process && cJSON_AddTrueToObject(answer, "runsInProcess") == NULL) ||
        !cJSON_AddItemToObject(answer, "sequences", sequences)) {
        cJSON_Delete(sequences);
        cJSON_Delete(answer);
        return NULL;
    }
    return answer;
}

/**
 * Takes back every change the entry recorded, so an entry refused or stopped by memory leaves the loader as it was;
 * what the disk refuses to take back stays recorded for the loader's removal to reverse.
 */
static void take_back(const entry_loader *loader, runtime_changes_journal *journal, cJSON **refusal) {
    int out_of_memory = 0;
    if (!runtime_changes_take_back(loader->state, loader->id, journal, &out_of_memory) && out_of_memory) {
        cJSON_Delete(*refusal);
        *refusal = NULL;
    }
}

/** message with each of paths that is seen there after it, freed; "" for none, NULL when memory runs out. */
static char *earlier_message(const cJSON *paths, const char *message, const runtime_entry_values *values) {
    char *said = runtime_catalog_copy("");
    const cJSON *earlier;
    cJSON_ArrayForEach(earlier, paths) {
        char *path = said == NULL ? NULL : expanded_path(earlier->valuestring, values);
        runtime_entry_kind kind = path == NULL ? RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY : runtime_probe_entry(path);
        int is_unseen = kind == RUNTIME_ENTRY_MISSING || kind == RUNTIME_ENTRY_UNKNOWN;
        const char *parts[4] = {said, said == NULL || said[0] == 0 ? message : "",
                                said == NULL || said[0] == 0 ? ": " : ", ", path};
        char *longer = kind == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY ? NULL
                       : is_unseen                               ? runtime_catalog_copy(said)
                                                                 : runtime_cache_text(parts, 4);
        spisor_memory_release(path);
        spisor_memory_release(said);
        said = longer;
    }
    return said;
}

/**
 * Adds to a written entry's answer which files the loader declares as left by a version before it lie there, and what
 * to do about them, moving none; 0 when memory runs out.
 */
static int add_earlier_files(const entry_loader *loader, cJSON *answer) {
    const cJSON *earlier = cJSON_GetObjectItemCaseSensitive(loader->entry, "earlier");
    if (earlier == NULL) {
        return 1;
    }
    entry_context context;
    char *message = start_context(&context, loader)
                        ? earlier_message(cJSON_GetObjectItemCaseSensitive(earlier, "paths"),
                                          runtime_json_text(earlier, "message"), &context.values)
                        : NULL;
    finish_context(&context);
    int is_empty = message != NULL && message[0] == 0;
    int added = is_empty || (message != NULL && cJSON_AddStringToObject(answer, "message", message) != NULL &&
                             cJSON_AddStringToObject(answer, "fix", runtime_json_text(earlier, "fix")) != NULL);
    spisor_memory_release(message);
    return added;
}

/**
 * Takes back what only a version before declared, once the entry stands written and its answer is built, since a file
 * that is deleted cannot be given back; answer, or NULL with it freed when memory runs out.
 */
static cJSON *without_leftovers(const entry_loader *loader, const cJSON *changes, cJSON *answer) {
    const char *segments[3] = {loader->state, "entries", loader->id};
    char *root = runtime_joined_segments(segments, 3);
    int taken = root != NULL && runtime_take_back_entry_leftovers(loader->state, loader->id, root, changes, answer);
    spisor_memory_release(root);
    if (!taken) {
        cJSON_Delete(answer);
        return NULL;
    }
    return answer;
}

/**
 * Applies the entry's changes and builds its answer, or takes every change back.
 *
 * @implNote The hosts lock is held from the first change to the answer, so no other call records for the loader in
 * between and each change's undo, prepared before it, still holds when the entry fails.
 */
static cJSON *written_locked(const entry_loader *loader, const cJSON *changes, cJSON **refusal) {
    spisor_lock *guard = NULL;
    spisor_status locked = runtime_hosts_lock(loader->state, &guard);
    if (locked != SPISOR_OK) {
        *refusal = locked == SPISOR_OUT_OF_MEMORY
                       ? NULL
                       : runtime_refusal("the registry lock under the state place could not be taken",
                                         "check that the hosts directory under the state place can be written");
        return NULL;
    }
    runtime_changes_journal journal;
    memset(&journal, 0, sizeof journal);
    cJSON *answer = written(applied(loader, changes, &journal, refusal), loader->entry);
    if (answer != NULL && !add_earlier_files(loader, answer)) {
        cJSON_Delete(answer);
        answer = NULL;
    }
    if (answer == NULL) {
        take_back(loader, &journal, refusal);
    } else {
        answer = without_leftovers(loader, changes, answer);
    }
    runtime_changes_end_journal(&journal);
    spisor_unlock(guard);
    return answer;
}

static cJSON *not_written(const entry_loader *loader) {
    const char *message_parts[2] = {"this host writes no entry for the application ", loader->application};
    const char *fix_parts[3] = {"start ", loader->label, " through the command the loader requested"};
    char *message = runtime_cache_text(message_parts, 2);
    char *fix = runtime_cache_text(fix_parts, 3);
    cJSON *answer = message == NULL || fix == NULL ? NULL : cJSON_CreateObject();
    if (answer != NULL && (cJSON_AddFalseToObject(answer, "written") == NULL ||
                           cJSON_AddStringToObject(answer, "message", message) == NULL ||
                           cJSON_AddStringToObject(answer, "fix", fix) == NULL)) {
        cJSON_Delete(answer);
        answer = NULL;
    }
    spisor_memory_release(fix);
    spisor_memory_release(message);
    return answer;
}

static int read_loader(const cJSON *places, const cJSON *loader, entry_loader *read) {
    const cJSON *application = cJSON_GetObjectItemCaseSensitive(loader, "application");
    read->places = places;
    read->state = runtime_json_text(places, "state");
    read->cache = runtime_json_text(places, "cache");
    read->id = runtime_json_text(loader, "id");
    read->application = runtime_json_text(application, "id");
    read->label = runtime_json_text(application, "label");
    read->home = runtime_json_text(loader, "home");
    read->entry = cJSON_GetObjectItemCaseSensitive(application, "entry");
    read->language = runtime_json_text(loader, "language");
    if (read->label == NULL) {
        read->label = read->application;
    }
    return (cJSON_GetObjectItemCaseSensitive(loader, "language") == NULL ||
            runtime_catalog_is_language(read->language)) &&
           read->state != NULL && spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, read->state) &&
           read->cache != NULL && spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, read->cache) && read->id != NULL &&
           read->id[0] != 0 && read->application != NULL && read->home != NULL &&
           spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, read->home);
}

static char *with_issue(char *message, const cJSON *issue) {
    const char *parts[6] = {message, " (", runtime_json_text(issue, "path"), ": ",
                            runtime_json_text(issue, "detail"), ")"};
    char *extended = runtime_cache_text(parts, 6);
    spisor_memory_release(message);
    return extended;
}

static char *issues_message(const cJSON *issues) {
    char *message = runtime_catalog_copy("the application's facts are unusable");
    const cJSON *issue;
    cJSON_ArrayForEach(issue, issues) {
        message = message == NULL ? NULL : with_issue(message, issue);
    }
    return message;
}

static cJSON *application_facts_refusal(const cJSON *issues) {
    char *message = issues_message(issues);
    cJSON *refusal = message == NULL ? NULL : runtime_refusal(message, runtime_json_text(issues->child, "fix"));
    spisor_memory_release(message);
    return refusal;
}

/** @implNote A loader standard that skipped loader.check can still reach this call directly. */
static int application_facts_usable(const cJSON *loader, cJSON **refusal) {
    issue_list list = {cJSON_CreateArray(), 1};
    list.complete = list.issues != NULL;
    if (list.complete) {
        runtime_loader_check_application_facts(&list, cJSON_GetObjectItemCaseSensitive(loader, "application"));
    }
    int usable = list.complete && list.issues->child == NULL;
    if (list.complete && !usable) {
        *refusal = application_facts_refusal(list.issues);
    }
    cJSON_Delete(list.issues);
    return usable;
}

/**
 * Whether the entry needs the front door's language host: it runs in process, or names {{hint}} or {{bundles}}, in
 * either form; 0 with *out_of_memory set when memory runs out.
 */
static int needs_language_host(const cJSON *entry, int *out_of_memory) {
    int in_process = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "runsInProcess"));
    char *text = in_process ? NULL : cJSON_PrintUnformatted(entry);
    int needs = in_process || (text != NULL && (strstr(text, "{{hint}}") != NULL ||
                                                strstr(text, "{{json:hint}}") != NULL ||
                                                strstr(text, "{{bundles}}") != NULL ||
                                                strstr(text, "{{json:bundles}}") != NULL));
    *out_of_memory = !in_process && text == NULL;
    cJSON_free(text);
    return needs;
}

cJSON *runtime_install_entry(const cJSON *places, const cJSON *loader, cJSON **refusal) {
    entry_loader read;
    if (!read_loader(places, loader, &read)) {
        *refusal = runtime_refusal("the argument carries no usable places or loader", ENTRY_FIX);
        return NULL;
    }
    if (!application_facts_usable(loader, refusal)) {
        return NULL;
    }
    if (read.entry == NULL) {
        return not_written(&read);
    }
    int out_of_memory = 0;
    int doorless = read.language == NULL && needs_language_host(read.entry, &out_of_memory);
    if (out_of_memory) {
        return NULL;
    }
    if (doorless) {
        *refusal = runtime_refusal("the application's entry runs in process or names {{hint}} or {{bundles}}, which "
                                   "stand for the host of the loader's front door, and the loader names no front door "
                                   "language",
                                   DOORLESS_FIX);
        return NULL;
    }
    cJSON *changes = cJSON_CreateArray();
    cJSON *answer = changes != NULL && add_declared_changes(&read, changes) ? written_locked(&read, changes, refusal)
                                                                            : NULL;
    cJSON_Delete(changes);
    return answer;
}

