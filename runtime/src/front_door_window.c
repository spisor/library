#include "front_door_window.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "cache_refusal.h"
#include "front_door_listing.h"
#include "json_members.h"

#define WINDOW "window"
#define OUTPUT "output"
#define SMALLEST_KNOWN_WINDOW 1000
#define LARGEST_KNOWN_SIZE 1e9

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

static int is_whole_within(const cJSON *count, double smallest) {
    return cJSON_IsNumber(count) && floor(count->valuedouble) == count->valuedouble && count->valuedouble >= smallest &&
           count->valuedouble <= LARGEST_KNOWN_SIZE;
}

/** The size known of model id, NULL for none or one no model can have. */
static const cJSON *known_size(const cJSON *known, const char *id) {
    const cJSON *size = member(known, id);
    return is_whole_within(member(size, WINDOW), SMALLEST_KNOWN_WINDOW) && is_whole_within(member(size, OUTPUT), 0) ? size
                                                                                                                   : NULL;
}

static int warn(cJSON *warnings, const char *const *parts, size_t count) {
    char *warning = runtime_cache_text(parts, count);
    int added = warning != NULL && cJSON_AddItemToArray(warnings, cJSON_CreateString(warning));
    spisor_memory_release(warning);
    return added;
}

static int warn_of_unstated(cJSON *warnings, const cJSON *declared, const char *id, const char *tokens) {
    const char *parts[8] = {"the provider of ", id, " does not say how large its context is, so ", tokens,
                            " tokens are assumed: state the real size ", runtime_json_text(declared, "stateAs"),
                            ", or set ", runtime_json_text(declared, "variable")};
    return warn(warnings, parts, 8);
}

static int warn_of_unlisted(cJSON *warnings, const cJSON *declared, const char *id, const char *tokens) {
    const char *parts[6] = {"no provider has listed ", id, " so far, because one is slow or none offers it, so a "
                                "context of ", tokens, " tokens is assumed until a start finds it listed: check the model map, "
                                "start again, or set ", runtime_json_text(declared, "variable")};
    return warn(warnings, parts, 6);
}

static int warn_of_known(cJSON *warnings, const char *id, const char *tokens) {
    const char *parts[5] = {"no provider has listed ", id, " so far, so its context counts as the ", tokens,
                            " tokens it had at an earlier start"};
    return warn(warnings, parts, 5);
}

runtime_smallest_model runtime_told_size(const runtime_model_sizes *sizes, const cJSON *declared, const char *id) {
    const cJSON *listed = runtime_listed_model(sizes->listing, id);
    const cJSON *known = listed == NULL ? known_size(sizes->known, id) : NULL;
    return known == NULL ? (runtime_smallest_model){id, listed_window(listed, declared), listed_output(listed, declared)}
                         : (runtime_smallest_model){id, count_of(known, WINDOW), count_of(known, OUTPUT)};
}

/** The size model `id` counts with, a line added for each that is not listed with one; 0 when memory runs out. */
static int size_of(const runtime_model_sizes *sizes, const cJSON *declared, const char *id,
                   runtime_smallest_model *size, cJSON *warnings) {
    const cJSON *listed = runtime_listed_model(sizes->listing, id);
    char tokens[32];
    *size = runtime_told_size(sizes, declared, id);
    int is_known = listed == NULL && size->window > 0;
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

static int holds(const cJSON *ids, const char *id) {
    const cJSON *held;
    cJSON_ArrayForEach(held, ids) {
        if (strcmp(held->valuestring, id) == 0) {
            return 1;
        }
    }
    return 0;
}

int runtime_add_unlisted_known(const runtime_model_sizes *sizes, cJSON *ids) {
    int found = 0;
    const cJSON *known;
    cJSON_ArrayForEach(known, sizes->known) {
        if (known_size(sizes->known, known->string) == NULL || runtime_listed_model(sizes->listing, known->string) != NULL) {
            continue;
        }
        found++;
        if (!holds(ids, known->string) && !cJSON_AddItemToArray(ids, cJSON_CreateString(known->string))) {
            return -1;
        }
    }
    return found;
}

int runtime_forget_other_sizes(cJSON *known, const cJSON *ids) {
    int forgot = 0;
    for (cJSON *size = known->child; size != NULL;) {
        cJSON *next = size->next;
        if (!holds(ids, size->string)) {
            cJSON_Delete(cJSON_DetachItemViaPointer(known, size));
            forgot = 1;
        }
        size = next;
    }
    return forgot;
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
