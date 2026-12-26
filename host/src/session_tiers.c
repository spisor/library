#include "session_tiers.h"

#include <string.h>

#include "front_door_listing.h"
#include "front_door_models.h"
#include "json_members.h"
#include "paths.h"
#include "sendable_text.h"
#include "session_variables.h"
#include "spisor/allocation.h"
#include "environment_names.h"

#define ANSWER_DEADLINE_MILLISECONDS 3000

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int is_set(const cJSON *environment, const char *name) {
    return spisor_environment_variable(environment, name, RUNTIME_HOST_IS_WINDOWS) != NULL;
}

/** What a tier left out is asked and weighed with. */
typedef struct tier_question {
    const cJSON *variables;
    const char *base_url;
    const runtime_model_sizes *sizes;
    session_models *models;
} tier_question;

static int is_own(const char *model, const char *own_models) {
    return own_models != NULL && strncmp(model, own_models, strlen(own_models)) == 0;
}

static int holds(const cJSON *ids, const char *model) {
    const cJSON *held;
    cJSON_ArrayForEach(held, ids) {
        if (strcmp(held->valuestring, model) == 0) {
            return 1;
        }
    }
    return 0;
}

/** The longest reply a request of the session may ask for: the limit set for it, else the smallest a mapped model states. */
static double reply_limit(const cJSON *environment, const cJSON *declared, const tier_question *question) {
    const char *name = runtime_json_text(member(declared, "output"), "variable");
    double limit = name == NULL ? 0 : host_token_count(environment, name);
    const cJSON *id;
    if (limit > 0) {
        return limit;
    }
    cJSON_ArrayForEach(id, question->models->ids) {
        double output = runtime_told_size(question->sizes, declared, id->valuestring).output;
        limit = output > 0 && (limit == 0 || output < limit) ? output : limit;
    }
    return limit;
}

/** Whether a model the user did not map is known to take every request the session's limits allow. */
static int reaches_limits(const cJSON *environment, const tier_question *question, const char *model) {
    const cJSON *declared = member(question->variables, "window");
    if (declared == NULL) {
        return 1;
    }
    runtime_smallest_model size = runtime_told_size(question->sizes, declared, model);
    double window = host_token_count(environment, runtime_json_text(declared, "variable"));
    return window > 0 && size.window >= window &&
           (size.output == 0 || size.output >= reply_limit(environment, declared, question));
}

/** The model to hand a tier that `answering` would answer: itself, or the fallback for one too small and not mapped. */
static const char *model_to_hand(const cJSON *environment, const tier_question *question, const char *answering) {
    const session_models *models = question->models;
    return models->fallback == NULL || holds(models->ids, answering) || reaches_limits(environment, question, answering)
               ? answering
               : models->fallback;
}

/** Sets the variable name_template names for tier to model unless it is set; 0 when memory runs out. */
static int add_tier_variable(cJSON *environment, const char *name_template, const char *tier, const char *model) {
    char *name = name_template == NULL ? NULL : runtime_tier_variable(name_template, tier);
    int added = name_template == NULL ||
                (name != NULL && (is_set(environment, name) || cJSON_AddStringToObject(environment, name, model) != NULL));
    spisor_memory_release(name);
    return added;
}

/** Sets tier's variables unless they are set, to what it is asked by and what is shown; 0 when memory runs out. */
static int name_tier(cJSON *environment, const tier_question *question, const char *tier, const char *asked, const char *shown) {
    return add_tier_variable(environment, runtime_json_text(question->variables, "tierModel"), tier, asked) &&
           add_tier_variable(environment, runtime_json_text(question->variables, "tierModelName"), tier, shown);
}

static int holds_own_login(const session_models *models) {
    return cJSON_GetArraySize(models->own_login) > 0;
}

/** Whether what answers tier may be the own login, by its own slot, matched whatever its case, or by the default one. */
static int may_reach_own_login(const session_models *models, const char *tier) {
    return cJSON_GetObjectItem(models->own_login, tier) != NULL ||
           cJSON_GetObjectItemCaseSensitive(models->own_login, "default") != NULL;
}

static int is_left_open(const session_models *models) {
    return models->awaited != NULL && models->fallback == NULL && !holds_own_login(models);
}

static int note_answering(session_models *models, const char *model) {
    return holds(models->ids, model) || cJSON_AddItemToArray(models->ids, cJSON_CreateString(model));
}

/** Leaves tier to the front door, what answers it now, NULL for nothing, counting all the same. */
static int leave_open(cJSON *environment, const tier_question *question, const char *tier, const char *answering) {
    question->models->is_open = 1;
    return name_tier(environment, question, tier, tier, tier) &&
           (answering == NULL || note_answering(question->models, answering));
}

/** What the front door is asked by for tier, which `answering` answers now, so that model does. */
static const char *asked_by(const session_models *models, const char *tier, const char *answering, const char *model) {
    int is_fallback = models->fallback != NULL && strcmp(model, models->fallback) == 0;
    if (strcmp(model, answering) == 0 && models->awaited == NULL) {
        return tier;
    }
    return is_fallback && models->fallback_slot != NULL ? models->fallback_slot : model;
}

/** Has model answer tier, which joins those that answer when the user mapped none; 0 when memory runs out. */
static int hand_tier(cJSON *environment, const tier_question *question, const char *tier, const char *answering) {
    session_models *models = question->models;
    const char *model = model_to_hand(environment, question, answering);
    models->are_settled = models->awaited != NULL;
    return name_tier(environment, question, tier, asked_by(models, tier, answering, model), model) &&
           (models->fallback != NULL || note_answering(models, model));
}

static int add_answering_model(cJSON *environment, const tier_question *question, const char *tier) {
    cJSON *answer = question->base_url == NULL
                        ? NULL
                        : runtime_front_door_model(question->base_url, runtime_json_text(question->variables, "listing"), tier,
                                             ANSWER_DEADLINE_MILLISECONDS);
    const char *model = runtime_json_text(answer, "id");
    int added = 1;
    if (model != NULL && is_own(model, runtime_json_text(question->variables, "ownModels"))) {
        question->models->has_own = 1;
    } else if (is_left_open(question->models)) {
        added = leave_open(environment, question, tier, model != NULL && runtime_is_sendable_text(model) ? model : NULL);
    } else if (model != NULL && runtime_is_sendable_text(model)) {
        added = hand_tier(environment, question, tier, model);
    }
    cJSON_Delete(answer);
    return added;
}

int host_add_unmapped_tiers(cJSON *environment, const cJSON *standard, const char *base_url,
                            const runtime_model_sizes *sizes, session_models *models) {
    const cJSON *variables = member(member(member(standard, "application"), "proxy"), "modelVariables");
    tier_question question = {variables, base_url, sizes, models};
    const cJSON *tier;
    models->has_own = models->has_own || holds_own_login(models);
    cJSON_ArrayForEach(tier, member(variables, "tiers")) {
        char *name = runtime_tier_variable(runtime_json_text(variables, "tierModel"), tier->valuestring);
        int is_left_out = name != NULL && !is_set(environment, name) && !may_reach_own_login(models, tier->valuestring);
        int failed = name == NULL ||
                     (is_left_out && !add_answering_model(environment, &question, tier->valuestring));
        spisor_memory_release(name);
        if (failed) {
            return 0;
        }
    }
    return 1;
}
