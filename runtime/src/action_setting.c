#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "action_setting.h"

#include <string.h>

#include "action_declaration.h"
#include "action_stays.h"
#include "allocation.h"
#include "refusal_json.h"
#include "config.h"
#include "host_path.h"
#include "segment.h"
#include "hosts_layers.h"
#include "json_members.h"
#include "json_service.h"
#include "pause.h"
#include "places.h"
#include "ready_entries.h"
#include "spisor/file.h"
#include "thread.h"
#include "url_fault.h"

#define ASKING_MILLISECONDS 1000
#define ASKING_PAUSE_MILLISECONDS 20

/** Where the action's setting is read and written: the plugin's request over the host's own home. */
typedef struct setting_place {
    cJSON *places;
    runtime_loader_layers layers;
    runtime_config_request request;
} setting_place;

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int open_place(const runtime_action_change *change, const char *key, setting_place *place, cJSON **refusal) {
    memset(place, 0, sizeof *place);
    place->places = runtime_places_of_environment(change->environment, refusal);
    if (place->places == NULL ||
        !runtime_read_loader_layers(place->places, change->host_id, &place->layers, refusal)) {
        cJSON_Delete(place->places);
        return 0;
    }
    place->request = runtime_config_request_of(runtime_json_text(place->layers.registration, "home"),
                                               runtime_json_text(place->places, "portable"));
    place->request.plugin = runtime_json_text(change->description, "id");
    place->request.config = member(change->description, "config");
    place->request.settings = member(change->description, "settings");
    place->request.access = member(change->description, "access");
    place->request.key = key;
    return 1;
}

static void close_place(setting_place *place) {
    runtime_free_loader_layers(&place->layers);
    cJSON_Delete(place->places);
}

/** Whether status is no answer, with *refusal set unless memory ran out; NONE answers that nothing is set. */
static int refused(spisor_status status, spisor_refusal *given, cJSON **refusal) {
    int answered = status == SPISOR_OK || status == SPISOR_NONE;
    *refusal = answered || status == SPISOR_OUT_OF_MEMORY ? NULL : runtime_refusal_of(given);
    spisor_refusal_release(given);
    return !answered;
}

/** The list the setting holds, an empty one for none; NULL with *refusal set, or with it NULL out of memory. */
static cJSON *read_list(const setting_place *place, cJSON **refusal) {
    spisor_refusal given = SPISOR_INIT(spisor_refusal);
    cJSON *value = NULL;
    if (refused(runtime_config_get_value(&place->request, &value, &given), &given, refusal)) {
        return NULL;
    }
    if (cJSON_IsArray(value)) {
        return value;
    }
    int unset = value == NULL || cJSON_IsNull(value);
    cJSON_Delete(value);
    if (!unset) {
        const char *parts[3] = {"the setting ", place->request.key, " is no list, so nothing was changed in it"};
        *refusal = spisor_refusal_json(parts, 3, "repair the setting, then try again");
        return NULL;
    }
    return cJSON_CreateArray();
}

static int write_list(setting_place *place, const cJSON *list, const runtime_lock_wait *wait, cJSON **refusal) {
    const runtime_config_terms terms = {NULL, wait, 0};
    spisor_refusal given = SPISOR_INIT(spisor_refusal);
    cJSON *previous = NULL;
    int secret = 0;
    place->request.value = list;
    place->request.layer = RUNTIME_SETTINGS_LAYER_DEFAULT;
    place->request.terms = &terms;
    int written = !refused(runtime_config_set_value(&place->request, &previous, &secret, &given), &given, refusal);
    place->request.terms = NULL;
    cJSON_Delete(previous);
    return written;
}

static char lower(char letter) {
    return letter >= 'A' && letter <= 'Z' ? (char)(letter - 'A' + 'a') : letter;
}

static int is_same_name(const cJSON *left, const cJSON *right) {
    if (!cJSON_IsString(left) || !cJSON_IsString(right)) {
        return 0;
    }
    const char *a = left->valuestring;
    const char *b = right->valuestring;
    while (*a != '\0' && lower(*a) == lower(*b)) {
        a++;
        b++;
    }
    return lower(*a) == lower(*b);
}

/** Whether record holds, under each name of members, the input members gives it. */
static int is_named(const cJSON *record, const cJSON *members, const cJSON *input) {
    const cJSON *name;
    cJSON_ArrayForEach(name, members) {
        if (!is_same_name(member(record, name->string), member(input, name->valuestring))) {
            return 0;
        }
    }
    return 1;
}

/** Takes every record named out of list; how many there were. */
static int take_out(cJSON *list, const cJSON *members, const cJSON *input) {
    int taken = 0;
    for (int index = cJSON_GetArraySize(list) - 1; index >= 0; index--) {
        if (is_named(cJSON_GetArrayItem(list, index), members, input)) {
            cJSON_DeleteItemFromArray(list, index);
            taken++;
        }
    }
    return taken;
}

/** {<the first member of add>: <its input>}, which names the record; NULL out of memory. */
static cJSON *name_of(const cJSON *add) {
    cJSON *name = cJSON_CreateObject();
    if (name != NULL && cJSON_AddStringToObject(name, add->child->string, add->child->valuestring) == NULL) {
        cJSON_Delete(name);
        return NULL;
    }
    return name;
}

/** Adds to record what the entry the user picked has for it and no input gave; 0 when memory runs out. */
static int add_picked(const runtime_action_change *change, cJSON *record) {
    const cJSON *given = member(runtime_picked_entry(change->description, change->action, change->input), "record");
    const cJSON *item;
    cJSON_ArrayForEach(item, given) {
        if (member(record, item->string) == NULL &&
            !runtime_add_owned(record, item->string, cJSON_Duplicate(item, 1))) {
            return 0;
        }
    }
    return 1;
}

/** The record the change adds; NULL out of memory. */
static cJSON *record_of(const runtime_action_change *change, const cJSON *add) {
    const cJSON *input = change->input;
    cJSON *record = cJSON_CreateObject();
    const cJSON *source;
    cJSON_ArrayForEach(source, add) {
        const cJSON *value = member(input, source->valuestring);
        if (value != NULL && !runtime_add_owned(record, source->string, cJSON_Duplicate(value, 1))) {
            cJSON_Delete(record);
            return NULL;
        }
    }
    if (record != NULL && !add_picked(change, record)) {
        cJSON_Delete(record);
        return NULL;
    }
    return record;
}

static cJSON *named_refusal(const char *before, const cJSON *named, const char *after, const char *fix) {
    const char *parts[3] = {before, cJSON_IsString(named) ? named->valuestring : "that name", after};
    return spisor_refusal_json(parts, 3, fix);
}

static int add_record(cJSON *list, const runtime_action_change *change, const cJSON *add, cJSON **refusal) {
    const cJSON *input = change->input;
    cJSON *name = name_of(add);
    const cJSON *record;
    cJSON_ArrayForEach(record, list) {
        if (name != NULL && is_named(record, name, input)) {
            *refusal = named_refusal("there is already one called ", member(input, add->child->valuestring), "",
                                     "choose another name, or remove that one first");
            cJSON_Delete(name);
            return 0;
        }
    }
    cJSON *added = name == NULL ? NULL : record_of(change, add);
    cJSON_Delete(name);
    if (added == NULL || !cJSON_AddItemToArray(list, added)) {
        cJSON_Delete(added);
        return 0;
    }
    return 1;
}

static int change_list(cJSON *list, const runtime_action_change *change, const cJSON *setting, cJSON **refusal) {
    const cJSON *input = change->input;
    const cJSON *add = member(setting, "add");
    const cJSON *remove = member(setting, "remove");
    if (add != NULL) {
        return add_record(list, change, add, refusal);
    }
    if (take_out(list, remove, input) > 0) {
        return 1;
    }
    *refusal = named_refusal("there is none called ", member(input, remove->child->valuestring), "",
                             "look at the list again, since it changed");
    return 0;
}

#define SETTING_TARGET "setting:"

/** Whether the access entry reads the setting key, or something in it or around it. */
static int reads_setting(const cJSON *entry, const char *key) {
    const char *target = runtime_json_text(entry, "target");
    size_t prefix = sizeof SETTING_TARGET - 1;
    if (target == NULL || strncmp(target, SETTING_TARGET, prefix) != 0) {
        return 0;
    }
    const char *read = target + prefix;
    size_t shared = 0;
    while (read[shared] != '\0' && read[shared] == key[shared]) {
        shared++;
    }
    return (read[shared] == '\0' || read[shared] == '.') && (key[shared] == '\0' || key[shared] == '.');
}

/** Adds value to *reach, a comma before it when it is not the first; 0 when memory runs out. */
static int add_reach(char **reach, const cJSON *value) {
    char *printed = cJSON_IsString(value) ? NULL : cJSON_PrintUnformatted(value);
    const char *text = cJSON_IsString(value) ? value->valuestring : printed;
    const char *parts[3] = {*reach == NULL ? "" : *reach, *reach == NULL ? "" : ", ", text};
    char *longer = text == NULL ? NULL : spisor_joined_text(parts, 3);
    cJSON_free(printed);
    spisor_memory_release(*reach);
    *reach = longer;
    return longer != NULL;
}

/** Whether a request could go to value, which the access entry reads; 0 with *refusal set, NULL when memory runs out. */
static int check_address(const cJSON *entry, const cJSON *value, cJSON **refusal) {
    const char *fault = cJSON_IsString(value) ? runtime_entry_fault(entry, value->valuestring) : NULL;
    const char *parts[2] = {"the address is ", fault};
    if (fault != NULL) {
        *refusal = spisor_refusal_json(parts, 2, "correct it and send it again, since nothing was saved");
    }
    return fault == NULL;
}

/** Checks every address of record, a record of key, by the access entries that read it. */
static int check_addresses(const cJSON *description, const char *key, const cJSON *record, cJSON **refusal) {
    const cJSON *entry;
    cJSON_ArrayForEach(entry, member(description, "access")) {
        const char *name = runtime_json_text(entry, "member");
        const cJSON *value = name == NULL ? record : member(record, name);
        if (reads_setting(entry, key) && !check_address(entry, value, refusal)) {
            return 0;
        }
    }
    return 1;
}

/** Adds to *reach what each access entry of the description reads of record, a record of key; 0 out of memory. */
static int reach_of(const cJSON *description, const char *key, const cJSON *record, char **reach) {
    const cJSON *entry;
    cJSON_ArrayForEach(entry, member(description, "access")) {
        const char *name = runtime_json_text(entry, "member");
        const cJSON *value = name == NULL ? record : member(record, name);
        if (reads_setting(entry, key) && value != NULL && !add_reach(reach, value)) {
            return 0;
        }
    }
    return 1;
}

static int reach_of_removal(const runtime_action_change *change, const cJSON *setting, const cJSON *list, char **reach) {
    const cJSON *record;
    cJSON_ArrayForEach(record, list) {
        if (is_named(record, member(setting, "remove"), change->input) &&
            !reach_of(change->description, runtime_json_text(setting, "key"), record, reach)) {
            return 0;
        }
    }
    return 1;
}

/** Whether the input its `until` names is missing, so the record is for the run alone. */
static int is_for_the_run(const runtime_action_change *change) {
    const cJSON *until = member(runtime_action_setting(change->description, change->action), "until");
    return until != NULL && member(change->input, runtime_json_text(until, "input")) == NULL;
}

/** The setting the change is made in. */
static const char *changed_key(const runtime_action_change *change) {
    const cJSON *setting = runtime_action_setting(change->description, change->action);
    return runtime_json_text(is_for_the_run(change) ? member(setting, "until") : setting, "key");
}

int runtime_action_reach(const runtime_action_change *change, char **reach, cJSON **refusal) {
    const cJSON *setting = runtime_action_setting(change->description, change->action);
    const char *key = changed_key(change);
    const cJSON *add = member(setting, "add");
    setting_place place;
    *reach = NULL;
    *refusal = NULL;
    if (setting == NULL) {
        return 1;
    }
    if (add != NULL) {
        cJSON *record = record_of(change, add);
        int named = record != NULL && check_addresses(change->description, key, record, refusal) &&
                    reach_of(change->description, key, record, reach);
        cJSON_Delete(record);
        return named;
    }
    if (!open_place(change, key, &place, refusal)) {
        return 0;
    }
    cJSON *list = read_list(&place, refusal);
    int named = list != NULL && reach_of_removal(change, setting, list, reach);
    cJSON_Delete(list);
    close_place(&place);
    return named;
}

/** Whether the user agreed to what the change adds to or takes from what the plugin may reach, if it does. */
static int is_approved(const runtime_action_change *change, cJSON **refusal) {
    char *reach = NULL;
    if (!runtime_action_reach(change, &reach, refusal)) {
        return 0;
    }
    int approved = reach == NULL || (change->approved != NULL && strcmp(reach, change->approved) == 0);
    if (!approved) {
        const char *parts[5] = {"the action ", change->action, " changes what ",
                                runtime_json_text(change->description, "id"), " may reach, which was not agreed to: "};
        char *start = spisor_joined_text(parts, 5);
        const char *whole[2] = {start, reach};
        *refusal = start == NULL ? NULL : spisor_refusal_json(whole, 2, RUNTIME_ALLOW_FIX);
        spisor_memory_release(start);
    }
    spisor_memory_release(reach);
    return approved;
}

int runtime_is_question(const cJSON *answered) {
    return cJSON_IsObject(member(answered, "ask"));
}

static int change_for_good(const runtime_action_change *change, const cJSON *setting, const runtime_lock_wait *wait,
                           cJSON **refusal) {
    setting_place place;
    if (!open_place(change, runtime_json_text(setting, "key"), &place, refusal)) {
        return 0;
    }
    cJSON *list = read_list(&place, refusal);
    int made = list != NULL && change_list(list, change, setting, refusal) &&
               write_list(&place, list, wait, refusal);
    cJSON_Delete(list);
    close_place(&place);
    return made;
}

/** Whether the record could be added to the list it is meant for, so nobody answers a question for nothing. */
static int could_add(const runtime_action_change *change, const cJSON *setting, cJSON **refusal) {
    setting_place place;
    if (!open_place(change, runtime_json_text(setting, "key"), &place, refusal)) {
        return 0;
    }
    cJSON *list = read_list(&place, refusal);
    int could = list != NULL && change_list(list, change, setting, refusal);
    cJSON_Delete(list);
    close_place(&place);
    return could;
}

/** `<state>/asking/<plugin>.lock`, its folder made; OK, REFUSED or OUT_OF_MEMORY. */
static spisor_status asking_path(const runtime_action_change *change, char **path, cJSON **refusal) {
    cJSON *places = runtime_places_of_environment(change->environment, refusal);
    const char *state = runtime_json_text(places, "state");
    char *folder = state == NULL ? NULL : runtime_joined(state, "asking");
    char *id = NULL;
    int is_named = runtime_portable_segment(runtime_json_text(change->description, "id"), &id) == SPISOR_OK;
    const char *parts[2] = {id, ".lock"};
    char *name = is_named ? spisor_joined_text(parts, 2) : NULL;
    spisor_status status = folder == NULL || name == NULL ? SPISOR_OUT_OF_MEMORY : spisor_make_directories(folder);
    *path = status == SPISOR_OK ? runtime_joined(folder, name) : NULL;
    cJSON_Delete(places);
    spisor_memory_release(folder);
    spisor_memory_release(name);
    spisor_memory_release(id);
    return status == SPISOR_OK && *path == NULL ? SPISOR_OUT_OF_MEMORY : status;
}

/** Takes the lock of the plugin's asking run; NONE while another run has it. */
static spisor_status take_asking(const runtime_action_change *change, spisor_lock **asking, cJSON **refusal) {
    char *path = NULL;
    *asking = NULL;
    spisor_status status = asking_path(change, &path, refusal);
    if (status == SPISOR_OK) {
        status = spisor_try_lock_file(path, asking);
    }
    spisor_memory_release(path);
    return status;
}

/** @implNote Every run of the plugin holds the lock for the instant it looks for what a killed one left. */
static spisor_status wait_for_asking(const runtime_action_change *change, spisor_lock **asking, cJSON **refusal) {
    const double deadline = runtime_clock_milliseconds() + ASKING_MILLISECONDS;
    spisor_status status = take_asking(change, asking, refusal);
    while (status == SPISOR_NONE && runtime_clock_milliseconds() < deadline) {
        runtime_pause_milliseconds(ASKING_PAUSE_MILLISECONDS);
        status = take_asking(change, asking, refusal);
    }
    return status;
}

static int start_asking(runtime_action_change *change, cJSON **refusal) {
    const char *busy[1] = {"another run of this plugin is just asking its question"};
    const char *unusable[1] = {"the lock of the plugin's question could not be taken"};
    spisor_status status = wait_for_asking(change, &change->asking, refusal);
    if (status == SPISOR_NONE) {
        *refusal = spisor_refusal_json(busy, 1, "try again in a moment");
    } else if (status == SPISOR_REFUSED && *refusal == NULL) {
        *refusal = spisor_refusal_json(unusable, 1, "check that SPISOR_STATE names a writable folder, then try again");
    }
    return status == SPISOR_OK;
}

/**
 * Empties the setting a run's record waits in, which holds one only when its run was killed; 0 with *refusal set when it holds
 * one that cannot be taken out, or with it NULL when memory runs out.
 *
 * @implNote A setting that cannot be read is let be, since the plugin can read nothing it may reach in it either.
 */
static int empty_waiting(const runtime_action_change *change, const char *key, const runtime_lock_wait *wait,
                         cJSON **refusal) {
    cJSON *unread = NULL;
    setting_place place;
    int is_empty = 1;
    if (open_place(change, key, &place, &unread)) {
        cJSON *list = read_list(&place, &unread);
        if (cJSON_GetArraySize(list) > 0) {
            cJSON *nothing = cJSON_CreateArray();
            is_empty = nothing != NULL && write_list(&place, nothing, wait, refusal);
            cJSON_Delete(nothing);
        }
        cJSON_Delete(list);
        close_place(&place);
    }
    cJSON_Delete(unread);
    return is_empty;
}

/** Forgets what killed runs left waiting, unless a run asks now; 0 as empty_waiting. */
static int forget_left_over(const runtime_action_change *change, const runtime_lock_wait *wait, cJSON **refusal) {
    const cJSON *action;
    int is_forgotten = 1;
    cJSON_ArrayForEach(action, member(change->description, "actions")) {
        const char *key = runtime_json_text(member(member(action, "setting"), "until"), "key");
        cJSON *untaken = NULL;
        spisor_lock *asking = NULL;
        if (is_forgotten && key != NULL && take_asking(change, &asking, &untaken) == SPISOR_OK) {
            is_forgotten = empty_waiting(change, key, wait, refusal);
        }
        spisor_unlock(asking);
        cJSON_Delete(untaken);
    }
    return is_forgotten;
}

static int change_for_the_run(const runtime_action_change *change, const cJSON *setting, const runtime_lock_wait *wait,
                              cJSON **refusal) {
    const cJSON *add = member(setting, "add");
    setting_place place;
    if (!could_add(change, setting, refusal) || !open_place(change, changed_key(change), &place, refusal)) {
        return 0;
    }
    cJSON *list = cJSON_CreateArray();
    int made = list != NULL && add_record(list, change, add, refusal) &&
               write_list(&place, list, wait, refusal);
    cJSON_Delete(list);
    close_place(&place);
    return made;
}

int runtime_make_action_change(runtime_action_change *change, const runtime_lock_wait *wait, cJSON **refusal) {
    const cJSON *setting = runtime_action_setting(change->description, change->action);
    if (!forget_left_over(change, wait, refusal) || (setting != NULL && !is_approved(change, refusal))) {
        return 0;
    }
    if (setting == NULL) {
        return 1;
    }
    if (!is_for_the_run(change)) {
        return change_for_good(change, setting, wait, refusal);
    }
    int made = start_asking(change, refusal) && change_for_the_run(change, setting, wait, refusal);
    if (!made) {
        spisor_unlock(change->asking);
        change->asking = NULL;
    }
    return made;
}

/** Takes out what the change added; 0 with *refusal set, or with it NULL when memory runs out. */
static int undo(const runtime_action_change *change, const cJSON *add, cJSON **refusal) {
    const runtime_lock_wait wait = runtime_wait_for_locks(NULL);
    setting_place place;
    if (!open_place(change, changed_key(change), &place, refusal)) {
        return 0;
    }
    cJSON *list = read_list(&place, refusal);
    cJSON *name = list == NULL ? NULL : name_of(add);
    int is_undone = name != NULL &&
                    (take_out(list, name, change->input) == 0 || write_list(&place, list, &wait, refusal));
    cJSON_Delete(name);
    cJSON_Delete(list);
    close_place(&place);
    return is_undone;
}

/** What the user is told of an undoing that refusal, freed, kept from happening; NULL when memory runs out. */
static cJSON *kept_refusal(const runtime_action_change *change, cJSON *refusal) {
    const char *parts[] = {"what it added to the setting ", changed_key(change), " stays there, since ",
                           runtime_json_text(refusal, "message")};
    cJSON *kept = refusal == NULL ? NULL : spisor_refusal_json(parts, 4, "take it out of that setting yourself");
    cJSON_Delete(refusal);
    return kept == NULL ? runtime_refusal(RUNTIME_STAYS_MESSAGE, RUNTIME_STAYS_FIX) : kept;
}

int runtime_end_action_change(runtime_action_change *change, int is_done, cJSON **refusal) {
    const cJSON *add = member(runtime_action_setting(change->description, change->action), "add");
    int is_to_undo = add != NULL && (!is_done || is_for_the_run(change));
    int is_undone = !is_to_undo || undo(change, add, refusal);
    if (!is_undone) {
        *refusal = kept_refusal(change, *refusal);
    }
    spisor_unlock(change->asking);
    change->asking = NULL;
    return is_undone;
}
