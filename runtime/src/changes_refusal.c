#include "changes.h"

#include <string.h>

#include "allocation.h"
#include "directory_tree.h"
#include "json_members.h"
#include "json_service.h"
#include "text_builder.h"

#define PATH_FIX "make sure your PATH, or the profile file named here, can be changed, then try again"
#define UNNAMED_FIX "make sure what is named here can be read and written, then try again"

/** The member of change whose path ends reason, as each reason about a path does; NULL when none does. */
static const char *member_named_in(const char *reason, const cJSON *change) {
    static const char *const MEMBERS[] = {"path", "file", "source", "aside"};
    size_t length = strlen(reason);
    for (size_t index = 0; index < sizeof MEMBERS / sizeof *MEMBERS; index++) {
        const char *place = runtime_json_text(change, MEMBERS[index]);
        size_t end = place == NULL ? 0 : strlen(place);
        if (end > 0 && end <= length && strcmp(reason + length - end, place) == 0) {
            return MEMBERS[index];
        }
    }
    return NULL;
}

/** What to do about a file that is as it should be, but cannot be read or written now. */
static char *fix_for_failed(const char *place, int is_read) {
    const char *parts[3] = {"make sure ", place, is_read ? " can be read, then try again"
                                                         : " can be written, then try again"};
    return spisor_joined_text(parts, 3);
}

/** Whether change edits a file that is the user's own, rather than wanting its place for itself. */
static int is_edit(const cJSON *change) {
    const char *kind = runtime_json_text(change, "kind");
    return strcmp(kind, "json-key") == 0 || strcmp(kind, "profile-line") == 0;
}

/** What to do about what stands at place, where change wants something else, or about nothing standing there. */
static char *fix_for_refused(const cJSON *change, const char *place, int is_read) {
    runtime_entry_kind found = runtime_probe_entry(place);
    int is_wanted = is_read || found == RUNTIME_ENTRY_MISSING;
    const char *parts[3] = {is_wanted ? "restore " : is_edit(change) ? "repair " : "move ", place,
                            is_wanted         ? ", then try again"
                            : is_edit(change) ? ", or move it away, then try again"
                                              : " to another folder, then install again"};
    return found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY ? NULL : spisor_joined_text(parts, 3);
}

/** What to do about a change that could not be made; NULL when memory runs out. */
static char *fix_of(const runtime_changes_outcome *outcome, const cJSON *change) {
    const char *member = member_named_in(outcome->reason, change);
    const char *kind = runtime_json_text(change, "kind");
    if (member == NULL) {
        const char *advice = strcmp(kind, "path-entry") == 0 ? PATH_FIX : UNNAMED_FIX;
        return spisor_joined_text(&advice, 1);
    }
    int is_read = strcmp(member, "source") == 0;
    const char *place = runtime_json_text(change, member);
    return outcome->answer == RUNTIME_CHANGES_FAILED ? fix_for_failed(place, is_read)
                                                     : fix_for_refused(change, place, is_read);
}

/** The refusal of change, which is in the form it is recorded in; NULL when memory runs out. */
static cJSON *refusal_of_recorded(const runtime_changes_outcome *outcome, const cJSON *change) {
    char *fix = change == NULL ? NULL : fix_of(outcome, change);
    cJSON *refusal = fix == NULL ? NULL : runtime_refusal(outcome->reason, fix);
    spisor_memory_release(fix);
    return refusal;
}

cJSON *runtime_changes_refusal(const runtime_changes_outcome *outcome, const cJSON *change) {
    if (outcome->answer != RUNTIME_CHANGES_REFUSED && outcome->answer != RUNTIME_CHANGES_FAILED) {
        return NULL;
    }
    if (outcome->fix != NULL || change == NULL) {
        return runtime_refusal(outcome->reason, outcome->fix != NULL ? outcome->fix : UNNAMED_FIX);
    }
    cJSON *recorded = runtime_change_normalized(change);
    cJSON *refusal = refusal_of_recorded(outcome, recorded);
    cJSON_Delete(recorded);
    return refusal;
}
