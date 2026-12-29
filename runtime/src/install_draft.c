#include "install_draft.h"

#include <stdlib.h>
#include <string.h>

#include "active_set.h"
#include "allocation.h"
#include "boot.h"
#include "boot_hint.h"
#include "cache_marker.h"
#include "library_form.h"
#include "refusal_json.h"
#include "hosts_lock.h"
#include "directory_tree.h"
#include "install_entries.h"
#include "install_gate.h"
#include "install_holds.h"
#include "install_in_use.h"
#include "install_report.h"
#include "json_members.h"
#include "json_service.h"
#include "registry.h"
#include "updates_catalog.h"

#define STAYS "the new versions could not all be stored, so the installed ones stay in use"
#define STAYS_FIX "see each item's fix under unavailable, then install again"
#define UNWRITTEN_FIX "check that SPISOR_CACHE names a writable folder, then install again"
#define UNLOCKED_FIX "check that SPISOR_STATE names a writable folder, then install again"

static cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

/** Holds the version this run would store of every item the catalog lists. */
static int hold_catalog(runtime_install_run *run) {
    const cJSON *item;
    run->held = cJSON_CreateObject();
    run->hold = runtime_hold_path(run->state);
    run->hold_removal = run->hold == NULL ? NULL : runtime_prepare_file_removal(run->hold);
    cJSON_ArrayForEach(item, member(run->catalog, "items")) {
        const cJSON *choice = member(member(run->values, "plugins"), item->string);
        const char *pin = runtime_json_text(choice, "pin");
        const char *version = pin != NULL ? pin : runtime_json_text(item, "latest");
        if (run->held == NULL || (version != NULL && cJSON_AddStringToObject(run->held, item->string,
                                                                             version) == NULL)) {
            return 0;
        }
    }
    return run->held != NULL && run->hold_removal != NULL;
}

/**
 * Whether no install came as far as registering spisor-host, so that a record that says nothing was never written
 * rather than lost.
 */
static int is_unregistered(const char *state, int *out_of_memory) {
    cJSON *registration = NULL;
    runtime_registry_answer answer = runtime_registry_load(state, RUNTIME_ECOSYSTEM_HOST_ID, &registration);
    *out_of_memory = answer == RUNTIME_REGISTRY_OUT_OF_MEMORY;
    cJSON_Delete(registration);
    return answer == RUNTIME_REGISTRY_ABSENT;
}

int runtime_start_draft(runtime_install_run *run, cJSON **refusal) {
    int out_of_memory = 0;
    *refusal = NULL;
    run->stored = cJSON_CreateObject();
    if (run->stored == NULL || !hold_catalog(run)) {
        return 0;
    }
    spisor_status held = runtime_hold_versions(run->hold, run->held);
    if (held == SPISOR_OUT_OF_MEMORY) {
        return 0;
    }
    if (held != SPISOR_OK) {
        *refusal = runtime_refusal("what this install stores could not be recorded under the state folder",
                                   UNLOCKED_FIX);
        return 0;
    }
    cJSON *set = runtime_read_active_set(run->cache, &out_of_memory);
    run->is_first = !out_of_memory && runtime_json_text(set, "host") == NULL &&
                    is_unregistered(run->state, &out_of_memory);
    run->in_use = out_of_memory ? NULL : runtime_versions_in_use(set, run->state);
    if (!out_of_memory && member(set, "items") == NULL) {
        cJSON_Delete(set);
        set = cJSON_CreateObject();
    }
    cJSON_DeleteItemFromObjectCaseSensitive(set, "previous");
    cJSON_DeleteItemFromObjectCaseSensitive(set, "unfinished");
    run->draft = set;
    return set != NULL && run->in_use != NULL;
}

void runtime_end_draft(runtime_install_run *run) {
    if (run->hold_removal != NULL) {
        runtime_carry_out_file_removal(run->hold_removal);
    }
    runtime_free_file_removal(run->hold_removal);
    spisor_memory_release(run->hold);
    cJSON_Delete(run->held);
    cJSON_Delete(run->stored);
    cJSON_Delete(run->in_use);
    cJSON_Delete(run->draft);
    run->hold_removal = NULL;
    run->hold = NULL;
    run->held = NULL;
    run->stored = NULL;
    run->in_use = NULL;
    run->draft = NULL;
}

/** The version target is pinned to when the catalog lists the item and not that version, borrowed; NULL otherwise. */
static const char *unlisted_pin(const runtime_install_run *run, const cJSON *target, const char *kind) {
    const char *pin = runtime_json_text(target, "pin");
    const cJSON *item = runtime_updates_item(run->catalog, runtime_json_text(target, "id"));
    int is_listed = runtime_install_target_version(run->catalog, target, kind) == NULL || pin == NULL ||
                    member(member(item, "versions"), pin) != NULL;
    return is_listed ? NULL : pin;
}

static int report_pin(runtime_install_run *run, const char *id, const char *pin) {
    const char *parts[5] = {"the settings hold ", id, " to version ", pin,
                            ", which the catalog does not list and nothing installed can stand in for"};
    const char *fix_parts[3] = {"take plugins.", id,
                                ".pin out of the settings or set it to a version the catalog lists, then try again"};
    char *message = spisor_joined_text(parts, 5);
    char *fix = spisor_joined_text(fix_parts, 3);
    int reported = message != NULL && fix != NULL && runtime_install_report_unavailable(run->report, id, message, fix);
    spisor_memory_release(fix);
    spisor_memory_release(message);
    return reported;
}

/** The version of target now installed, a pinned one that the catalog lists no more as it is on disk already. */
static const char *installed_version(runtime_install_run *run, const cJSON *target, const char *kind,
                                     int *out_of_memory) {
    const char *id = runtime_json_text(target, "id");
    const char *pin = unlisted_pin(run, target, kind);
    if (pin == NULL) {
        return runtime_install_item(run->catalog, target, kind, run->cache, run->platform, run->stop, run->servers,
                                    run->report, out_of_memory);
    }
    if (runtime_cache_take_over(run->cache, id, pin, out_of_memory) &&
        runtime_put_active_item(run->draft, run->cache, id, pin, run->platform, out_of_memory)) {
        return pin;
    }
    *out_of_memory = *out_of_memory || !report_pin(run, id, pin);
    return NULL;
}

const char *runtime_install_drafted(runtime_install_run *run, const cJSON *target, const char *kind,
                                    int *out_of_memory) {
    const char *id = runtime_json_text(target, "id");
    const char *stored = runtime_json_text(run->stored, id);
    if (stored != NULL) {
        return stored;
    }
    if (runtime_hold_versions(run->hold, run->held) == SPISOR_OUT_OF_MEMORY) {
        *out_of_memory = 1;
        return NULL;
    }
    if (runtime_updates_item(run->catalog, id) == NULL && runtime_active_version(run->draft, id) != NULL) {
        return NULL;
    }
    const char *installed = installed_version(run, target, kind, out_of_memory);
    int drafted = installed != NULL &&
                  runtime_put_active_item(run->draft, run->cache, id, installed, run->platform, out_of_memory);
    if (drafted && cJSON_AddStringToObject(run->stored, id, installed) == NULL) {
        *out_of_memory = 1;
        return NULL;
    }
    run->is_incomplete = run->is_incomplete || !drafted;
    return drafted ? installed : NULL;
}

static int is_plugin(const runtime_install_run *run, const char *id) {
    const char *kind = runtime_json_text(runtime_updates_item(run->catalog, id), "kind");
    return kind != NULL && strcmp(kind, "plugin") == 0;
}

void runtime_undraft(runtime_install_run *run, const char *id) {
    cJSON_DeleteItemFromObjectCaseSensitive(member(run->draft, "items"), id);
    cJSON_DeleteItemFromObjectCaseSensitive(member(run->draft, "hosts"), id);
    cJSON_DeleteItemFromObjectCaseSensitive(run->stored, id);
}

int runtime_draft_boot(runtime_install_run *run, const char *host_id, const char *const *libraries, size_t count) {
    const char *version = runtime_active_version(run->draft, host_id);
    cJSON *names = version == NULL ? NULL : cJSON_CreateObject();
    int built = version == NULL || names != NULL;
    for (size_t index = 0; built && names != NULL && index < count; index++) {
        built = runtime_active_version(run->draft, libraries[index]) == NULL ||
                cJSON_AddObjectToObject(names, libraries[index]) != NULL;
    }
    built = built && (names == NULL || runtime_set_boot_hint(run->draft, host_id, names, version));
    cJSON_Delete(names);
    return built;
}

/** Points host_id's libraries at the versions the draft holds, so no two processes of a session load different ones. */
static int resolve_libraries(runtime_install_run *run, const char *host_id, const cJSON *hint, char **problem) {
    cJSON *versions = cJSON_CreateObject();
    const cJSON *library;
    int built = versions != NULL;
    cJSON_ArrayForEach(library, member(hint, "libraries")) {
        const char *version = runtime_active_version(run->draft, library->string);
        built = built && (version == NULL || cJSON_AddStringToObject(versions, library->string, version) != NULL);
    }
    cJSON *libraries = built ? runtime_boot_hint_libraries(run->cache, versions, run->platform, problem) : NULL;
    const char *version = runtime_active_version(run->draft, host_id);
    int set = libraries != NULL && runtime_set_boot_hint(run->draft, host_id, libraries, version);
    cJSON_Delete(libraries);
    cJSON_Delete(versions);
    return set;
}

static int resolve_every_host(runtime_install_run *run, char **problem) {
    cJSON *hosts = cJSON_Duplicate(member(run->draft, "hosts"), 1);
    int resolved = member(run->draft, "hosts") == NULL || hosts != NULL;
    const cJSON *host;
    cJSON_ArrayForEach(host, hosts) {
        resolved = resolved && resolve_libraries(run, host->string, host, problem);
    }
    cJSON_Delete(hosts);
    cJSON *own = resolved ? cJSON_Duplicate(run->draft, 1) : NULL;
    resolved = own != NULL && resolve_libraries(run, RUNTIME_ECOSYSTEM_HOST_ID, own, problem);
    cJSON_Delete(own);
    return resolved;
}

/**
 * Reports the first item of the draft that is not installed as it names it; 1 when each is, 0 having reported one, -1.
 */
static int is_whole(runtime_install_run *run) {
    const cJSON *item;
    cJSON_ArrayForEach(item, member(run->draft, "items")) {
        int out_of_memory = 0;
        if (runtime_holds_active_item(run->cache, run->draft, item->string, run->platform, &out_of_memory)) {
            continue;
        }
        const char *parts[4] = {item->string, "@", runtime_json_text(item, "version"),
                                " is gone or changed since it was stored"};
        char *message = out_of_memory ? NULL : spisor_joined_text(parts, 4);
        int reported = message != NULL &&
                       runtime_install_report_unavailable(run->report, item->string, message, "install again");
        spisor_memory_release(message);
        return reported ? 0 : -1;
    }
    return 1;
}

/** Notes each item in use where the set names none by itself, so that they stay on disk too; 0 when memory runs out. */
static int keep_unnamed(runtime_install_run *run, const cJSON *set) {
    cJSON *versions = runtime_versions_in_use(set, run->state);
    cJSON *previous = versions == NULL ? NULL : cJSON_AddObjectToObject(run->draft, "previous");
    int kept = previous != NULL;
    const cJSON *version;
    cJSON_ArrayForEach(version, versions) {
        cJSON *item = kept ? cJSON_AddObjectToObject(previous, version->string) : NULL;
        kept = item != NULL && cJSON_AddStringToObject(item, "version", version->valuestring) != NULL;
    }
    cJSON_Delete(versions);
    return kept;
}

/** The set the draft follows when it holds other items: what `previous` keeps on disk, else what that set kept. */
static int keep_previous(runtime_install_run *run, const cJSON *set) {
    if (runtime_json_text(set, "host") != NULL && member(set, "items") == NULL) {
        return keep_unnamed(run, set);
    }
    const cJSON *items = member(set, "items");
    const cJSON *kept = cJSON_Compare(items, member(run->draft, "items"), 1) ? member(set, "previous") : items;
    return kept == NULL || runtime_add_owned(run->draft, "previous", cJSON_Duplicate(kept, 1));
}

static runtime_switch stayed(runtime_install_run *run, cJSON *refusal) {
    return refusal != NULL && runtime_install_report_refusal(run->report, RUNTIME_ECOSYSTEM_HOST_ID, refusal)
               ? RUNTIME_STAYED
               : RUNTIME_SWITCH_OUT_OF_MEMORY;
}

static runtime_switch stayed_for(runtime_install_run *run, char *problem, const char *fix) {
    cJSON *refusal = problem == NULL ? NULL : runtime_refusal(problem, fix);
    spisor_memory_release(problem);
    return stayed(run, refusal);
}

static runtime_switch stayed_incomplete(runtime_install_run *run) {
    return runtime_install_report_unavailable(run->report, RUNTIME_ECOSYSTEM_HOST_ID, STAYS, STAYS_FIX)
               ? RUNTIME_STAYED
               : RUNTIME_SWITCH_OUT_OF_MEMORY;
}

#ifdef SPISOR_INSTALL_TEST_HOOKS
#define STOPPED_BY_A_TEST 70

static void stop_for_a_test(const char *step) {
    const char *asked = getenv("SPISOR_TEST_STOP");
    if (asked != NULL && strcmp(asked, step) == 0) {
        _Exit(STOPPED_BY_A_TEST);
    }
}
#else
#define stop_for_a_test(step) ((void)0)
#endif

static runtime_switch replaced(runtime_install_run *run, const cJSON *set) {
    char *problem = NULL;
    stop_for_a_test("before the switch");
    if (!runtime_replace_active_set(run->cache, set, &problem)) {
        return stayed_for(run, problem, UNWRITTEN_FIX);
    }
    stop_for_a_test("after the switch");
    return RUNTIME_SWITCHED;
}

/** What one kind of switch does under the registry lock, set being the one in use then, NULL for none. */
typedef runtime_switch (*locked_switch)(runtime_install_run *run, cJSON *set, const cJSON *unfinished);

/** Has set hold the item id as from holds it, with what it boots; 0 when memory runs out. */
static int copy_item(cJSON *set, const cJSON *from, const char *id) {
    cJSON *items = member(set, "items");
    items = items != NULL ? items : cJSON_AddObjectToObject(set, "items");
    cJSON *item = cJSON_Duplicate(member(member(from, "items"), id), 1);
    int is_held = member(items, id) != NULL && item != NULL;
    int copied = is_held ? cJSON_ReplaceItemInObjectCaseSensitive(items, id, item)
                         : items != NULL && runtime_add_owned(items, id, item);
    const cJSON *hint = member(member(from, "hosts"), id);
    return copied &&
           (hint == NULL ||
            runtime_set_boot_hint(set, id, member(hint, "libraries"), runtime_json_text(hint, "host")));
}

/**
 * Takes over into the draft what another install put in use since it was started: 1; 0 when that one moved a host or
 * library to another version than the draft holds, and -1 when memory runs out.
 */
static int adopt_added(runtime_install_run *run, const cJSON *set) {
    const cJSON *item;
    cJSON_ArrayForEach(item, member(set, "items")) {
        const char *version = runtime_json_text(item, "version");
        const char *before = runtime_json_text(run->in_use, item->string);
        const char *drafted = runtime_active_version(run->draft, item->string);
        if (before != NULL && strcmp(before, version) == 0) {
            continue;
        }
        if (drafted == NULL && !copy_item(run->draft, set, item->string)) {
            return -1;
        }
        if (drafted != NULL && !is_plugin(run, item->string) && strcmp(drafted, version) != 0) {
            return 0;
        }
    }
    return 1;
}

static runtime_switch stayed_meanwhile(runtime_install_run *run) {
    return stayed(run, runtime_refusal("another install changed the installed versions meanwhile", "install again"));
}

/** @implNote Before the switch, so an install stopped between the two leaves a starter that reads the set in use. */
static int place_starter(const runtime_install_run *run, cJSON **refusal) {
    const char *version = runtime_active_version(run->draft, RUNTIME_ECOSYSTEM_HOST_ID);
    return version == NULL || runtime_boot_place(run->cache, version, refusal);
}

static runtime_switch replace_locked(runtime_install_run *run, cJSON *set, const cJSON *unfinished) {
    cJSON *refusal = NULL;
    int adopted = adopt_added(run, set);
    if (adopted == 0) {
        return stayed_meanwhile(run);
    }
    if (adopted < 0 || !keep_previous(run, set) ||
        !runtime_add_owned(run->draft, "unfinished", cJSON_Duplicate(unfinished, 1))) {
        return RUNTIME_SWITCH_OUT_OF_MEMORY;
    }
    return runtime_is_quiet_for(run, set, &refusal) && runtime_forms_fit(run, run->draft, &refusal) &&
                   place_starter(run, &refusal)
               ? replaced(run, run->draft)
                                                                                    : stayed(run, refusal);
}

/** Whether set still holds every host and library the draft was started from, so that what is added runs in them. */
static int is_as_drafted(const runtime_install_run *run, const cJSON *set) {
    const cJSON *item;
    cJSON_ArrayForEach(item, member(set, "items")) {
        const char *drafted = runtime_active_version(run->draft, item->string);
        int is_added = member(run->stored, item->string) != NULL;
        if (!is_added && !is_plugin(run, item->string) &&
            (drafted == NULL || strcmp(drafted, runtime_json_text(item, "version")) != 0)) {
            return 0;
        }
    }
    return 1;
}

static int add_stored(const runtime_install_run *run, cJSON *set) {
    const cJSON *stored;
    cJSON_ArrayForEach(stored, run->stored) {
        if (!copy_item(set, run->draft, stored->string)) {
            return 0;
        }
    }
    return 1;
}

static runtime_switch extend_locked(runtime_install_run *run, cJSON *set, const cJSON *unfinished) {
    (void)unfinished;
    if (!is_as_drafted(run, set) || member(set, "items") == NULL) {
        return stayed_meanwhile(run);
    }
    if (!add_stored(run, set)) {
        return RUNTIME_SWITCH_OUT_OF_MEMORY;
    }
    cJSON *refusal = NULL;
    return runtime_forms_fit(run, set, &refusal) ? replaced(run, set) : stayed(run, refusal);
}

/** Keeps a copy of the record that cannot be read, so that nobody loses what only it said, then does step. */
static runtime_switch replace_unreadable(runtime_install_run *run, const cJSON *unfinished, locked_switch step) {
    spisor_status kept = runtime_keep_unreadable_set(run->cache);
    return kept == SPISOR_OUT_OF_MEMORY ? RUNTIME_SWITCH_OUT_OF_MEMORY
           : kept != SPISOR_OK          ? stayed(run, runtime_set_refusal(run->cache, RUNTIME_SET_UNREADABLE))
                                        : step(run, NULL, unfinished);
}

static runtime_switch switch_in_lock(runtime_install_run *run, const cJSON *unfinished, locked_switch step) {
    int whole = is_whole(run);
    if (whole != 1) {
        return whole < 0 ? RUNTIME_SWITCH_OUT_OF_MEMORY : stayed_incomplete(run);
    }
    cJSON *set = NULL;
    runtime_set_presence presence = runtime_open_active_set(run->cache, &set);
    runtime_switch outcome = presence == RUNTIME_SET_OUT_OF_MEMORY   ? RUNTIME_SWITCH_OUT_OF_MEMORY
                             : presence == RUNTIME_SET_OTHER_FORMAT ? stayed(run, runtime_set_refusal(run->cache, presence))
                             : presence == RUNTIME_SET_UNREADABLE   ? replace_unreadable(run, unfinished, step)
                                                                    : step(run, set, unfinished);
    cJSON_Delete(set);
    return outcome;
}

static runtime_switch switch_by(runtime_install_run *run, const cJSON *unfinished, locked_switch step) {
    char *problem = NULL;
    if (!resolve_every_host(run, &problem)) {
        return stayed_for(run, problem, STAYS_FIX);
    }
    spisor_lock *guard = NULL;
    spisor_status locked = runtime_hosts_lock(run->state, &guard);
    if (locked == SPISOR_OUT_OF_MEMORY) {
        return RUNTIME_SWITCH_OUT_OF_MEMORY;
    }
    if (locked != SPISOR_OK) {
        return stayed(run, runtime_refusal("the registry lock under the state folder could not be taken",
                                           UNLOCKED_FIX));
    }
    runtime_switch outcome = switch_in_lock(run, unfinished, step);
    spisor_unlock(guard);
    return outcome;
}

/** Whether the draft may take the place of the set in use: every item was stored, or it is the first and boots. */
static int is_complete(const runtime_install_run *run) {
    return run->is_first ? runtime_active_version(run->draft, RUNTIME_ECOSYSTEM_HOST_ID) != NULL &&
                               runtime_active_version(run->draft, RUNTIME_LIBRARY_ID) != NULL
                         : !run->is_incomplete;
}

runtime_switch runtime_switch_to_draft(runtime_install_run *run, const cJSON *unfinished) {
    return is_complete(run) ? switch_by(run, unfinished, replace_locked) : stayed_incomplete(run);
}

runtime_switch runtime_extend_set(runtime_install_run *run) {
    char *problem = NULL;
    return resolve_every_host(run, &problem) ? switch_in_lock(run, NULL, extend_locked)
                                             : stayed_for(run, problem, STAYS_FIX);
}
