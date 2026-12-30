#include "session_caller.h"

#include "json_members.h"
#include "spisor/allocation.h"
#include "visible_text.h"

#define OUT_OF_MEMORY "spisor ran out of memory"

void runtime_say(const runtime_caller *caller, const char *const *parts, size_t count, const char *fix) {
    if (caller == NULL) {
        return;
    }
    char *text = spisor_joined_text(parts, count);
    char *line = text == NULL ? NULL : spisor_visible_text(text);
    char *way_out = fix == NULL ? NULL : spisor_visible_text(fix);
    caller->say(caller->context, line == NULL ? OUT_OF_MEMORY : line, way_out, 0);
    spisor_memory_release(way_out);
    spisor_memory_release(line);
    spisor_memory_release(text);
}

void runtime_say_refusal(const runtime_launch_place *place, const runtime_caller *caller, const char *const *parts,
                         size_t count,
                      const cJSON *refusal) {
    const char *message = runtime_json_text(refusal, "message");
    const char *fix = runtime_json_text(refusal, "fix");
    char *before = spisor_joined_text(parts, count);
    char *shown = fix == NULL ? NULL : runtime_runnable_fix(place, fix);
    const char *line[2] = {before == NULL ? "spisor: " : before, message == NULL ? "out of memory" : message};
    runtime_say(caller, line, 2, shown == NULL ? "close other programs, then try again" : shown);
    spisor_memory_release(shown);
    spisor_memory_release(before);
}

int runtime_asks_to_stop(const runtime_caller *caller, runtime_wait wait) {
    return caller != NULL && caller->asks_to_stop(caller->context, wait);
}
