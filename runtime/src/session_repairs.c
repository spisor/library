#include "session_repairs.h"

#include <math.h>
#include <string.h>

#include "alive_stamp.h"
#include "json_members.h"
#include "session_endpoint.h"

#define REPAIRS "repairs"
#define STATE "state"
#define ENDS "ends"
#define CAUSE "cause"
#define WHY "why"
#define TEXT "text"
#define ENDPOINT "endpoint"
#define MISSED "missed"
#define UNASKED "unasked"
#define MISSED_RUN "missedRun"
#define NOTED "noted"
#define BUILD "build"
#define AGAIN_STATE "again"
#define AWAY_STATE "away"
#define NO_STATE "none"

static const char *const absence_causes[] = {"given up", "could not start", "left out"};

static const char *const repair_times[] = {"due", "started", "ready", "asked", "until", "replaces"};

static cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

const cJSON *runtime_repair_entry(const cJSON *wire, const char *language) {
    return member(member(wire, REPAIRS), language);
}

static runtime_repair_state state_of(const cJSON *entry) {
    const char *state = runtime_json_text(entry, STATE);
    return state == NULL                    ? RUNTIME_REPAIR_NONE
           : strcmp(state, AGAIN_STATE) == 0 ? RUNTIME_REPAIR_AGAIN
           : strcmp(state, AWAY_STATE) == 0  ? RUNTIME_REPAIR_AWAY
                                             : RUNTIME_REPAIR_NONE;
}

runtime_repair_state runtime_repair_of(const cJSON *wire, const char *language) {
    return state_of(runtime_repair_entry(wire, language));
}

double runtime_repair_time(const cJSON *wire, const char *language, const char *name) {
    return runtime_number_or_nan(runtime_repair_entry(wire, language), name);
}

int runtime_is_repair_kept(const cJSON *wire, const char *language, double now) {
    runtime_repair_state state = runtime_repair_of(wire, language);
    return state == RUNTIME_REPAIR_AWAY ||
           (state == RUNTIME_REPAIR_AGAIN && now < runtime_repair_time(wire, language, "until"));
}

const char *runtime_layer_endpoint(const cJSON *wire, const char *language) {
    const cJSON *entry = runtime_repair_entry(wire, language);
    return state_of(entry) == RUNTIME_REPAIR_AGAIN ? runtime_json_text(entry, ENDPOINT)
                                                   : runtime_json_text(member(wire, "endpoints"), language);
}

cJSON *runtime_left_out_layers(const cJSON *wire) {
    cJSON *left_out = cJSON_CreateObject();
    const cJSON *entry;
    cJSON_ArrayForEach(entry, member(wire, REPAIRS)) {
        if (left_out != NULL && state_of(entry) != RUNTIME_REPAIR_NONE &&
            cJSON_AddTrueToObject(left_out, entry->string) == NULL) {
            cJSON_Delete(left_out);
            left_out = NULL;
        }
    }
    return left_out;
}

/** The entry of language, made when there is none; NULL when memory runs out. */
static cJSON *entry_for(cJSON *wire, const char *language) {
    cJSON *repairs = member(wire, REPAIRS);
    repairs = repairs != NULL ? repairs : cJSON_AddObjectToObject(wire, REPAIRS);
    cJSON *entry = member(repairs, language);
    return entry != NULL || repairs == NULL ? entry : cJSON_AddObjectToObject(repairs, language);
}

static int set_text(cJSON *entry, const char *name, const char *text) {
    cJSON_DeleteItemFromObjectCaseSensitive(entry, name);
    return text == NULL || cJSON_AddStringToObject(entry, name, text) != NULL;
}

/** Sets the endpoint at name in object, NULL for none, what an ended run left at the one before removed. */
static int set_endpoint(cJSON *object, const char *name, const char *endpoint) {
    const char *before = runtime_json_text(object, name);
    if (before != NULL && (endpoint == NULL || strcmp(before, endpoint) != 0)) {
        runtime_remove_endpoint(before);
    }
    return set_text(object, name, endpoint);
}

/** Sets the state with its text and endpoint, NULL for none, every time of the one before forgotten. */
static int enter(cJSON *wire, const char *language, const char *state, const char *text, const char *endpoint) {
    cJSON *entry = entry_for(wire, language);
    for (size_t index = 0; entry != NULL && index < sizeof repair_times / sizeof *repair_times; index++) {
        cJSON_DeleteItemFromObjectCaseSensitive(entry, repair_times[index]);
    }
    return entry != NULL && set_text(entry, STATE, state) && set_text(entry, CAUSE, NULL) &&
           set_text(entry, WHY, NULL) && set_text(entry, TEXT, text) &&
           set_endpoint(entry, ENDPOINT, endpoint);
}

static int is_recent(const cJSON *end, double now) {
    return cJSON_IsNumber(end) && end->valuedouble <= now && now - end->valuedouble < RUNTIME_REPAIR_SPAN_MILLISECONDS;
}

int runtime_layer_ends(const cJSON *wire, const char *language, double now) {
    const cJSON *end;
    int ends = 0;
    cJSON_ArrayForEach(end, member(runtime_repair_entry(wire, language), ENDS)) {
        ends += is_recent(end, now);
    }
    return ends;
}

static void forget_old_ends(cJSON *ends, double now) {
    cJSON *end = ends == NULL ? NULL : ends->child;
    while (end != NULL) {
        cJSON *next = end->next;
        if (!is_recent(end, now)) {
            cJSON_Delete(cJSON_DetachItemViaPointer(ends, end));
        }
        end = next;
    }
}

/** Adds now to the times at name in entry; how many there are, 0 out of memory. */
static int add_time(cJSON *entry, const char *name, double now) {
    cJSON *times = member(entry, name);
    times = times != NULL || entry == NULL ? times : cJSON_AddArrayToObject(entry, name);
    cJSON *time = times == NULL ? NULL : cJSON_CreateNumber(now);
    if (time == NULL || !cJSON_AddItemToArray(times, time)) {
        cJSON_Delete(time);
        return 0;
    }
    return cJSON_GetArraySize(times);
}

int runtime_note_layer_end(cJSON *wire, const char *language, double now) {
    cJSON *entry = entry_for(wire, language);
    forget_old_ends(member(entry, ENDS), now);
    return add_time(entry, ENDS, now);
}

int runtime_forget_layer_missed(cJSON *wire, const char *language) {
    cJSON *entry = member(member(wire, REPAIRS), language);
    int noted = member(entry, MISSED) != NULL || member(entry, UNASKED) != NULL;
    cJSON_DeleteItemFromObjectCaseSensitive(entry, MISSED);
    cJSON_DeleteItemFromObjectCaseSensitive(entry, UNASKED);
    cJSON_DeleteItemFromObjectCaseSensitive(entry, MISSED_RUN);
    return noted;
}

int runtime_note_layer_missed(cJSON *wire, const char *language, double run, int was_asked, double now) {
    if (runtime_repair_time(wire, language, MISSED_RUN) != run) {
        runtime_forget_layer_missed(wire, language);
    }
    return runtime_set_repair_time(wire, language, MISSED_RUN, run)
               ? add_time(entry_for(wire, language), was_asked ? MISSED : UNASKED, now)
               : 0;
}

static double nth_of(const double *growing, int count, int ends) {
    return growing[ends < 1 ? 0 : ends > count ? count - 1 : ends - 1];
}

double runtime_repair_pause(int ends) {
    static const double pauses[RUNTIME_REPAIR_MOST_ENDS] = {0, 2000, 8000};
    return nth_of(pauses, RUNTIME_REPAIR_MOST_ENDS, ends);
}

double runtime_repair_probation(int ends) {
    static const double probations[RUNTIME_REPAIR_MOST_ENDS] = {0, 5000, 20000};
    return nth_of(probations, RUNTIME_REPAIR_MOST_ENDS, ends);
}

int runtime_set_layer_away(cJSON *wire, const char *language, runtime_absence_cause cause, const char *text) {
    return enter(wire, language, AWAY_STATE, text, NULL) &&
           set_text(entry_for(wire, language), CAUSE, absence_causes[cause]);
}

int runtime_set_layer_why(cJSON *wire, const char *language, const char *why) {
    return set_text(entry_for(wire, language), WHY, why);
}

const char *runtime_layer_why(const cJSON *wire, const char *language) {
    return runtime_json_text(runtime_repair_entry(wire, language), WHY);
}

runtime_absence_cause runtime_layer_cause(const cJSON *wire, const char *language) {
    const char *cause = runtime_json_text(runtime_repair_entry(wire, language), CAUSE);
    return cause != NULL && strcmp(cause, absence_causes[RUNTIME_ABSENT_GIVEN_UP]) == 0 ? RUNTIME_ABSENT_GIVEN_UP
           : cause != NULL && strcmp(cause, absence_causes[RUNTIME_ABSENT_COULD_NOT_START]) == 0
               ? RUNTIME_ABSENT_COULD_NOT_START
               : RUNTIME_ABSENT_LEFT_OUT;
}

/**
 * @implNote Trusted from the start, as whoever notes it goes on with it: a launch held up right after would else find that
 * the front door had left meanwhile, which answered well without the layer.
 */
int runtime_set_layer_again(cJSON *wire, const char *language, const char *endpoint, const char *text, double due) {
    return enter(wire, language, AGAIN_STATE, text, endpoint) && runtime_set_repair_time(wire, language, "due", due) &&
           runtime_set_repair_time(wire, language, "until", due + RUNTIME_REPAIR_TRUST_MILLISECONDS);
}

/** @implNote An endpoint that is kept leaves the entry first, as entering a state removes what stands at the entry's. */
int runtime_set_layer_back(cJSON *wire, const char *language, int keeps_endpoint) {
    cJSON *entry = member(member(wire, REPAIRS), language);
    cJSON *kept = keeps_endpoint ? cJSON_DetachItemFromObjectCaseSensitive(entry, ENDPOINT) : NULL;
    int set = (kept == NULL || set_endpoint(member(wire, "endpoints"), language, cJSON_GetStringValue(kept))) &&
              enter(wire, language, NO_STATE, NULL, NULL);
    cJSON_Delete(kept);
    return set;
}

void runtime_forget_layer_ends(cJSON *wire, const char *language) {
    cJSON_DeleteItemFromObjectCaseSensitive(member(member(wire, REPAIRS), language), ENDS);
}

int runtime_keep_only_ends(cJSON *wire, double now) {
    cJSON *entry = member(wire, REPAIRS) == NULL ? NULL : member(wire, REPAIRS)->child;
    int kept = 1;
    while (kept && entry != NULL) {
        cJSON *next = entry->next;
        runtime_forget_layer_missed(wire, entry->string);
        kept = enter(wire, entry->string, NO_STATE, NULL, NULL);
        if (kept && runtime_layer_ends(wire, entry->string, now) == 0) {
            cJSON_Delete(cJSON_DetachItemViaPointer(member(wire, REPAIRS), entry));
        }
        entry = next;
    }
    return kept;
}

double runtime_noted_run(const cJSON *wire, const char *language) {
    double noted = runtime_repair_time(wire, language, NOTED);
    return isnan(noted) ? 0 : noted;
}

int runtime_set_noted_run(cJSON *wire, const char *language, double run) {
    return runtime_set_repair_time(wire, language, NOTED, run);
}

int runtime_is_other_build(cJSON *wire, const char *language, const char *build) {
    cJSON *entry = entry_for(wire, language);
    const char *before = runtime_json_text(entry, BUILD);
    int other = before != NULL && build != NULL && strcmp(before, build) != 0;
    return entry != NULL && (build == NULL || set_text(entry, BUILD, build)) ? other : -1;
}

int runtime_set_repair_time(cJSON *wire, const char *language, const char *name, double time) {
    cJSON *entry = entry_for(wire, language);
    cJSON_DeleteItemFromObjectCaseSensitive(entry, name);
    return entry != NULL && cJSON_AddNumberToObject(entry, name, time) != NULL;
}
