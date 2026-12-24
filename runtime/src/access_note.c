#include "access_note.h"

#include <string.h>

#include "allocation.h"
#include "download/origin.h"
#include "json_members.h"
#include "network_entry.h"
#include "text_append.h"

const char runtime_in_clear_note[] =
    "plain http to an address in your network is not encrypted, so other devices in this network can read the "
    "prompts and the key; in another network the same address is another machine, which then receives them";

static int is_inside(const char *path, const char *key) {
    size_t length = strlen(key);
    return strncmp(path, key, length) == 0 && (path[length] == '.' || path[length] == '\0');
}

static int append_places(char **places, const char *key, const char *member, const cJSON *value) {
    const cJSON *item;
    size_t index = 0;
    if (member == NULL && cJSON_IsString(value)) {
        return !download_travels_in_clear(value->valuestring) ||
               runtime_append_text(places, "%s%s", *places == NULL ? "" : ", ", key);
    }
    if (!cJSON_IsArray(value)) {
        return 1;
    }
    cJSON_ArrayForEach(item, value) {
        const char *url = member == NULL ? cJSON_GetStringValue(item) : runtime_json_text(item, member);
        if (url != NULL && download_travels_in_clear(url) &&
            !runtime_append_text(places, "%s%s[%zu]%s%s", *places == NULL ? "" : ", ", key, index,
                                 member == NULL ? "" : ".", member == NULL ? "" : member)) {
            return 0;
        }
        index++;
    }
    return 1;
}

static int same_text(const char *first, const char *other) {
    return first == NULL || other == NULL ? first == other : strcmp(first, other) == 0;
}

/** Whether an entry before this one names the same urls, so each place is told once. */
static int is_repeated(const cJSON *access, const cJSON *entry) {
    const cJSON *earlier;
    cJSON_ArrayForEach(earlier, access) {
        if (earlier == entry) {
            return 0;
        }
        if (runtime_is_network_entry(earlier, RUNTIME_CONNECT_MODE) &&
            same_text(runtime_entry_setting(earlier), runtime_entry_setting(entry)) &&
            same_text(runtime_json_text(earlier, "member"), runtime_json_text(entry, "member"))) {
            return 1;
        }
    }
    return 0;
}

static spisor_status find_places(const cJSON *access, const char *key, runtime_setting_reader read,
                                 const void *context, char **places) {
    const cJSON *entry;
    cJSON_ArrayForEach(entry, access) {
        const char *setting = runtime_entry_setting(entry);
        cJSON *value = NULL;
        if (setting == NULL || !runtime_is_network_entry(entry, RUNTIME_CONNECT_MODE) || is_repeated(access, entry) ||
            !(is_inside(setting, key) || is_inside(key, setting))) {
            continue;
        }
        spisor_status status = read(context, setting, &value);
        int complete = append_places(places, setting, runtime_json_text(entry, "member"), value);
        cJSON_Delete(value);
        if (status != SPISOR_OK && status != SPISOR_NONE) {
            return status;
        }
        if (!complete) {
            return SPISOR_OUT_OF_MEMORY;
        }
    }
    return SPISOR_OK;
}

spisor_status runtime_access_note(const cJSON *access, const char *key, runtime_setting_reader read,
                                  const void *context, char **note) {
    *note = NULL;
    spisor_status status = find_places(access, key, read, context, note);
    if (status == SPISOR_OK && *note != NULL && !runtime_append_text(note, ": %s", runtime_in_clear_note)) {
        status = SPISOR_OUT_OF_MEMORY;
    }
    if (status != SPISOR_OK) {
        spisor_memory_release(*note);
        *note = NULL;
    }
    return status;
}
