#include "session_compaction.h"

#include <math.h>
#include <stdio.h>

#include "refusal_json.h"
#include "front_door_window.h"
#include "json_members.h"
#include "paths.h"
#include "spisor/allocation.h"
#include "environment_names.h"

/** What a conversation may hold for a model to take it over, and how the application is told. */
typedef struct shortening {
    double most;
    double window;
    double percent;
} shortening;

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static double number(const cJSON *object, const char *name) {
    const cJSON *value = member(object, name);
    return cJSON_IsNumber(value) ? value->valuedouble : 0;
}

static int is_set(const cJSON *environment, const char *name) {
    return spisor_environment_variable(environment, name, RUNTIME_HOST_IS_WINDOWS) != NULL;
}

static int add_count(cJSON *environment, const char *name, double count) {
    char text[32];
    snprintf(text, sizeof text, "%.0f", count);
    return name == NULL || is_set(environment, name) || cJSON_AddStringToObject(environment, name, text) != NULL;
}

/**
 * The smallest model that stands beside the own login, its id NULL for none; 0 when memory runs out. What it counts with
 * was warned of with the limits.
 */
static int smallest_beside(const session_facts *facts, const cJSON *window, runtime_smallest_model *smallest) {
    cJSON *ignored = cJSON_CreateArray();
    const cJSON *beside;
    int found = ignored != NULL;
    *smallest = (runtime_smallest_model){NULL, 0, 0};
    cJSON_ArrayForEach(beside, facts->models->own_login) {
        runtime_smallest_model one = {NULL, 0, 0};
        found = found && runtime_smallest_window(&facts->sizes, window, beside, &one, ignored);
        if (found && one.id != NULL && (smallest->id == NULL || one.window < smallest->window)) {
            *smallest = one;
        }
    }
    cJSON_Delete(ignored);
    return found;
}

static shortening shortening_for(const cJSON *window, const runtime_smallest_model *smallest) {
    const cJSON *declared = member(window, "compaction");
    double reply = floor(smallest->window * number(member(window, "output"), "share"));
    double kept = number(declared, "kept");
    double percent_kept = number(declared, "percentKept");
    double least = number(declared, "least");
    if (smallest->output > 0 && smallest->output < reply) {
        reply = smallest->output;
    }
    shortening found = {fmax(smallest->window - reply - (kept - percent_kept), 1), 0, 0};
    found.window = found.most + kept;
    if (found.window < least) {
        found.window = least;
        found.percent = fmin(fmax(floor(100 * found.most / (least - percent_kept)), 1), 100);
    }
    return found;
}

static int warn(cJSON *warnings, const char *const *parts, size_t count) {
    char *warning = spisor_joined_text(parts, count);
    int added = warning != NULL && cJSON_AddItemToArray(warnings, cJSON_CreateString(warning));
    spisor_memory_release(warning);
    return added;
}

/** From how many tokens on a conversation is shortened, with the percentage the user set, 0 for none. */
static double end_of(const shortening *found, const cJSON *declared, double users_percent) {
    double most = found->window - number(declared, "kept");
    double share = floor(users_percent * (found->window - number(declared, "percentKept")) / 100);
    return users_percent > 0 && share < most ? share : found->percent > 0 && users_percent == 0 ? found->most : most;
}

/** Says that the percentage the user set lets a conversation outgrow the model id, and which one does not. */
static int warn_of_percent(cJSON *warnings, const char *variable, const char *id, double percent) {
    char most[32];
    const char *parts[7] = {"a conversation on your own login can outgrow ", id, ", which then cannot take over from it, as you set ",
                            variable, ": set it to ", most, " or less, or put a model with a larger context there"};
    snprintf(most, sizeof most, "%.0f", percent);
    return warn(warnings, parts, 7);
}

static int warn_of_shortening(cJSON *warnings, const cJSON *standard, const char *variable, const char *id, double most) {
    char tokens[32];
    const char *parts[8] = {runtime_json_text(member(standard, "application"), "label"),
                            " shortens a conversation on your own login once it holds about ", tokens, " tokens, so that ", id,
                            " can take over from it: for longer ones put a model with a larger context there, or set ", variable,
                            " yourself"};
    snprintf(tokens, sizeof tokens, "%.0f", most < 1000 ? most : floor(most / 1000) * 1000);
    return warn(warnings, parts, 8);
}

int host_add_compaction(cJSON *environment, const cJSON *standard, const session_facts *facts, cJSON *warnings) {
    const cJSON *window = member(member(member(member(standard, "application"), "proxy"), "modelVariables"), "window");
    const cJSON *declared = member(window, "compaction");
    const char *variable = runtime_json_text(declared, "variable");
    runtime_smallest_model smallest;
    if (variable == NULL || is_set(environment, variable)) {
        return 1;
    }
    if (!smallest_beside(facts, window, &smallest)) {
        return 0;
    }
    shortening found = smallest.id == NULL ? (shortening){0, 0, 0} : shortening_for(window, &smallest);
    if (smallest.id == NULL || found.window >= number(declared, "unneededFrom")) {
        return 1;
    }
    const char *percent_variable = runtime_json_text(declared, "percentVariable");
    double end = end_of(&found, declared, host_token_count(environment, percent_variable));
    return add_count(environment, variable, found.window) &&
           (found.percent == 0 || add_count(environment, percent_variable, found.percent)) &&
           (end > found.most ? warn_of_percent(warnings, percent_variable, smallest.id, found.percent)
                             : warn_of_shortening(warnings, standard, variable, smallest.id, end));
}
