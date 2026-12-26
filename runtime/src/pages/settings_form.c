#include "pages/settings_form.h"

#include <string.h>

#include "definition_support.h"
#include "json_members.h"
#include "json_service.h"
#include "runtime/ui.h"
#include "secrets.h"
#include "spisor/allocation.h"
#include "spisor/definition.h"
#include "text_append.h"
#include "text_copy.h"

static int copy_place(const cJSON *places, const char *name, char **copy) {
    const char *place = runtime_json_text(places, name);
    *copy = place == NULL ? NULL : spisor_copy_text(place);
    return place == NULL || *copy != NULL;
}

/** Whom the settings are read of and where they lie, copied out of session; 0 when memory runs out. */
static int take_places(runtime_pages_settings *settings, const cJSON *session, const cJSON *description) {
    const cJSON *places = cJSON_GetObjectItemCaseSensitive(session, "places");
    settings->description = cJSON_Duplicate(description, 1);
    if (settings->description == NULL || !copy_place(session, "home", &settings->home) ||
        !copy_place(places, "portable", &settings->portable) ||
        !copy_place(places, "secretsFile", &settings->secrets_file)) {
        return 0;
    }
    settings->secrets.size = (uint32_t)sizeof settings->secrets;
    settings->secrets.secrets_file = settings->secrets_file;
    settings->secrets.force_file_store = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(places, "forceFileStore")) ? 1u : 0u;
    settings->request = runtime_config_request_of(settings->home, settings->portable);
    settings->request.plugin = runtime_json_text(settings->description, "id");
    settings->request.config = cJSON_GetObjectItemCaseSensitive(settings->description, "config");
    settings->request.settings = cJSON_GetObjectItemCaseSensitive(settings->description, "settings");
    settings->request.access = cJSON_GetObjectItemCaseSensitive(settings->description, "access");
    settings->request.places = &settings->secrets;
    return 1;
}

static int start_fields(runtime_pages_settings *settings, int is_advanced) {
    const cJSON *declaration;
    cJSON_ArrayForEach(declaration, settings->request.settings) {
        if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(declaration, "advanced")) != is_advanced) {
            continue;
        }
        if (!runtime_pages_field_start(&settings->fields[settings->field_count++], declaration)) {
            return 0;
        }
    }
    return 1;
}

static int take_fields(runtime_pages_settings *settings) {
    size_t count = (size_t)cJSON_GetArraySize(settings->request.settings);
    settings->fields = spisor_memory_allocate_zeroed(count + 1, sizeof *settings->fields);
    return settings->fields != NULL && start_fields(settings, 0) && start_fields(settings, 1);
}

static runtime_config_request request_for(const runtime_pages_settings *settings, const char *key) {
    runtime_config_request request = settings->request;
    request.key = key;
    return request;
}

static int says_unread(char **unread, const spisor_refusal *refusal) {
    return runtime_append_text(unread, "%s; %s", refusal->detail, refusal->fix == NULL ? "" : refusal->fix);
}

/** Fills field with what the settings hold, or sets why they cannot be read; 0 when memory runs out. */
static int read_field(runtime_pages_settings *settings, runtime_pages_field *field) {
    runtime_config_request request = request_for(settings, field->key);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    cJSON *value = NULL;
    char *text = NULL;
    int seen = 0;
    if (field->kind == RUNTIME_UI_FIELD_SECRET) {
        return 1;
    }
    spisor_status status = runtime_config_sure_value(&request, &seen, &value, &refusal);
    int read = status == SPISOR_OK;
    if (read) {
        text = runtime_pages_text_of(field->kind, value);
        read = text != NULL && runtime_pages_field_hold(field, text);
    } else if (status != SPISOR_OUT_OF_MEMORY) {
        read = settings->unread != NULL || says_unread(&settings->unread, &refusal);
    }
    spisor_memory_release(text);
    cJSON_Delete(value);
    spisor_refusal_release(&refusal);
    return read;
}

static int read_fields(runtime_pages_settings *settings) {
    for (size_t index = 0; index < settings->field_count; index++) {
        if (!read_field(settings, &settings->fields[index])) {
            return 0;
        }
    }
    return 1;
}

static int is_among(const cJSON *names, const char *name) {
    const cJSON *stored;
    cJSON_ArrayForEach(stored, names) {
        if (strcmp(stored->valuestring, name) == 0) {
            return 1;
        }
    }
    return 0;
}

static int has_secret(const runtime_pages_settings *settings) {
    size_t index = 0;
    while (index < settings->field_count && settings->fields[index].kind != RUNTIME_UI_FIELD_SECRET) {
        index++;
    }
    return index < settings->field_count;
}

/** Tells of each secret whether it is stored, or sets why that cannot be read; 0 when memory runs out. */
static int read_secrets(runtime_pages_settings *settings) {
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    cJSON *names = NULL;
    if (!has_secret(settings)) {
        return 1;
    }
    spisor_status status = runtime_stored_secret_names(&settings->secrets, settings->request.plugin, &names, &refusal);
    for (size_t index = 0; status == SPISOR_OK && index < settings->field_count; index++) {
        runtime_pages_field *field = &settings->fields[index];
        field->secret = is_among(names, field->key) ? RUNTIME_PAGES_SECRET_STORED : RUNTIME_PAGES_SECRET_ABSENT;
    }
    int read = status == SPISOR_OK || (status != SPISOR_OUT_OF_MEMORY && says_unread(&settings->secrets_unread, &refusal));
    spisor_refusal_release(&refusal);
    cJSON_Delete(names);
    return read;
}

runtime_pages_settings *runtime_pages_settings_read(const cJSON *session, const cJSON *description) {
    runtime_pages_settings *settings = spisor_memory_allocate_zeroed(1, sizeof *settings);
    if (settings == NULL ||
        !(take_places(settings, session, description) && take_fields(settings) && read_fields(settings) &&
          read_secrets(settings))) {
        runtime_pages_settings_free(settings);
        return NULL;
    }
    return settings;
}

void runtime_pages_settings_free(runtime_pages_settings *settings) {
    if (settings == NULL) {
        return;
    }
    for (size_t index = 0; index < settings->field_count; index++) {
        runtime_pages_field_free(&settings->fields[index]);
    }
    spisor_memory_release(settings->fields);
    spisor_memory_release(settings->unread);
    spisor_memory_release(settings->secrets_unread);
    spisor_memory_release(settings->told);
    spisor_memory_release(settings->home);
    spisor_memory_release(settings->portable);
    spisor_memory_release(settings->secrets_file);
    cJSON_Delete(settings->description);
    spisor_memory_release(settings);
}

runtime_pages_field *runtime_pages_settings_field(const runtime_pages_settings *settings, const char *key) {
    for (size_t index = 0; index < settings->field_count; index++) {
        if (strcmp(settings->fields[index].key, key) == 0) {
            return &settings->fields[index];
        }
    }
    return NULL;
}

int runtime_pages_settings_type(runtime_pages_field *field, const char *text) {
    if (field->kind == RUNTIME_UI_FIELD_SECRET && *text == '\0') {
        field->is_edited = field->takes_out;
        return runtime_pages_field_hold(field, "");
    }
    if (!runtime_pages_field_hold(field, text)) {
        return 0;
    }
    field->is_edited = 1;
    field->takes_out = 0;
    return 1;
}

int runtime_pages_settings_take_out(runtime_pages_field *field) {
    if (!runtime_pages_field_hold(field, "")) {
        return 0;
    }
    field->takes_out = !field->takes_out;
    field->is_edited = field->takes_out;
    return 1;
}

int runtime_pages_settings_are_edited(const runtime_pages_settings *settings) {
    for (size_t index = 0; index < settings->field_count; index++) {
        if (settings->fields[index].is_edited) {
            return 1;
        }
    }
    return 0;
}

static spisor_status value_to_save(const runtime_pages_field *field, cJSON **value, spisor_refusal *refusal) {
    if (field->takes_out) {
        *value = cJSON_CreateNull();
        return *value == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
    }
    return runtime_pages_value_of(field->kind, field->text, value, refusal);
}

static int tell(runtime_pages_settings *settings, const char *note) {
    return note == NULL || runtime_append_text(&settings->told, settings->told == NULL ? "%s" : "\n%s", note);
}

/** Writes field's value, with what there is to tell of it, freed, in *note. */
static spisor_status write_field(runtime_pages_settings *settings, const runtime_pages_field *field,
                                 const runtime_lock_wait *wait, char **note, spisor_refusal *refusal) {
    const runtime_config_terms terms = {NULL, wait, 0};
    runtime_config_request request = request_for(settings, field->key);
    cJSON *value = NULL;
    cJSON *previous = NULL;
    int secret = 0;
    spisor_status status = value_to_save(field, &value, refusal);
    if (status == SPISOR_OK) {
        request.value = value;
        request.note = note;
        request.terms = &terms;
        status = runtime_config_set_value(&request, &previous, &secret, refusal);
    }
    runtime_overwrite_json_texts(value);
    cJSON_Delete(previous);
    cJSON_Delete(value);
    return status;
}

/** Shows field as it is stored now; 0 when memory runs out. */
static int settle(runtime_pages_settings *settings, runtime_pages_field *field) {
    if (field->kind == RUNTIME_UI_FIELD_SECRET) {
        field->secret = field->takes_out ? RUNTIME_PAGES_SECRET_ABSENT : RUNTIME_PAGES_SECRET_STORED;
        if (!runtime_pages_field_hold(field, "")) {
            return 0;
        }
    }
    field->is_edited = 0;
    field->takes_out = 0;
    return read_field(settings, field);
}

/**
 * Saves field, unless its wait notes what was held, for a later try, and something was.
 *
 * @implNote A set that was stored though what is noted of it was not is made once more by that try, which waits for both.
 */
static spisor_status save_field(runtime_pages_settings *settings, runtime_pages_field *field,
                                const runtime_lock_wait *wait, runtime_pages_saved *saved) {
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    char *note = NULL;
    spisor_status status = write_field(settings, field, wait, &note, &refusal);
    int is_for_later = wait->was_held != NULL && *wait->was_held;
    int kept = 1;
    if (is_for_later) {
        status = status == SPISOR_OUT_OF_MEMORY ? status : SPISOR_OK;
    } else if (status == SPISOR_OK) {
        saved->saved++;
        kept = tell(settings, note) && settle(settings, field);
    } else if (status != SPISOR_OUT_OF_MEMORY) {
        saved->refused++;
        kept = runtime_pages_field_refuse(field, refusal.detail, refusal.fix);
        status = SPISOR_OK;
    }
    spisor_memory_release(note);
    spisor_refusal_release(&refusal);
    return kept ? status : SPISOR_OUT_OF_MEMORY;
}

spisor_status runtime_pages_settings_save(runtime_pages_settings *settings, int *was_held, runtime_pages_saved *saved) {
    spisor_status status = SPISOR_OK;
    memset(saved, 0, sizeof *saved);
    *was_held = 0;
    spisor_memory_release(settings->told);
    settings->told = NULL;
    for (size_t index = 0; settings->unread == NULL && status == SPISOR_OK && index < settings->field_count; index++) {
        int is_held = 0;
        const runtime_lock_wait at_once = runtime_wait_for_no_lock(&is_held);
        if (settings->fields[index].is_edited) {
            status = save_field(settings, &settings->fields[index], &at_once, saved);
        }
        *was_held = *was_held || is_held;
    }
    return status;
}

spisor_status runtime_pages_settings_save_waiting(runtime_pages_settings *settings, download_cancel *stop,
                                                  runtime_pages_saved *saved) {
    spisor_status status = SPISOR_OK;
    memset(saved, 0, sizeof *saved);
    for (size_t index = 0; status == SPISOR_OK && index < settings->field_count; index++) {
        const runtime_lock_wait wait = runtime_wait_for_locks(stop);
        if (settings->fields[index].is_edited) {
            status = save_field(settings, &settings->fields[index], &wait, saved);
        }
    }
    return status;
}
