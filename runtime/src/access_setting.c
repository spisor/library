#include "access_setting.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "download/origin.h"
#include "json_members.h"
#include "url_fault.h"

/** Room for a `, and <count> more` after the places named, whatever the count. */
#define COUNT_SIZE 32

#define DEFAULT_FAULT "a default, which does not count as listed: only the user lists an address of the private network"

/**
 * Fills each blank of a url's path, query or fragment, which whoever sends the url writes as `%20`, so the origin of
 * what is left reads by the very rules a request's url does; a blank before them stays and is no url's.
 */
static void fill_path_blanks(char *text) {
    char *scheme_end = text == NULL ? NULL : strstr(text, "://");
    if (scheme_end == NULL) {
        return;
    }
    char *path = scheme_end + 3 + strcspn(scheme_end + 3, "/?#");
    for (char *blank = strchr(path, ' '); blank != NULL; blank = strchr(blank, ' ')) {
        *blank = '+';
    }
}

static void fill_blanks_of(cJSON *value, const char *member) {
    cJSON *item;
    if (cJSON_IsString(value)) {
        fill_path_blanks(value->valuestring);
        return;
    }
    cJSON_ArrayForEach(item, value) {
        cJSON *text = member == NULL ? item : cJSON_GetObjectItemCaseSensitive(item, member);
        if (cJSON_IsString(text)) {
            fill_path_blanks(text->valuestring);
        }
    }
}

/**
 * What the setting holds now, in `*value`, freed, for reading the origins in it: OK, NONE when it holds nothing, or why it cannot be read. Without the
 * `defaults` of the manifest it is what the user set alone.
 */
static spisor_status read_setting(const runtime_plugin_scope *scope, const runtime_access_setting *setting,
                                  int defaults, cJSON **value) {
    runtime_config_request request = runtime_plugin_scope_request(scope);
    request.key = setting->key;
    if (!defaults) {
        request.config = NULL;
    }
    spisor_status status = runtime_config_get_value(&request, value, NULL);
    if (status == SPISOR_OK) {
        fill_blanks_of(*value, setting->member);
    }
    return status;
}

static const char *item_text(const cJSON *item, const char *member) {
    return member == NULL ? cJSON_GetStringValue(item) : runtime_json_text(item, member);
}

static int text_names_origin(const runtime_access_setting *setting, const char *text, const char *url) {
    return text != NULL && setting->fault_of(text) == NULL && download_same_origin(text, url);
}

static int value_names_origin(const runtime_access_setting *setting, const cJSON *value, const char *url) {
    const cJSON *item;
    if (setting->member == NULL && cJSON_IsString(value)) {
        return text_names_origin(setting, value->valuestring, url);
    }
    if (!cJSON_IsArray(value)) {
        return 0;
    }
    cJSON_ArrayForEach(item, value) {
        if (text_names_origin(setting, item_text(item, setting->member), url)) {
            return 1;
        }
    }
    return 0;
}

spisor_status runtime_access_setting_allows(const runtime_plugin_scope *scope, const runtime_access_setting *setting,
                                            const char *url, int *allowed) {
    cJSON *value = NULL;
    int defaults = !setting->is_reached || !download_travels_in_clear(url);
    spisor_status status = read_setting(scope, setting, defaults, &value);
    *allowed = status == SPISOR_OK && value_names_origin(setting, value, url);
    cJSON_Delete(value);
    return status == SPISOR_OUT_OF_MEMORY ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
}

void runtime_left_out_start(runtime_left_out *left_out) {
    memset(left_out, 0, sizeof *left_out);
}

/** Names one more fault whole, or counts it when it no longer fits. */
static void name_fault(runtime_left_out *left_out, const char *format, ...) {
    size_t room = sizeof left_out->text - COUNT_SIZE - left_out->length;
    char *at = left_out->text + left_out->length;
    const char *lead = left_out->length == 0 ? "; left out: " : ", ";
    size_t lead_length = strlen(lead);
    va_list arguments;
    int written;
    if (left_out->unnamed > 0 || lead_length >= room) {
        left_out->unnamed++;
        return;
    }
    memcpy(at, lead, lead_length + 1);
    va_start(arguments, format);
    written = vsnprintf(at + lead_length, room - lead_length, format, arguments);
    va_end(arguments);
    if (written < 0 || (size_t)written >= room - lead_length) {
        *at = '\0';
        left_out->unnamed++;
        return;
    }
    left_out->length += lead_length + (size_t)written;
}

/** What keeps a text of the setting from being a target, NULL for one that is; `own` is what the user set alone. */
static const char *fault_in(runtime_left_out *left_out, const runtime_access_setting *setting, const cJSON *own,
                            const char *text) {
    const char *fault = setting->fault_of(text);
    if (fault != NULL) {
        left_out->has_host_past_ascii |= setting->is_reached && runtime_is_host_past_ascii(text);
        return fault;
    }
    int needs_user = setting->is_reached && download_travels_in_clear(text);
    return needs_user && !value_names_origin(setting, own, text) ? DEFAULT_FAULT : NULL;
}

static void name_item_fault(runtime_left_out *left_out, const runtime_access_setting *setting, const cJSON *own,
                            size_t index, const char *text) {
    const char *dot = setting->member == NULL ? "" : ".";
    const char *member = setting->member == NULL ? "" : setting->member;
    const char *fault = text == NULL ? NULL : fault_in(left_out, setting, own, text);
    if (text == NULL) {
        name_fault(left_out, "%s[%zu] holds no text%s%s", setting->key, index, setting->member == NULL ? "" : " ", member);
    } else if (fault != NULL) {
        name_fault(left_out, "%s[%zu]%s%s is %s", setting->key, index, dot, member, fault);
    }
}

static void name_faults(runtime_left_out *left_out, const runtime_access_setting *setting, const cJSON *own,
                        const cJSON *value) {
    const cJSON *item;
    size_t index = 0;
    if (setting->member == NULL && cJSON_IsString(value)) {
        const char *fault = fault_in(left_out, setting, own, value->valuestring);
        if (fault != NULL) {
            name_fault(left_out, "the setting %s is %s", setting->key, fault);
        }
        return;
    }
    if (!cJSON_IsArray(value)) {
        name_fault(left_out, "the setting %s holds no %slist", setting->key, setting->member == NULL ? "text or " : "");
        return;
    }
    cJSON_ArrayForEach(item, value) {
        name_item_fault(left_out, setting, own, index++, item_text(item, setting->member));
    }
}

spisor_status runtime_left_out_add(runtime_left_out *left_out, const runtime_plugin_scope *scope,
                                   const runtime_access_setting *setting) {
    cJSON *own = NULL;
    cJSON *value = NULL;
    spisor_status status = setting->is_reached ? read_setting(scope, setting, 0, &own) : SPISOR_OK;
    if (status != SPISOR_OUT_OF_MEMORY) {
        status = read_setting(scope, setting, 1, &value);
    }
    if (status == SPISOR_OK) {
        name_faults(left_out, setting, own, value);
    } else if (status == SPISOR_NONE) {
        name_fault(left_out, "the setting %s holds nothing", setting->key);
    } else if (status != SPISOR_OUT_OF_MEMORY) {
        name_fault(left_out, "the setting %s cannot be read", setting->key);
    }
    cJSON_Delete(own);
    cJSON_Delete(value);
    return status == SPISOR_OUT_OF_MEMORY ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
}

const char *runtime_left_out_text(runtime_left_out *left_out) {
    if (left_out->unnamed > 0) {
        snprintf(left_out->text + left_out->length, sizeof left_out->text - left_out->length, "%s%zu more",
                 left_out->length == 0 ? "; left out: " : ", and ", left_out->unnamed);
    }
    return left_out->text;
}
