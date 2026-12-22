#include "session_tiers.h"

#include <string.h>

#include "front_door_listing.h"
#include "front_door_models.h"
#include "json_members.h"
#include "paths.h"
#include "sendable_text.h"
#include "spisor/allocation.h"
#include "user_home.h"

#define ANSWER_DEADLINE_MILLISECONDS 3000

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int is_set(const cJSON *environment, const char *name) {
    return runtime_environment_variable(environment, name, RUNTIME_HOST_IS_WINDOWS) != NULL;
}

/** Whether model can be handed: an id that can be sent and is none of the application's own. */
static int is_handed(const char *model, const char *own_models) {
    return model != NULL && runtime_is_sendable_text(model) &&
           (own_models == NULL || strncmp(model, own_models, strlen(own_models)) != 0);
}

static int note_mapped(cJSON *mapped, const char *model) {
    const cJSON *held;
    cJSON_ArrayForEach(held, mapped) {
        if (strcmp(held->valuestring, model) == 0) {
            return 1;
        }
    }
    return cJSON_AddItemToArray(mapped, cJSON_CreateString(model));
}

/** Sets the variable name_template names for tier to model unless it is set; 0 when memory runs out. */
static int add_tier_variable(cJSON *environment, const char *name_template, const char *tier, const char *model) {
    char *name = name_template == NULL ? NULL : runtime_tier_variable(name_template, tier);
    int added = name_template == NULL ||
                (name != NULL && (is_set(environment, name) || cJSON_AddStringToObject(environment, name, model) != NULL));
    spisor_memory_release(name);
    return added;
}

static int add_answering_model(cJSON *environment, const cJSON *variables, const char *base_url, const char *tier,
                               cJSON *mapped) {
    cJSON *answering = runtime_front_door_model(base_url, runtime_json_text(variables, "listing"), tier,
                                                ANSWER_DEADLINE_MILLISECONDS);
    const char *model = runtime_json_text(answering, "id");
    int added = !is_handed(model, runtime_json_text(variables, "ownModels")) ||
                (add_tier_variable(environment, runtime_json_text(variables, "tierModel"), tier, model) &&
                 add_tier_variable(environment, runtime_json_text(variables, "tierModelName"), tier, model) &&
                 note_mapped(mapped, model));
    cJSON_Delete(answering);
    return added;
}

int host_add_unmapped_tiers(cJSON *environment, const cJSON *standard, const char *base_url, cJSON *mapped) {
    const cJSON *variables = member(member(member(standard, "application"), "proxy"), "modelVariables");
    const cJSON *tier;
    cJSON_ArrayForEach(tier, member(variables, "tiers")) {
        char *name = runtime_tier_variable(runtime_json_text(variables, "tierModel"), tier->valuestring);
        int is_left_out = name != NULL && !is_set(environment, name);
        int failed = name == NULL ||
                     (is_left_out && !add_answering_model(environment, variables, base_url, tier->valuestring, mapped));
        spisor_memory_release(name);
        if (failed) {
            return 0;
        }
    }
    return 1;
}
