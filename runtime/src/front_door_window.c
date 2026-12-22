#include "front_door_window.h"

#include <stdio.h>

#include "allocation.h"
#include "cache_refusal.h"
#include "front_door_listing.h"
#include "json_members.h"

#define WINDOW "window"
#define OUTPUT "output"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static double count_of(const cJSON *object, const char *name) {
    const cJSON *count = name == NULL ? NULL : member(object, name);
    return cJSON_IsNumber(count) && count->valuedouble >= 1 ? count->valuedouble : 0;
}

static double listed_window(const cJSON *model, const cJSON *declared) {
    return count_of(model, runtime_json_text(declared, "member"));
}

static double listed_output(const cJSON *model, const cJSON *declared) {
    return count_of(model, runtime_json_text(member(declared, OUTPUT), "member"));
}

static int warn(cJSON *warnings, const char *const *parts, size_t count) {
    char *warning = runtime_cache_text(parts, count);
    int added = warning != NULL && cJSON_AddItemToArray(warnings, cJSON_CreateString(warning));
    spisor_memory_release(warning);
    return added;
}

static int warn_of_unstated(cJSON *warnings, const cJSON *declared, const char *id, const char *tokens) {
    const char *parts[7] = {id, " is mapped, but its provider does not say how large its context is, so ", tokens,
                            " tokens are assumed: state the real size ", runtime_json_text(declared, "stateAs"),
                            ", or set ", runtime_json_text(declared, "variable")};
    return warn(warnings, parts, 7);
}

static int warn_of_unlisted(cJSON *warnings, const cJSON *declared, const char *id, const char *tokens) {
    const char *parts[5] = {id, " is mapped, but no provider has listed it so far, because one is slow or none offers it, so a "
                                "context of ", tokens, " tokens is assumed until a start finds it listed: check the model map, "
                                "start again, or set ", runtime_json_text(declared, "variable")};
    return warn(warnings, parts, 5);
}

static int warn_of_known(cJSON *warnings, const char *id, const char *tokens) {
    const char *parts[4] = {id, " is mapped, but no provider has listed it so far, so its context counts as the ", tokens,
                            " tokens it had at an earlier start"};
    return warn(warnings, parts, 4);
}

/** The size model `id` counts with, a line added for each that is not listed with one; 0 when memory runs out. */
static int size_of(const runtime_model_sizes *sizes, const cJSON *declared, const char *id,
                   runtime_smallest_model *size, cJSON *warnings) {
    const cJSON *listed = runtime_listed_model(sizes->listing, id);
    const cJSON *known = listed == NULL ? member(sizes->known, id) : NULL;
    int is_known = known != NULL && count_of(known, WINDOW) > 0;
    char tokens[32];
    *size = (runtime_smallest_model){id, is_known ? count_of(known, WINDOW) : listed_window(listed, declared),
                                     is_known ? count_of(known, OUTPUT) : listed_output(listed, declared)};
    if (size->window > 0 && !is_known) {
        return 1;
    }
    size->window = is_known ? size->window : count_of(declared, "assumed");
    snprintf(tokens, sizeof tokens, "%.0f", size->window);
    if (sizes->listing == NULL) {
        return 1;
    }
    return is_known ? warn_of_known(warnings, id, tokens)
           : listed == NULL ? warn_of_unlisted(warnings, declared, id, tokens)
                            : warn_of_unstated(warnings, declared, id, tokens);
}

int runtime_smallest_window(const runtime_model_sizes *sizes, const cJSON *declared, const cJSON *mapped,
                            runtime_smallest_model *smallest, cJSON *warnings) {
    const cJSON *id;
    *smallest = (runtime_smallest_model){NULL, 0, 0};
    cJSON_ArrayForEach(id, mapped) {
        runtime_smallest_model size;
        if (!size_of(sizes, declared, id->valuestring, &size, warnings)) {
            return 0;
        }
        if (smallest->id == NULL || size.window < smallest->window) {
            *smallest = size;
        }
    }
    return 1;
}

static int is_noted(const cJSON *noted, double window, double output) {
    return count_of(noted, WINDOW) == window && count_of(noted, OUTPUT) == output;
}

static int note_size(cJSON *known, const char *id, double window, double output) {
    cJSON *size = cJSON_CreateObject();
    int made = size != NULL && cJSON_AddNumberToObject(size, WINDOW, window) != NULL &&
               cJSON_AddNumberToObject(size, OUTPUT, output) != NULL;
    cJSON_DeleteItemFromObjectCaseSensitive(known, id);
    if (!made || !cJSON_AddItemToObject(known, id, size)) {
        cJSON_Delete(size);
        return 0;
    }
    return 1;
}

int runtime_note_sizes(const cJSON *listing, const cJSON *declared, const cJSON *mapped, cJSON *known, int *is_changed,
                       int *is_whole) {
    const cJSON *id;
    *is_changed = 0;
    *is_whole = 1;
    cJSON_ArrayForEach(id, mapped) {
        const cJSON *model = runtime_listed_model(listing, id->valuestring);
        const cJSON *noted = member(known, id->valuestring);
        double window = listed_window(model, declared);
        double output = listed_output(model, declared);
        if (model == NULL) {
            *is_whole = 0;
        } else if (window == 0 && noted != NULL) {
            cJSON_DeleteItemFromObjectCaseSensitive(known, id->valuestring);
            *is_changed = 1;
        } else if (window > 0 && !is_noted(noted, window, output)) {
            *is_changed = 1;
            if (!note_size(known, id->valuestring, window, output)) {
                return 0;
            }
        }
    }
    return 1;
}
