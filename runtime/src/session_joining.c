#include "session_joining.h"

#include <math.h>
#include <string.h>

#include "alive_stamp.h"
#include "json_members.h"
#include "session_repairs.h"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

double runtime_run_of(const runtime_layer_look *look) {
    double started = runtime_number_or_nan(look->record, "started");
    double run = isnan(started) ? runtime_number_or_nan(look->record, "pid") : started;
    return isnan(run) ? 0 : run;
}

int runtime_is_unreached_by(const runtime_layer_look *front, const char *language) {
    return member(member(member(front->record, "session"), "without"), language) != NULL;
}

/** Whether the ready layer last seen as look imports from endpoint. */
static int imports(const runtime_layer_look *look, const char *endpoint) {
    const cJSON *import;
    cJSON_ArrayForEach(import, member(member(look->record, "session"), "imports")) {
        if (look->life == LAYER_READY && cJSON_IsString(import) && strcmp(import->valuestring, endpoint) == 0) {
            return 1;
        }
    }
    return 0;
}

int runtime_is_reached(const launch_session *session, const cJSON *wire, const cJSON *layer) {
    const char *language = runtime_json_text(layer, "language");
    const char *endpoint = runtime_layer_endpoint(wire, language);
    const cJSON *front = session->layers->child;
    const cJSON *other;
    int serves = 0;
    int reached = endpoint == NULL;
    cJSON_ArrayForEach(other, session->layers) {
        runtime_layer_look look;
        runtime_look_at_layer(session->place->state, runtime_layer_identity(other), &look);
        serves = serves || (other == front && look.life == LAYER_READY);
        reached = reached || (imports(&look, endpoint) && !runtime_is_unreached_by(&look, language));
        runtime_end_look(&look);
    }
    return serves && reached;
}

int runtime_has_not_joined(const launch_session *session, const cJSON *wire, const cJSON *layer) {
    const char *language = runtime_json_text(layer, "language");
    double replaces = runtime_repair_time(wire, language, "replaces");
    runtime_layer_look front;
    if (runtime_repair_of(wire, language) != RUNTIME_REPAIR_NONE) {
        return 0;
    }
    int serves = runtime_look_at_layer(session->place->state, runtime_layer_identity(session->layers->child), &front) &&
                 front.life == LAYER_READY;
    int has_not = serves && (runtime_run_of(&front) == replaces || runtime_is_unreached_by(&front, language));
    runtime_end_look(&front);
    return has_not;
}
