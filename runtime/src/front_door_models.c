#include "front_door_models.h"
#include "allocation.h"

#include <string.h>

#include "cache_locate.h"
#include "cache_refusal.h"
#include "config.h"
#include "definition_support.h"
#include "file_times.h"
#include "json_members.h"
#include "node_json_file.h"
#include "registry.h"
#include "remembered_settings.h"
#include "run_records.h"
#include "sendable_text.h"
#include "spisor/model_map.h"

#define TIER_PLACEHOLDER "{{TIER}}"
#define DEFAULT_SLOT "default"
#define SETTING_TARGET "setting:"
#define RELAUNCH_FIX "launch the loader again once its front door runs"
#define NO_MODEL_MAP_FIX_START "install a version of "
#define NO_MODEL_MAP_FIX_END " that declares the setting holding its model map as frontDoor.modelMap, setting:<key>"

/** What a launch reads the map of: the front door, the setting holding its map, and where warnings go. */
typedef struct map_reading {
    const char *plugin;
    const char *key;
    const cJSON *variables;
    cJSON *models;
    runtime_mapped_models *mapped;
    cJSON *claimed;
    cJSON *warnings;
} map_reading;

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

/** The version of plugin a live run of loader_id runs, freed; NULL when none does, *out_of_memory set when memory ran out. */
static char *running_version(const char *state, const char *loader_id, const char *plugin, int *out_of_memory) {
    int has_newer = 0;
    cJSON *runs = runtime_live_runs(state, runtime_now_milliseconds(), &has_newer);
    char *version = NULL;
    const cJSON *run;
    *out_of_memory = runs == NULL;
    cJSON_ArrayForEach(run, runs) {
        const char *found = runtime_json_nonempty_text(run, plugin);
        if (member(run, loader_id) != NULL && found != NULL) {
            version = spisor_memory_duplicate_text(found);
            *out_of_memory = version == NULL;
            break;
        }
    }
    cJSON_Delete(runs);
    return version;
}

static cJSON *front_door_refusal(const char *plugin, const char *loader_id, const char *reason, const char *fix) {
    const char *parts[4] = {plugin, ", the front door of ", loader_id, reason};
    return runtime_cache_refusal(parts, 4, fix);
}

/** The manifest of plugin at version, NULL with *refusal set when it is not located or not JSON, or NULL when memory runs out. */
static cJSON *located_manifest(const char *cache, const char *plugin, const char *version, const char *loader_id,
                               cJSON **refusal) {
    cJSON *wanted = cJSON_CreateObject();
    cJSON *located = wanted != NULL && cJSON_AddStringToObject(wanted, plugin, version) != NULL
                         ? runtime_cache_locate_plugins(cache, wanted)
                         : NULL;
    const char *path = runtime_json_text(cJSON_GetArrayItem(member(located, "located"), 0), "manifest");
    int out_of_memory = 0;
    cJSON *manifest = path == NULL ? NULL : runtime_read_node_json(path, &out_of_memory);
    if (located != NULL && manifest == NULL && !out_of_memory) {
        *refusal = front_door_refusal(plugin, loader_id, ", has a manifest that cannot be read, so its models cannot be handed",
                                      RUNTIME_REINSTALL_FIX);
    }
    cJSON_Delete(located);
    cJSON_Delete(wanted);
    return manifest;
}

/** The key a `setting:<key>` target names, NULL when target is no such text. */
static const char *setting_key(const cJSON *target) {
    const char *text = cJSON_GetStringValue(target);
    size_t length = strlen(SETTING_TARGET);
    return text != NULL && strncmp(text, SETTING_TARGET, length) == 0 && text[length] != '\0' ? text + length : NULL;
}

static cJSON *no_model_map_refusal(const char *plugin, const char *loader_id) {
    const char *fix_parts[3] = {NO_MODEL_MAP_FIX_START, plugin, NO_MODEL_MAP_FIX_END};
    char *fix = runtime_cache_text(fix_parts, 3);
    cJSON *refusal = fix == NULL ? NULL
                                 : front_door_refusal(plugin, loader_id,
                                                      ", declares no setting holding its model map, so its "
                                                      "application cannot be handed the models its loader names",
                                                      fix);
    spisor_memory_release(fix);
    return refusal;
}

/** Adds one warning about the map, `problem` after the setting it is in; 0 when memory runs out. */
static int warn(const map_reading *reading, const char *slot, const char *problem) {
    const char *parts[7] = {"the model map in the setting ", reading->key, " of ", reading->plugin,
                            slot == NULL ? "" : ", tier ", slot == NULL ? "" : slot, problem};
    char *warning = runtime_cache_text(parts, 7);
    int added = warning != NULL && cJSON_AddItemToArray(reading->warnings, cJSON_CreateString(warning));
    spisor_memory_release(warning);
    return added;
}

static int is_ascii_word_character(char character) {
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
           (character >= '0' && character <= '9') || character == '_';
}

static int is_tier_name(const char *tier) {
    if (*tier == '\0') {
        return 0;
    }
    for (; *tier != '\0'; tier++) {
        if (!is_ascii_word_character(*tier)) {
            return 0;
        }
    }
    return 1;
}

char *runtime_tier_variable(const char *name_template, const char *tier) {
    size_t placeholder_length = strlen(TIER_PLACEHOLDER);
    size_t tier_length = strlen(tier);
    size_t count = 0;
    for (const char *at = strstr(name_template, TIER_PLACEHOLDER); at != NULL;
         at = strstr(at + placeholder_length, TIER_PLACEHOLDER)) {
        count++;
    }
    char *name = spisor_memory_allocate(strlen(name_template) - count * placeholder_length + count * tier_length + 1);
    char *written = name;
    const char *rest = name_template;
    if (name == NULL) {
        return NULL;
    }
    for (const char *at = strstr(rest, TIER_PLACEHOLDER); at != NULL; at = strstr(rest, TIER_PLACEHOLDER)) {
        memcpy(written, rest, (size_t)(at - rest));
        written += at - rest;
        for (size_t index = 0; index < tier_length; index++) {
            *written++ = tier[index] >= 'a' && tier[index] <= 'z' ? (char)(tier[index] - 'a' + 'A') : tier[index];
        }
        rest = at + placeholder_length;
    }
    strcpy(written, rest);
    return name;
}

/** The variable name_template names for slot, the default slot's name as it stands; NULL for no template or no memory. */
static char *variable_for(const char *name_template, const char *slot) {
    if (name_template == NULL) {
        return NULL;
    }
    return slot == NULL ? spisor_memory_duplicate_text(name_template) : runtime_tier_variable(name_template, slot);
}

static int is_claimed(const map_reading *reading, const char *name) {
    return name != NULL && member(reading->claimed, name) != NULL;
}

static int set_variable(const map_reading *reading, const char *name, const char *value) {
    return name == NULL || (cJSON_AddStringToObject(reading->models, name, value) != NULL &&
                            cJSON_AddTrueToObject(reading->claimed, name) != NULL);
}

/**
 * Hands one slot: the name it is `asked` by, under the tier's first variable or, for the default slot (slot NULL), under
 * `model`, and its primary's name to show under the tier's second; or a warning when its value cannot be sent or a variable it names is already set. 0 when memory runs out.
 */
static int hand_primary(const map_reading *reading, const char *slot, const char *asked, const cJSON *primary) {
    const char *model = runtime_json_text(primary, "model");
    const char *stored_name = runtime_json_text(primary, "name");
    const char *name = stored_name != NULL && stored_name[0] != '\0' ? stored_name : model;
    char *model_variable = variable_for(runtime_json_text(reading->variables, slot == NULL ? "model" : "tierModel"), slot);
    char *name_variable = slot == NULL ? NULL : variable_for(runtime_json_text(reading->variables, "tierModelName"), slot);
    int handed;
    if (!runtime_is_sendable_text(model) || (name_variable != NULL && !runtime_is_sendable_text(name))) {
        handed = warn(reading, asked, " holds a model or name with a control character or a space at either end, "
                                      "so it was skipped");
    } else if (is_claimed(reading, model_variable) || is_claimed(reading, name_variable)) {
        handed = warn(reading, asked, " names a variable an earlier tier already set, so it was skipped");
    } else {
        handed = set_variable(reading, model_variable, asked) && set_variable(reading, name_variable, name) &&
                 cJSON_AddStringToObject(reading->mapped->primaries, asked, model) != NULL;
    }
    spisor_memory_release(name_variable);
    spisor_memory_release(model_variable);
    return handed;
}

static int holds_text(const cJSON *texts, const char *text) {
    const cJSON *held;
    cJSON_ArrayForEach(held, texts) {
        if (strcmp(held->valuestring, text) == 0) {
            return 1;
        }
    }
    return 0;
}

/** Adds the model id of every entry of chain that can be sent to the mapped ones, each once; 0 when memory runs out. */
static int note_mapped(const map_reading *reading, const cJSON *chain) {
    const cJSON *entry;
    cJSON_ArrayForEach(entry, chain) {
        const char *model = spisor_model_map_is_own_login(entry) ? NULL : runtime_json_text(entry, "model");
        if (model != NULL && runtime_is_sendable_text(model) && !holds_text(reading->mapped->ids, model) &&
            !cJSON_AddItemToArray(reading->mapped->ids, cJSON_CreateString(model))) {
            return 0;
        }
    }
    return 1;
}

/** Notes the slot of chain, which holds the application's own login, with the models beside it; 0 when memory runs out. */
static int note_own_login(const map_reading *reading, const cJSON *chain) {
    cJSON *beside = cJSON_AddArrayToObject(reading->mapped->own_login, chain->string);
    const cJSON *entry;
    cJSON_ArrayForEach(entry, chain) {
        const char *model = spisor_model_map_is_own_login(entry) ? NULL : runtime_json_text(entry, "model");
        if (model != NULL && runtime_is_sendable_text(model) && !cJSON_AddItemToArray(beside, cJSON_CreateString(model))) {
            return 0;
        }
    }
    return beside != NULL;
}

/** Hands one slot of the map, or warns why it was skipped; 0 when memory runs out. */
static int hand_slot(const map_reading *reading, const cJSON *chain) {
    int is_default = strcmp(chain->string, DEFAULT_SLOT) == 0;
    const cJSON *primary = spisor_model_map_primary(chain);
    if (!is_default && !is_tier_name(chain->string)) {
        return warn(reading, chain->string, " is not letters, digits and _ alone, so it was skipped");
    }
    if (!spisor_model_map_is_chain(chain)) {
        return warn(reading, chain->string, " holds no list of {provider, model, name}, so it was skipped");
    }
    if (spisor_model_map_holds_own_login(chain)) {
        return note_mapped(reading, chain) && note_own_login(reading, chain);
    }
    return note_mapped(reading, chain) &&
           (primary == NULL || hand_primary(reading, is_default ? NULL : chain->string, chain->string, primary));
}

/** Hands every slot of the stored map, the default last; 0 when memory runs out. */
static int hand_map(const map_reading *reading, const cJSON *map) {
    const cJSON *chain;
    if (map == NULL) {
        return 1;
    }
    if (!cJSON_IsObject(map)) {
        return warn(reading, NULL, " holds no object of tiers to lists of models, so no models were handed");
    }
    cJSON_ArrayForEach(chain, map) {
        if (strcmp(chain->string, DEFAULT_SLOT) != 0 && !hand_slot(reading, chain)) {
            return 0;
        }
    }
    chain = member(map, DEFAULT_SLOT);
    return chain == NULL || hand_slot(reading, chain);
}

static int note_setting(const map_reading *reading) {
    const char *parts[4] = {"the setting ", reading->key, " of ", reading->plugin};
    reading->mapped->setting = runtime_cache_text(parts, 4);
    return reading->mapped->setting != NULL;
}

static int warn_of_doubt(const map_reading *reading, const char *why) {
    const char *parts[3] = {" could not be read, as ", why == NULL ? "its settings are damaged" : why, ", so no models were handed"};
    char *problem = runtime_cache_text(parts, 3);
    int warned = problem != NULL && warn(reading, NULL, problem);
    spisor_memory_release(problem);
    return warned;
}

static int warn_because(const map_reading *reading, const char *what, const char *why) {
    const char *parts[2] = {what, why == NULL ? "" : why};
    char *problem = runtime_cache_text(parts, 2);
    int warned = problem != NULL && warn(reading, NULL, problem);
    spisor_memory_release(problem);
    return warned;
}

/** Has a remembered setting noted however it was stored, warning when it cannot be or is lost; 0 when memory runs out. */
static int remember_setting(const map_reading *reading, const runtime_config_request *request, const cJSON *value) {
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    char *why = NULL;
    int is_lost = 0;
    spisor_status status = runtime_remember_stored_setting(request, &refusal);
    int told = status != SPISOR_OUT_OF_MEMORY &&
               (status == SPISOR_OK || warn_because(reading, " could not be noted as set: ", refusal.detail)) &&
               runtime_tell_lost_setting(request, value, &why, &is_lost) == SPISOR_OK &&
               (why != NULL || runtime_tell_replaced_setting(request, &why) == SPISOR_OK) &&
               (why == NULL || warn_because(reading, ": ", why));
    spisor_refusal_release(&refusal);
    spisor_memory_release(why);
    return told;
}

/** Reads the stored map of the front door whose manifest is `manifest` and hands it; 0 when memory runs out. */
static int hand_stored_map(const runtime_front_door_places *places, const cJSON *manifest, map_reading *reading) {
    runtime_config_request request = runtime_config_request_of(places->loader_home, places->portable);
    spisor_refusal doubt = SPISOR_INIT(spisor_refusal);
    cJSON *map = NULL;
    int seen = 0;
    int handed = 0;
    request.plugin = reading->plugin;
    request.config = member(manifest, "config");
    request.access = member(manifest, "access");
    request.settings = member(manifest, "settings");
    request.key = reading->key;
    spisor_status status = runtime_config_sure_value(&request, &seen, &map, &doubt);
    if (status == SPISOR_OK) {
        reading->claimed = cJSON_CreateObject();
        handed = reading->claimed != NULL && note_setting(reading) && remember_setting(reading, &request, map) &&
                 hand_map(reading, map);
        cJSON_Delete(reading->claimed);
    } else if (status != SPISOR_OUT_OF_MEMORY) {
        handed = warn_of_doubt(reading, doubt.detail);
    }
    spisor_refusal_release(&doubt);
    cJSON_Delete(map);
    return handed;
}

int runtime_mapped_models_init(runtime_mapped_models *mapped) {
    *mapped = (runtime_mapped_models){cJSON_CreateArray(), cJSON_CreateObject(), NULL, cJSON_CreateObject()};
    return mapped->ids != NULL && mapped->primaries != NULL && mapped->own_login != NULL;
}

void runtime_mapped_models_end(runtime_mapped_models *mapped) {
    cJSON_Delete(mapped->ids);
    cJSON_Delete(mapped->primaries);
    cJSON_Delete(mapped->own_login);
    spisor_memory_release(mapped->setting);
}

const char *runtime_fallback_slot(const runtime_mapped_models *mapped, const cJSON *tiers) {
    const cJSON *primary = member(mapped->primaries, DEFAULT_SLOT);
    const cJSON *tier;
    cJSON_ArrayForEach(tier, tiers) {
        primary = primary == NULL ? member(mapped->primaries, tier->valuestring) : primary;
    }
    primary = primary == NULL ? mapped->primaries->child : primary;
    return primary == NULL ? NULL : primary->string;
}

const char *runtime_fallback_model(const runtime_mapped_models *mapped, const cJSON *tiers) {
    const char *slot = runtime_fallback_slot(mapped, tiers);
    return slot == NULL ? cJSON_GetStringValue(mapped->ids->child) : runtime_json_text(mapped->primaries, slot);
}

int runtime_front_door_models(const runtime_front_door_places *places, const char *loader_id, const cJSON *standard,
                              cJSON *models, runtime_mapped_models *mapped, cJSON *warnings, cJSON **refusal) {
    const cJSON *variables = member(member(member(standard, "application"), "proxy"), "modelVariables");
    map_reading reading = {cJSON_GetStringValue(cJSON_GetArrayItem(member(standard, "plugins"), 0)), NULL, variables,
                           models, mapped, NULL, warnings};
    int out_of_memory = 0;
    char *version;
    cJSON *manifest;
    int handed;
    *refusal = NULL;
    if (!cJSON_IsObject(variables)) {
        return 1;
    }
    version = reading.plugin == NULL ? NULL : running_version(places->state, loader_id, reading.plugin, &out_of_memory);
    if (version == NULL) {
        if (!out_of_memory) {
            const char *parts[2] = {loader_id, "'s front door has no live run to read its model map from"};
            *refusal = runtime_cache_refusal(parts, 2, RELAUNCH_FIX);
        }
        return 0;
    }
    manifest = located_manifest(places->cache, reading.plugin, version, loader_id, refusal);
    spisor_memory_release(version);
    reading.key = setting_key(member(member(manifest, "frontDoor"), "modelMap"));
    if (manifest != NULL && reading.key == NULL) {
        *refusal = no_model_map_refusal(reading.plugin, loader_id);
    }
    handed = reading.key != NULL && hand_stored_map(places, manifest, &reading);
    cJSON_Delete(manifest);
    return handed;
}
