#include "action_setting.h"

#include <string.h>

#include "action_declaration.h"
#include "cache_refusal.h"
#include "config.h"
#include "hosts_layers.h"
#include "json_members.h"
#include "json_service.h"
#include "places.h"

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
        *refusal = runtime_cache_refusal(parts, 3, "repair the setting, then try again");
        return NULL;
    }
    return cJSON_CreateArray();
}

static int write_list(setting_place *place, const cJSON *list, cJSON **refusal) {
    spisor_refusal given = SPISOR_INIT(spisor_refusal);
    cJSON *previous = NULL;
    int secret = 0;
    place->request.value = list;
    place->request.layer = RUNTIME_SETTINGS_LAYER_DEFAULT;
    int written = !refused(runtime_config_set_value(&place->request, &previous, &secret, &given), &given, refusal);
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

static cJSON *record_of(const cJSON *add, const cJSON *input) {
    cJSON *record = cJSON_CreateObject();
    const cJSON *source;
    cJSON_ArrayForEach(source, add) {
        const cJSON *value = member(input, source->valuestring);
        if (value != NULL && !runtime_add_owned(record, source->string, cJSON_Duplicate(value, 1))) {
            cJSON_Delete(record);
            return NULL;
        }
    }
    return record;
}

static cJSON *named_refusal(const char *before, const cJSON *named, const char *after, const char *fix) {
    const char *parts[3] = {before, cJSON_IsString(named) ? named->valuestring : "that name", after};
    return runtime_cache_refusal(parts, 3, fix);
}

static int add_record(cJSON *list, const cJSON *add, const cJSON *input, cJSON **refusal) {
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
    cJSON *added = name == NULL ? NULL : record_of(add, input);
    cJSON_Delete(name);
    if (added == NULL || !cJSON_AddItemToArray(list, added)) {
        cJSON_Delete(added);
        return 0;
    }
    return 1;
}

static int change_list(cJSON *list, const cJSON *setting, const cJSON *input, cJSON **refusal) {
    const cJSON *add = member(setting, "add");
    const cJSON *remove = member(setting, "remove");
    if (add != NULL) {
        return add_record(list, add, input, refusal);
    }
    if (take_out(list, remove, input) > 0) {
        return 1;
    }
    *refusal = named_refusal("there is none called ", member(input, remove->child->valuestring), "",
                             "look at the list again, since it changed");
    return 0;
}

int runtime_make_action_change(const runtime_action_change *change, cJSON **refusal) {
    const cJSON *setting = runtime_action_setting(change->description, change->action);
    setting_place place;
    if (setting == NULL) {
        return 1;
    }
    if (!open_place(change, runtime_json_text(setting, "key"), &place, refusal)) {
        return 0;
    }
    cJSON *list = read_list(&place, refusal);
    int made = list != NULL && change_list(list, setting, change->input, refusal) && write_list(&place, list, refusal);
    cJSON_Delete(list);
    close_place(&place);
    return made;
}

void runtime_undo_action_change(const runtime_action_change *change) {
    const cJSON *setting = runtime_action_setting(change->description, change->action);
    const cJSON *add = member(setting, "add");
    cJSON *refusal = NULL;
    setting_place place;
    if (add == NULL || !open_place(change, runtime_json_text(setting, "key"), &place, &refusal)) {
        cJSON_Delete(refusal);
        return;
    }
    cJSON *list = read_list(&place, &refusal);
    cJSON *name = list == NULL ? NULL : name_of(add);
    if (name != NULL && take_out(list, name, change->input) > 0) {
        write_list(&place, list, &refusal);
    }
    cJSON_Delete(name);
    cJSON_Delete(list);
    cJSON_Delete(refusal);
    close_place(&place);
}
