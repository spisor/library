#include "session_standing.h"

#include <math.h>
#include <string.h>

#include "alive_stamp.h"
#include "allocation.h"
#include "cache_folders.h"
#include "cache_refusal.h"
#include "file_times.h"
#include "holders.h"
#include "hosts_layers.h"
#include "json_members.h"
#include "layer_look.h"
#include "runtime/session.h"
#include "session_list.h"
#include "session_repairs.h"
#include "session_wire.h"
#include "thread.h"

#define UNREAD_FIX "install it again or disable it, then close every window and start again"
#define ENABLED_SINCE "it was enabled after this session began"
#define DISABLED_SINCE "it was disabled while this session was open"
#define SWITCHED_OFF "it is switched off"
#define NOT_RUN "this session goes on without it"
#define NO_SESSION_FIX "close every window and start again"
/** How long a layer that ended counts as looked after without a word of it, as whoever watches looks every second. */
#define UNNOTED_MILLISECONDS 10000.0
/** How long a repair nobody renews yet counts as kept, as a window that opens renews it only once it watches. */
#define UNKEPT_MILLISECONDS 60000.0

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int lists(const cJSON *texts, const char *text) {
    const cJSON *each;
    cJSON_ArrayForEach(each, texts) {
        if (cJSON_IsString(each) && strcmp(each->valuestring, text) == 0) {
            return 1;
        }
    }
    return 0;
}

/** How one plugin stands, `reason` freed. */
typedef struct standing {
    runtime_session_state state;
    char *reason;
} standing;

/** `the <language> layer <what>`; its reason is NULL when memory runs out. */
static standing of_layer(runtime_session_state state, const char *language, const char *what) {
    const char *parts[4] = {"the ", language, " layer ", what};
    return (standing){state, runtime_cache_text(parts, 4)};
}

static standing as_told(runtime_session_state state, const char *text) {
    return (standing){state, runtime_cache_text(&text, 1)};
}

/** Whether somebody still brings the layer back: a repair is renewed for as long as a window watches it. */
static int is_repaired(const cJSON *wire, const char *language) {
    double now = runtime_clock_milliseconds();
    if (!isnan(runtime_repair_time(wire, language, "until"))) {
        return runtime_is_repair_kept(wire, language, now);
    }
    double started = runtime_repair_time(wire, language, "started");
    double due = runtime_repair_time(wire, language, "due");
    double since = isnan(started) ? due : started;
    return isnan(since) || now - since < UNKEPT_MILLISECONDS;
}

static standing standing_again(const cJSON *wire, const char *language) {
    const char *why = runtime_layer_why(wire, language);
    int ended = runtime_layer_ends(wire, language, runtime_now_milliseconds()) > 0;
    if (why == NULL || !is_repaired(wire, language)) {
        return of_layer(RUNTIME_SESSION_GIVEN_UP, language, "is not there and nobody starts it again");
    }
    return of_layer(ended ? RUNTIME_SESSION_PAUSED : RUNTIME_SESSION_LATE, language, why);
}

static standing standing_away(const cJSON *wire, const char *language) {
    const char *why = runtime_layer_why(wire, language);
    runtime_absence_cause cause = runtime_layer_cause(wire, language);
    runtime_session_state state = cause == RUNTIME_ABSENT_GIVEN_UP          ? RUNTIME_SESSION_GIVEN_UP
                                  : cause == RUNTIME_ABSENT_COULD_NOT_START ? RUNTIME_SESSION_COULD_NOT_START
                                                                            : RUNTIME_SESSION_LEFT_OUT;
    return of_layer(state, language, why == NULL ? "takes no part in this session" : why);
}

/** Whether the run that wrote record runs the plugin; so does one that names no plugins. */
static int is_run_by(const cJSON *record, const char *id) {
    const cJSON *plugins = member(member(member(record, "session"), "run"), "plugins");
    return plugins == NULL || member(plugins, id) != NULL;
}

/** Whether the run that tells is connected to what language's layer listens at. */
static int is_connected(const runtime_session_view *view, const cJSON *wire, const char *language) {
    const char *endpoint = runtime_layer_endpoint(wire, language);
    return endpoint != NULL && lists(member(view->connected, "imports"), endpoint) &&
           member(member(view->connected, "without"), language) == NULL;
}

/**
 * The latest a layer can have run, NaN when nothing tells: a check after it last said so, or as it published its record.
 *
 * @implNote The record alone tells when it became ready, which for one that ran for long is long before it ended.
 */
static double last_alive(const char *state, const char *identity, const runtime_layer_look *look) {
    char *problem = NULL;
    char *path = runtime_holders_path(state, identity, RUNTIME_JSON_EXTENSION, &problem);
    runtime_holders_record holders = runtime_no_holders();
    double published = runtime_number_or_nan(look->record, "publishedAt");
    double said = path != NULL && runtime_read_holders(path, &holders) ? holders.alive_at + holders.check_milliseconds : NAN;
    runtime_free_holders(&holders);
    spisor_memory_release(path);
    spisor_memory_release(problem);
    return fmax(said, published);
}

/** A layer that ended and that nothing was noted of yet, or never will be. */
static standing standing_ended(const char *state, const char *identity, const char *language,
                               const runtime_layer_look *look) {
    double alive = last_alive(state, identity, look);
    int is_recent = !isnan(alive) && runtime_now_milliseconds() - alive < UNNOTED_MILLISECONDS;
    return is_recent ? of_layer(RUNTIME_SESSION_PAUSED, language, "ended just now")
                     : of_layer(RUNTIME_SESSION_GIVEN_UP, language, "ended and nobody starts it again");
}

static standing standing_seen(const runtime_session_view *view, const cJSON *wire, const char *identity, const char *language,
                              const char *id, const runtime_layer_look *look) {
    switch (look->life) {
        case LAYER_READY:
            return !is_run_by(look->record, id) ? as_told(RUNTIME_SESSION_LEFT_OUT, NOT_RUN)
                   : is_connected(view, wire, language)
                       ? of_layer(RUNTIME_SESSION_SERVES, language, "serves")
                       : of_layer(RUNTIME_SESSION_NOT_REACHED, language, "is ready and joins once the running answers are done");
        case LAYER_STARTING:
            return of_layer(RUNTIME_SESSION_STARTING, language, "is still starting");
        case LAYER_SILENT:
            return of_layer(RUNTIME_SESSION_PAUSED, language, "has not said for a while that it runs");
        case LAYER_NEWER:
            return of_layer(RUNTIME_SESSION_NOT_REACHED, language, "is run by a newer version");
        default:
            return standing_ended(view->state, identity, language, look);
    }
}

/** How the layer of language beside the run's own stands; its reason is NULL when memory runs out. */
static standing standing_beside(const runtime_session_view *view, const cJSON *wire, const char *language, const char *id) {
    runtime_repair_state repair = runtime_repair_of(wire, language);
    if (repair != RUNTIME_REPAIR_NONE) {
        return repair == RUNTIME_REPAIR_AGAIN ? standing_again(wire, language) : standing_away(wire, language);
    }
    char *identity = runtime_run_identity(view->loader_id, language, view->front_door);
    runtime_layer_look look;
    standing found = {RUNTIME_SESSION_LEFT_OUT, NULL};
    if (identity != NULL) {
        found = runtime_look_at_layer(view->state, identity, &look) ? standing_seen(view, wire, identity, language, id, &look)
                                                                    : found;
        runtime_end_look(&look);
    }
    spisor_memory_release(identity);
    return found;
}

/** @implNote A run judges its own plugins by what it was told, never by a record, which can be its anchor's. */
static standing standing_here(const runtime_session_view *view, const char *id) {
    const char *why = runtime_json_text(view->failed, id);
    if (member(view->own, id) == NULL) {
        return as_told(RUNTIME_SESSION_LEFT_OUT, NOT_RUN);
    }
    if (!view->is_active) {
        return of_layer(RUNTIME_SESSION_STARTING, view->language, "is still starting");
    }
    return why != NULL ? as_told(RUNTIME_SESSION_COULD_NOT_START, why)
                       : of_layer(RUNTIME_SESSION_SERVES, view->language, "serves");
}

static cJSON *no_session_refusal(const char *id, const char *language) {
    const char *parts[4] = {id, " runs in the ", language,
                            " layer, but its session has no record that can be read and says how it stands"};
    return runtime_cache_refusal(parts, 4, NO_SESSION_FIX);
}

static cJSON *unread_refusal(const char *id, const char *why) {
    const char *parts[3] = {id, ": it cannot be told what it provides, since ", why};
    return runtime_cache_refusal(parts, 3, UNREAD_FIX);
}

/** Adds that id stands so to told, freeing its reason; 0 when memory ran out. */
static int add_standing(cJSON *told, const char *id, standing found) {
    cJSON *entry = found.reason == NULL ? NULL : cJSON_CreateObject();
    int added = entry != NULL && cJSON_AddStringToObject(entry, "id", id) != NULL &&
                cJSON_AddNumberToObject(entry, "state", found.state) != NULL &&
                cJSON_AddStringToObject(entry, "reason", found.reason) != NULL && cJSON_AddItemToArray(told, entry);
    if (!added) {
        cJSON_Delete(entry);
    }
    spisor_memory_release(found.reason);
    return added;
}

/** Adds how a plugin the session began with stands, when it provides service; 0 with *refusal set or out of memory. */
static int add_planned(const runtime_session_view *view, const cJSON *wire, const cJSON *described, const char *service,
                       cJSON *told, cJSON **refusal) {
    const char *id = described->string;
    const char *language = runtime_json_text(described, "language");
    const char *unread = runtime_json_text(described, "unread");
    if (unread != NULL) {
        *refusal = unread_refusal(id, unread);
        return 0;
    }
    if (!runtime_session_provides(described, service)) {
        return 1;
    }
    const char *absent = runtime_json_text(described, "absent");
    if (absent != NULL) {
        return add_standing(told, id, as_told(RUNTIME_SESSION_LEFT_OUT, absent));
    }
    int is_own = strcmp(language, view->language) == 0;
    int is_disabled = view->chosen != NULL && member(view->chosen, id) == NULL;
    if (!is_own && wire == NULL && !is_disabled) {
        *refusal = no_session_refusal(id, language);
        return 0;
    }
    standing found = is_own         ? standing_here(view, id)
                     : wire == NULL ? as_told(RUNTIME_SESSION_LEFT_OUT, DISABLED_SINCE)
                                    : standing_beside(view, wire, language, id);
    if (is_disabled) {
        int runs = found.state == RUNTIME_SESSION_SERVES;
        spisor_memory_release(found.reason);
        found = runs ? as_told(RUNTIME_SESSION_SWITCHED_OFF, SWITCHED_OFF) : as_told(RUNTIME_SESSION_LEFT_OUT, DISABLED_SINCE);
    }
    return add_standing(told, id, found);
}

/** {id: version} of what enabled names and planned does not; NULL when memory runs out. */
static cJSON *enabled_since(const cJSON *planned, const cJSON *enabled) {
    cJSON *since = cJSON_CreateObject();
    const cJSON *entry;
    cJSON_ArrayForEach(entry, enabled) {
        if (since != NULL && member(planned, entry->string) == NULL &&
            cJSON_AddStringToObject(since, entry->string, entry->valuestring) == NULL) {
            cJSON_Delete(since);
            since = NULL;
        }
    }
    return since;
}

/** Adds those of enabled that joined no session yet; 0 when memory runs out. One that cannot be read changes nothing here. */
static int add_enabled_since(const runtime_session_view *view, const cJSON *enabled, const char *service, cJSON *told) {
    cJSON *since = enabled_since(view->planned, enabled);
    cJSON *described = since == NULL ? NULL : runtime_session_describe(view->cache, since, NULL);
    int added = described != NULL;
    const cJSON *each;
    cJSON_ArrayForEach(each, described) {
        added = added && (!runtime_session_provides(each, service) ||
                          add_standing(told, each->string, as_told(RUNTIME_SESSION_ENABLED_SINCE, ENABLED_SINCE)));
    }
    cJSON_Delete(described);
    cJSON_Delete(since);
    return added;
}

cJSON *runtime_session_standing(const runtime_session_view *view, const cJSON *enabled, const char *service,
                                cJSON **refusal) {
    int out_of_memory = 0;
    runtime_session_place place = {view->state, view->loader_id, view->front_door, NULL};
    cJSON *wire = runtime_session_wire(&place, &out_of_memory);
    cJSON *told = out_of_memory ? NULL : cJSON_CreateArray();
    int is_told = told != NULL;
    const cJSON *each;
    *refusal = NULL;
    cJSON_ArrayForEach(each, view->planned) {
        is_told = is_told && add_planned(view, wire, each, service, told, refusal);
    }
    is_told = is_told && add_enabled_since(view, enabled, service, told);
    cJSON_Delete(wire);
    if (!is_told) {
        cJSON_Delete(told);
        return NULL;
    }
    return told;
}
