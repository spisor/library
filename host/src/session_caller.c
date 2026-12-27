#include "session_caller.h"

#include "json_members.h"
#include "spisor/allocation.h"
#include "visible_text.h"

#define OUT_OF_MEMORY "spisor ran out of memory"

void host_say(const host_caller *caller, const char *const *parts, size_t count, const char *fix) {
    if (caller == NULL) {
        return;
    }
    char *text = spisor_joined_text(parts, count);
    char *line = text == NULL ? NULL : spisor_visible_text(text);
    char *way_out = fix == NULL ? NULL : spisor_visible_text(fix);
    caller->say(caller->context, line == NULL ? OUT_OF_MEMORY : line, way_out);
    spisor_memory_release(way_out);
    spisor_memory_release(line);
    spisor_memory_release(text);
}

void host_say_refusal(const host_launch_place *place, const host_caller *caller, const char *const *parts, size_t count,
                      const cJSON *refusal) {
    const char *message = runtime_json_text(refusal, "message");
    const char *fix = runtime_json_text(refusal, "fix");
    char *before = spisor_joined_text(parts, count);
    char *shown = fix == NULL ? NULL : host_runnable_fix(place, fix);
    const char *line[2] = {before == NULL ? "spisor: " : before, message == NULL ? "out of memory" : message};
    host_say(caller, line, 2, shown == NULL ? "close other programs, then try again" : shown);
    spisor_memory_release(shown);
    spisor_memory_release(before);
}

int host_asks_to_stop(const host_caller *caller, host_wait wait) {
    return caller != NULL && caller->asks_to_stop(caller->context, wait);
}
