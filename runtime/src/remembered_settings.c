#include "remembered_settings.h"

#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "definition_support.h"
#include "merge.h"
#include "spisor/value.h"

static int is_remembered(const cJSON *declaration) {
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(declaration, "remembered"));
}

/** Whether the setting at `inner` is the one at `outer` or lies in it. */
static int lies_in(const char *inner, const char *outer) {
    size_t length = strlen(outer);
    return strncmp(inner, outer, length) == 0 && (inner[length] == '.' || inner[length] == '\0');
}

static int is_reached(const runtime_config_request *request, const cJSON *declaration) {
    return is_remembered(declaration) &&
           (lies_in(request->key, declaration->string) || lies_in(declaration->string, request->key));
}

int runtime_reaches_remembered(const runtime_config_request *request) {
    const cJSON *declaration;
    if (request->plugin == NULL || request->key == NULL) {
        return 0;
    }
    cJSON_ArrayForEach(declaration, request->settings) {
        if (is_reached(request, declaration)) {
            return 1;
        }
    }
    return 0;
}

static int holds_something(const cJSON *value) {
    const cJSON *item;
    if (value == NULL || cJSON_IsNull(value)) {
        return 0;
    }
    if (!cJSON_IsObject(value) && !cJSON_IsArray(value)) {
        return 1;
    }
    cJSON_ArrayForEach(item, value) {
        if (holds_something(item)) {
            return 1;
        }
    }
    return 0;
}

/** The part of `value`, which is at `key`, that is or lies in the setting at `setting`. */
static const cJSON *part_in(const char *key, const char *setting, const cJSON *value) {
    size_t length = strlen(key);
    return lies_in(setting, key) && setting[length] == '.' ? runtime_walk(value, setting + length + 1) : value;
}

static runtime_config_request asked_for(const runtime_config_request *request, const char *setting) {
    runtime_config_request asked = *request;
    asked.key = setting;
    asked.value = NULL;
    asked.layer = RUNTIME_SETTINGS_LAYER_DEFAULT;
    asked.previous_tree = NULL;
    asked.note = NULL;
    return asked;
}

/** The key of the note, freed; NULL when memory runs out. */
static char *note_key(const char *plugin, const char *setting) {
    static const char FORMAT[] = "remembered.%s.%s";
    size_t size = sizeof FORMAT + strlen(plugin) + strlen(setting);
    char *key = spisor_memory_allocate(size);
    if (key != NULL) {
        snprintf(key, size, FORMAT, plugin, setting);
    }
    return key;
}

static runtime_config_request ecosystem_of(const runtime_config_request *request, const char *key) {
    runtime_config_request ecosystem = runtime_config_request_of(request->home, request->portable);
    ecosystem.names = request->names;
    ecosystem.key = key;
    return ecosystem;
}

/** Whether the note stands, in *noted. @return OK; REFUSED when its file cannot be read; OUT_OF_MEMORY. */
static spisor_status read_note(const runtime_config_request *request, const char *setting, int *noted,
                               spisor_refusal *refusal) {
    char *key = note_key(request->plugin, setting);
    runtime_config_request ecosystem = ecosystem_of(request, key);
    cJSON *value = NULL;
    int seen = 0;
    spisor_status status =
        key == NULL ? SPISOR_OUT_OF_MEMORY : runtime_config_sure_value(&ecosystem, &seen, &value, refusal);
    *noted = cJSON_IsTrue(value);
    cJSON_Delete(value);
    spisor_memory_release(key);
    return status;
}

/** Writes the note into `layer`, or removes it from there. */
static spisor_status write_note(const runtime_config_request *request, const char *setting, uint32_t layer, int stands,
                                spisor_refusal *refusal) {
    char *key = note_key(request->plugin, setting);
    cJSON *value = stands ? cJSON_CreateTrue() : cJSON_CreateNull();
    cJSON *previous = NULL;
    int secret = 0;
    runtime_config_request ecosystem = ecosystem_of(request, key);
    ecosystem.value = value;
    ecosystem.layer = layer;
    spisor_status status = key == NULL || value == NULL
                               ? SPISOR_OUT_OF_MEMORY
                               : runtime_config_set_value(&ecosystem, &previous, &secret, refusal);
    cJSON_Delete(previous);
    cJSON_Delete(value);
    spisor_memory_release(key);
    return status;
}

/** Takes the note away wherever it stands, `layer` first. */
static spisor_status remove_note(const runtime_config_request *request, const char *setting, uint32_t layer,
                                 spisor_refusal *refusal) {
    uint32_t other = layer == RUNTIME_SETTINGS_LAYER_APPLICATION ? RUNTIME_SETTINGS_LAYER_PORTABLE
                                                                 : RUNTIME_SETTINGS_LAYER_APPLICATION;
    int noted = 0;
    spisor_status status = write_note(request, setting, layer, 0, refusal);
    if (status == SPISOR_OK) {
        status = read_note(request, setting, &noted, refusal);
    }
    return status == SPISOR_OK && noted ? write_note(request, setting, other, 0, refusal) : status;
}

/** Whether the settings hold something at `setting` now, in *holds. @return OK; REFUSED when they cannot be read; OUT_OF_MEMORY. */
static spisor_status read_holds(const runtime_config_request *request, const char *setting, int *holds,
                                spisor_refusal *refusal) {
    runtime_config_request asked = asked_for(request, setting);
    cJSON *value = NULL;
    int seen = 0;
    spisor_status status = runtime_config_sure_value(&asked, &seen, &value, refusal);
    *holds = holds_something(value);
    cJSON_Delete(value);
    return status;
}

/** The layer the value of `setting` lies in: the application's, which wins, when that one holds something of it. */
static spisor_status layer_holding(const runtime_config_request *request, const char *setting, uint32_t *layer,
                                   spisor_refusal *refusal) {
    runtime_config_request own = *request;
    int holds = 0;
    own.portable = NULL;
    spisor_status status = read_holds(&own, setting, &holds, refusal);
    *layer = holds || request->portable == NULL ? RUNTIME_SETTINGS_LAYER_APPLICATION : RUNTIME_SETTINGS_LAYER_PORTABLE;
    return status;
}

/** Notes a value that has no note, in the layer it lies in. */
static spisor_status note_unnoted(const runtime_config_request *request, const char *setting, spisor_refusal *refusal) {
    uint32_t layer = RUNTIME_SETTINGS_LAYER_APPLICATION;
    int noted = 0;
    spisor_status status = read_note(request, setting, &noted, refusal);
    if (status != SPISOR_OK || noted) {
        return status;
    }
    status = layer_holding(request, setting, &layer, refusal);
    return status == SPISOR_OK ? write_note(request, setting, layer, 1, refusal) : status;
}

/** Takes the note of an empty setting away, *noted telling whether it stood. */
static spisor_status forget_empty(const runtime_config_request *request, const char *setting, uint32_t layer, int *noted) {
    spisor_status status = read_note(request, setting, noted, NULL);
    return status == SPISOR_OK && *noted ? remove_note(request, setting, layer, NULL) : status;
}

/**
 * Has the note say what the settings hold now. @return OK; OUT_OF_MEMORY.
 *
 * @implNote Another process may set the value between the reading and the removal and find the note still standing, so the
 * value is read once more after the note is gone. A file that cannot be read or written by now is told to nobody: the set is
 * stored or refused already, and the next set or launch settles the note.
 */
static spisor_status settle_note(const runtime_config_request *request, const char *setting, uint32_t layer) {
    int holds = 0;
    int noted = 0;
    spisor_status status = read_holds(request, setting, &holds, NULL);
    if (status == SPISOR_OK && !holds) {
        status = forget_empty(request, setting, layer, &noted);
        if (status == SPISOR_OK && noted) {
            status = read_holds(request, setting, &holds, NULL);
        }
    }
    if (status == SPISOR_OK && holds) {
        status = note_unnoted(request, setting, NULL);
    }
    return status == SPISOR_OUT_OF_MEMORY ? status : SPISOR_OK;
}

static char *clause_of(const spisor_refusal *doubt) {
    const char *detail = doubt->detail == NULL ? "the settings cannot be read" : doubt->detail;
    const char *fix = doubt->fix == NULL ? "repair them" : doubt->fix;
    size_t size = strlen(detail) + strlen(fix) + sizeof ", so ";
    char *clause = spisor_memory_allocate(size);
    if (clause != NULL) {
        snprintf(clause, size, "%s, so %s", detail, fix);
    }
    return clause;
}

static char *lost_clause(const cJSON *declaration) {
    static const char FORMAT[] = "what you set as \"%s\" is missing from your settings, so set it again or empty it";
    const char *label = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(declaration, "label"));
    const char *name = label == NULL ? declaration->string : label;
    size_t size = sizeof FORMAT + strlen(name);
    char *clause = spisor_memory_allocate(size);
    if (clause != NULL) {
        snprintf(clause, size, FORMAT, name);
    }
    return clause;
}

/** Tells of one empty setting; *why stays NULL for one that was never set. */
static spisor_status tell_of(const runtime_config_request *request, const cJSON *declaration, char **why, int *is_lost) {
    spisor_refusal doubt = SPISOR_INIT(spisor_refusal);
    int noted = 0;
    spisor_status status = read_note(request, declaration->string, &noted, &doubt);
    int is_told = status != SPISOR_OUT_OF_MEMORY && (status != SPISOR_OK || noted);
    if (is_told) {
        *is_lost = status == SPISOR_OK;
        *why = *is_lost ? lost_clause(declaration) : clause_of(&doubt);
    }
    spisor_refusal_release(&doubt);
    return status == SPISOR_OUT_OF_MEMORY || (is_told && *why == NULL) ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
}

/** @implNote A value inside the setting tells nothing of the rest of it, so the whole is read for one. */
static spisor_status holds_beside(const runtime_config_request *request, const cJSON *declaration, const cJSON *value,
                                  int *holds) {
    if (lies_in(declaration->string, request->key)) {
        *holds = holds_something(part_in(request->key, declaration->string, value));
        return SPISOR_OK;
    }
    return read_holds(request, declaration->string, holds, NULL) == SPISOR_OUT_OF_MEMORY ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
}

spisor_status runtime_tell_lost_setting(const runtime_config_request *request, const cJSON *value, char **why, int *is_lost) {
    const cJSON *declaration;
    spisor_status status = SPISOR_OK;
    *why = NULL;
    *is_lost = 0;
    if (!runtime_reaches_remembered(request)) {
        return SPISOR_OK;
    }
    cJSON_ArrayForEach(declaration, request->settings) {
        int holds = 0;
        if (status != SPISOR_OK || *why != NULL || !is_reached(request, declaration)) {
            continue;
        }
        status = holds_beside(request, declaration, value, &holds);
        if (status == SPISOR_OK && !holds) {
            status = tell_of(request, declaration, why, is_lost);
        }
    }
    return status;
}

spisor_status runtime_tell_setting_in_doubt(const runtime_config_request *request, char **why, int *is_lost,
                                            spisor_refusal *refusal) {
    runtime_config_request asked = asked_for(request, request->key);
    spisor_refusal doubt = SPISOR_INIT(spisor_refusal);
    cJSON *value = NULL;
    int seen = 0;
    *why = NULL;
    *is_lost = 0;
    spisor_status status = runtime_config_sure_value(&asked, &seen, &value, &doubt);
    if (status == SPISOR_OK) {
        status = runtime_tell_lost_setting(request, value, why, is_lost);
    } else if (status == SPISOR_REFUSED) {
        *why = clause_of(&doubt);
        status = *why == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
    } else if (status == SPISOR_MALFORMED) {
        (void)spisor_refuse_as(refusal, status, doubt.detail, doubt.fix);
    }
    spisor_refusal_release(&doubt);
    cJSON_Delete(value);
    return status;
}

/** Notes one setting the set gives something, *added keeping it; refused while a file that decides about the note is damaged. */
static spisor_status note_one_before(const runtime_config_request *request, const char *setting, uint32_t layer, cJSON *added,
                                     spisor_refusal *refusal) {
    int holds = 0;
    int noted = 0;
    spisor_status status = read_holds(request, setting, &holds, refusal);
    if (status == SPISOR_OK) {
        status = read_note(request, setting, &noted, refusal);
    }
    if (status != SPISOR_OK || noted || !holds_something(part_in(request->key, setting, request->value))) {
        return status;
    }
    return cJSON_AddTrueToObject(added, setting) == NULL ? SPISOR_OUT_OF_MEMORY
                                                         : write_note(request, setting, layer, 1, refusal);
}

static spisor_status note_before(const runtime_config_request *request, uint32_t layer, cJSON *added,
                                 spisor_refusal *refusal) {
    const cJSON *declaration;
    spisor_status status = SPISOR_OK;
    cJSON_ArrayForEach(declaration, request->settings) {
        if (status == SPISOR_OK && is_reached(request, declaration)) {
            status = note_one_before(request, declaration->string, layer, added, refusal);
        }
    }
    return status;
}

static spisor_status settle_reached(const runtime_config_request *request, uint32_t layer) {
    const cJSON *declaration;
    spisor_status status = SPISOR_OK;
    cJSON_ArrayForEach(declaration, request->settings) {
        if (status == SPISOR_OK && is_reached(request, declaration)) {
            status = settle_note(request, declaration->string, layer);
        }
    }
    return status;
}

/** Drops what a set answered, for one that answers OUT_OF_MEMORY after all. */
static void forget_answer(const runtime_config_request *request, cJSON **previous) {
    cJSON_Delete(*previous);
    *previous = NULL;
    if (request->previous_tree != NULL) {
        spisor_value_release(request->previous_tree);
    }
    if (request->note != NULL) {
        spisor_memory_release(*request->note);
        *request->note = NULL;
    }
}

spisor_status runtime_set_remembering(const runtime_config_request *request, cJSON **previous, int *secret,
                                      spisor_refusal *refusal) {
    uint32_t layer = runtime_config_layer_of(request);
    cJSON *added = cJSON_CreateObject();
    const cJSON *setting;
    spisor_status status = added == NULL ? SPISOR_OUT_OF_MEMORY : note_before(request, layer, added, refusal);
    if (status == SPISOR_OK) {
        status = runtime_config_set_unremembered(request, previous, secret, refusal);
    }
    if (status != SPISOR_OK) {
        cJSON_ArrayForEach(setting, added) {
            (void)settle_note(request, setting->string, layer);
        }
    } else if ((status = settle_reached(request, layer)) != SPISOR_OK) {
        forget_answer(request, previous);
    }
    cJSON_Delete(added);
    return status;
}

spisor_status runtime_remember_stored_setting(const runtime_config_request *request, spisor_refusal *refusal) {
    const cJSON *declaration =
        request->key == NULL ? NULL : cJSON_GetObjectItemCaseSensitive(request->settings, request->key);
    int holds = 0;
    if (request->plugin == NULL || !is_remembered(declaration)) {
        return SPISOR_OK;
    }
    spisor_status status = read_holds(request, request->key, &holds, refusal);
    return status == SPISOR_OK && holds ? note_unnoted(request, request->key, refusal) : status;
}
