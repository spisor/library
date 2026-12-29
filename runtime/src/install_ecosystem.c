#include "install_ecosystem.h"
#include "active_set.h"
#include "allocation.h"

#include <stdlib.h>
#include <string.h>

#include "refusal_json.h"
#include "catalog.h"
#include "config.h"
#include "text_builder.h"
#include "catalog_source.h"
#include "interface_choice.h"
#include "catalog_time.h"
#include "file_times.h"
#include "install_definition.h"
#include "hosts_layers.h"
#include "install_draft.h"
#include "install_entries.h"
#include "install_finish.h"
#include "unfinished.h"
#include "install_gate.h"
#include "install_hosts.h"
#include "install_items.h"
#include "install_loaders.h"
#include "install_native_hosts.h"
#include "install_report.h"
#include "install_run.h"
#include "install_settings.h"
#include "required_plugins.h"
#include "install_support.h"
#include "updates_catalog.h"
#include "json_service.h"
#include "platform_key.h"
#include "plugin_choices.h"
#include "json_members.h"
#include "runtime/install.h"

#define CATALOG_FIX "check the catalog path or url, then install again"
#define SOURCES_KEY "catalog.sources"
#define GONE_CATALOG_FIX "run spisor-host install --catalog=<index of a release that is there>, which is asked from then on"
#define ECOSYSTEM_FIX                                                                                           \
    "send {\"sources\": [{\"kind\": \"local\", \"path\"} | {\"kind\": \"https\", \"url\"}], \"places\": "         \
    "{\"portable\", \"state\", \"cache\"}, \"environment\": {<name>: <value>}, \"choices\"?: {<application>: "  \
    "<method>}, \"defaults\"?: [<plugin id>], \"requested\"?: [<plugin id>], \"platform\"?: \"<os>-<arch>\", "       \
    "\"hosts\"?: [<host id>]}"

static const char *const FOUNDATION_IDS[] = {RUNTIME_ECOSYSTEM_HOST_ID, RUNTIME_LIBRARY_ID, RUNTIME_FOREBAY_LIBRARY_ID};

/** What one ecosystem install has settled so far, beside the run every step shares. */
typedef struct ecosystem {
    runtime_install_run run;
    runtime_failing_servers servers;
    runtime_install_settings settings;
    char *home;
    const cJSON *sources;
    int are_sources_recorded;
    const cJSON *defaults;
    const cJSON *requested;
    cJSON *values;
    /** What is left to do once the set is in use, as install_finish.h says. */
    cJSON *unfinished;
    runtime_install_ecosystem_taker take;
    void *taken;
    /** Whether the report was taken once. */
    int is_taken;
} ecosystem;

static int is_foundation(const char *id) {
    for (size_t index = 0; index < sizeof FOUNDATION_IDS / sizeof FOUNDATION_IDS[0]; index++) {
        if (strcmp(FOUNDATION_IDS[index], id) == 0) {
            return 1;
        }
    }
    return 0;
}

static int is_text_array(const cJSON *value) {
    if (!cJSON_IsArray(value)) {
        return 0;
    }
    for (const cJSON *entry = value->child; entry != NULL; entry = entry->next) {
        if (!cJSON_IsString(entry)) {
            return 0;
        }
    }
    return 1;
}

static int is_choice_map(const cJSON *value) {
    if (value == NULL) {
        return 1;
    }
    if (!cJSON_IsObject(value)) {
        return 0;
    }
    for (const cJSON *choice = value->child; choice != NULL; choice = choice->next) {
        if (!cJSON_IsString(choice) || choice->valuestring[0] == 0) {
            return 0;
        }
    }
    return 1;
}

/** @implNote An install is asked for, so it checks every source now rather than waiting out the update interval. */
static int check_source(ecosystem *install, const cJSON *source, const char *now) {
    cJSON *refusal = NULL;
    runtime_catalog_check_request request = {source, install->run.cache, now, 0, install->run.stop,
                                             install->run.servers, !install->are_sources_recorded};
    cJSON *checked = runtime_catalog_check(&request, &refusal);
    int is_gone = cJSON_HasObjectItem(checked, RUNTIME_CATALOG_GONE);
    const char *kind = runtime_json_text(checked, "kind");
    int recorded = checked == NULL ? runtime_install_report_refusal(install->run.report, "catalog", refusal)
                   : kind != NULL && strcmp(kind, "failed") == 0
                       ? runtime_install_report_unavailable(install->run.report,
                                                            is_gone ? RUNTIME_INSTALL_GONE_CATALOG : "catalog",
                                                            runtime_json_text(checked, "detail"),
                                                            is_gone ? GONE_CATALOG_FIX : CATALOG_FIX)
                       : 1;
    cJSON_Delete(checked);
    return recorded;
}

static int is_of_catalog(const cJSON *row) {
    const char *id = runtime_json_text(row, "id");
    return id != NULL && (strcmp(id, "catalog") == 0 || strcmp(id, RUNTIME_INSTALL_GONE_CATALOG) == 0);
}

/** Whether message, what a source's check reported, is about one of silent, as each begins with the source's location. */
static int is_about_silent(const char *message, const cJSON *silent) {
    const cJSON *row;
    cJSON_ArrayForEach(row, silent) {
        const char *location = runtime_json_text(row, "location");
        if (location != NULL && strncmp(message, location, strlen(location)) == 0) {
            return 1;
        }
    }
    return 0;
}

/**
 * The refusal of an install whose sources yield too little, beginning with reason and joining what the checks reported
 * under `unavailable` of the sources in silent; NULL when memory runs out.
 */
static cJSON *unyielding_refusal(const cJSON *report, const cJSON *silent, const char *reason, const char *fix) {
    const cJSON *unavailable = cJSON_GetObjectItemCaseSensitive(report, "unavailable");
    size_t count = 1;
    const char **parts = spisor_memory_allocate((2 * (size_t)cJSON_GetArraySize(unavailable) + 1) * sizeof *parts);
    const cJSON *row;
    cJSON *refusal = NULL;
    if (parts == NULL) {
        return NULL;
    }
    parts[0] = reason;
    cJSON_ArrayForEach(row, unavailable) {
        const char *message = runtime_json_text(row, "message");
        if (is_of_catalog(row) && message != NULL && is_about_silent(message, silent)) {
            parts[count] = count == 1 ? ": " : "; ";
            parts[count + 1] = message;
            count += 2;
        }
    }
    refusal = spisor_refusal_json(parts, count, fix);
    spisor_memory_release((void *)parts);
    return refusal;
}

/** The sources in silent as the settings list them, joined by "and"; freed, NULL when memory runs out. */
static char *listed_entries(const cJSON *silent) {
    spisor_text text;
    const cJSON *row;
    int is_whole = 1;
    spisor_text_start(&text);
    cJSON_ArrayForEach(row, silent) {
        char *entry = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(row, "source"));
        is_whole = is_whole && entry != NULL;
        spisor_text_add(&text, row == silent->child ? "" : " and ");
        spisor_text_add(&text, entry == NULL ? "" : entry);
        cJSON_free(entry);
    }
    char *entries = spisor_text_finish(&text);
    if (!is_whole) {
        spisor_memory_release(entries);
        entries = NULL;
    }
    return entries;
}

/**
 * How the user gets past the recorded sources in silent, naming the settings file and what to take out of it; freed, NULL
 * when memory runs out.
 *
 * @implNote Nothing drops a recorded source by itself, so without the file the user would be refused at every update.
 */
static char *silent_fix(const runtime_install_settings *settings, const cJSON *silent) {
    char *file = runtime_ecosystem_settings_file_holding(settings->home, settings->portable, SOURCES_KEY);
    char *entries = file == NULL ? NULL : listed_entries(silent);
    const char *parts[5] = {"make it readable again, or take ", entries, " out of " SOURCES_KEY " in ", file,
                            ", then run spisor-host update"};
    char *fix = entries == NULL ? NULL : spisor_joined_text(parts, 5);
    spisor_memory_release(entries);
    spisor_memory_release(file);
    return fix;
}

static cJSON *recorded_refusal(const ecosystem *install, const cJSON *silent, const char *reason) {
    char *fix = silent_fix(&install->settings, silent);
    cJSON *refusal = fix == NULL ? NULL : unyielding_refusal(install->run.report, silent, reason, fix);
    spisor_memory_release(fix);
    return refusal;
}

/** Whether the sources beside those in silent are enough to install from; 0 with *refusal set otherwise. */
static int is_yielding_enough(const ecosystem *install, const cJSON *sources, const cJSON *silent, cJSON **refusal) {
    int missing = cJSON_GetArraySize(silent);
    int is_none_left = missing == cJSON_GetArraySize(sources);
    if (!is_none_left && (missing == 0 || !install->are_sources_recorded)) {
        return 1;
    }
    const char *reason = is_none_left ? "no catalog source yields a catalog, so nothing can be installed"
                                      : "a recorded catalog source yields no catalog, so nothing is switched";
    *refusal = install->are_sources_recorded
                   ? recorded_refusal(install, silent, reason)
                   : unyielding_refusal(install->run.report, silent, reason, CATALOG_FIX);
    return 0;
}

/**
 * Reads the catalog the sources yield, each checked first; 0 with *refusal set when they yield too little, so that such an
 * install writes nothing. A named source that failed beside one that yields stays under `unavailable`.
 */
static int read_catalog(ecosystem *install, const cJSON *sources, cJSON **refusal) {
    char now[RUNTIME_CATALOG_TIME_SIZE];
    if (!runtime_catalog_format_time(runtime_now_milliseconds(), now)) {
        return 0;
    }
    for (const cJSON *source = sources->child; source != NULL; source = source->next) {
        if (!check_source(install, source, now)) {
            return 0;
        }
    }
    cJSON *silent = cJSON_CreateArray();
    install->run.catalog = silent == NULL ? NULL
                                          : runtime_catalog_current_to_install(sources, install->run.cache,
                                                                               !install->are_sources_recorded, silent,
                                                                               refusal);
    int is_read = install->run.catalog != NULL && is_yielding_enough(install, sources, silent, refusal);
    cJSON_Delete(silent);
    return is_read;
}

static const cJSON *item_of(const ecosystem *install, const char *id) {
    return runtime_updates_item(install->run.catalog, id);
}

static int is_in_draft(const ecosystem *install, const char *id) {
    return runtime_active_version(install->run.draft, id) != NULL;
}

/** Whether the catalog lists id as an item of a kind other than plugin, as a pin on a host or a library does. */
static int is_listed_as_no_plugin(const cJSON *catalog, const char *id) {
    const char *kind = runtime_json_text(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(catalog,
                                                                                                             "items"),
                                                                             id),
                                            "kind");
    return kind != NULL && strcmp(kind, "plugin") != 0;
}

/**
 * The plugin ids the settings mention under plugins, a pin on the host, a library or another item the catalog lists
 * as no plugin not making one.
 */
static cJSON *mentioned_plugins(const cJSON *values, const cJSON *catalog) {
    const cJSON *plugins = cJSON_GetObjectItemCaseSensitive(values, "plugins");
    cJSON *mentioned = cJSON_CreateArray();
    for (const cJSON *member = mentioned != NULL && cJSON_IsObject(plugins) ? plugins->child : NULL; member != NULL;
         member = member->next) {
        int plugin = !is_foundation(member->string) && !is_listed_as_no_plugin(catalog, member->string);
        if (plugin && !runtime_install_add_text(mentioned, member->string)) {
            cJSON_Delete(mentioned);
            return NULL;
        }
    }
    return mentioned;
}

static int append_unnamed(cJSON *targets, const cJSON *asked, const cJSON *values) {
    cJSON *unnamed = cJSON_CreateArray();
    for (const cJSON *id = unnamed == NULL || asked == NULL ? NULL : asked->child; id != NULL; id = id->next) {
        int named = runtime_install_holds(unnamed, id->valuestring);
        for (const cJSON *target = targets->child; !named && target != NULL; target = target->next) {
            named = strcmp(runtime_json_text(target, "id"), id->valuestring) == 0;
        }
        if (!named && !runtime_install_add_text(unnamed, id->valuestring)) {
            cJSON_Delete(unnamed);
            return 0;
        }
    }
    cJSON *pinned = unnamed == NULL ? NULL : runtime_pinned_candidates(unnamed, values);
    while (pinned != NULL && pinned->child != NULL) {
        cJSON_AddItemToArray(targets, cJSON_DetachItemViaPointer(pinned, pinned->child));
    }
    int appended = pinned != NULL;
    cJSON_Delete(pinned);
    cJSON_Delete(unnamed);
    return appended;
}

/** The enabled plugins, or defaults when the settings name none, then each requested plugin not named yet. */
static cJSON *plugin_targets(const ecosystem *install) {
    cJSON *mentioned = mentioned_plugins(install->values, install->run.catalog);
    cJSON *targets = mentioned == NULL ? NULL
                     : cJSON_GetArraySize(mentioned) == 0 ? cJSON_CreateArray()
                                                          : runtime_plugin_candidates(install->values, NULL);
    if (targets != NULL && cJSON_GetArraySize(mentioned) == 0 && !append_unnamed(targets, install->defaults, install->values)) {
        cJSON_Delete(targets);
        targets = NULL;
    }
    if (targets != NULL && !append_unnamed(targets, install->requested, install->values)) {
        cJSON_Delete(targets);
        targets = NULL;
    }
    cJSON_Delete(mentioned);
    return targets;
}

/** @implNote Only an id the settings never mention is enabled unasked, so a plugin the user turned off stays off. */
static int needs_enabling(const ecosystem *install, const char *id, const cJSON *mentioned) {
    int asked = runtime_install_holds(install->requested, id);
    return (asked || !runtime_install_holds(mentioned, id)) && !runtime_plugin_enabled(install->values, id);
}

/** Notes id among the plugins to enable once the set is in use; 0 when memory runs out. */
static int note_enabling(ecosystem *install, const char *id) {
    cJSON *enabling = cJSON_GetObjectItemCaseSensitive(install->unfinished, "enable");
    enabling = enabling != NULL ? enabling : cJSON_AddArrayToObject(install->unfinished, "enable");
    return enabling != NULL && runtime_install_add_text(enabling, id);
}

/**
 * Whether the catalog lists a language-host item for the language plugin id is written in, a plugin it does not list
 * being left for install to report as absent; 0 having reported it unavailable when it lists none, and 0 with
 * *out_of_memory set when memory runs out.
 */
static int is_hosted(ecosystem *install, const char *id, int *out_of_memory) {
    const char *language = runtime_plugin_language(install->run.catalog, id);
    int hosted = language == NULL || runtime_language_host_item(install->run.catalog, language, out_of_memory) != NULL;
    if (!hosted && !*out_of_memory) {
        cJSON *refusal = runtime_unhosted_language_refusal(language);
        *out_of_memory = !runtime_install_report_refusal(install->run.report, id, refusal);
    }
    return hosted && !*out_of_memory;
}

/** Stores the plugin of target {id, pin?} when its language has a host; 0 only when memory runs out. */
static int store_plugin(ecosystem *install, const cJSON *target) {
    int out_of_memory = 0;
    if (!is_hosted(install, runtime_json_text(target, "id"), &out_of_memory)) {
        install->run.is_incomplete = 1;
        return !out_of_memory;
    }
    runtime_install_drafted(&install->run, target, "plugin", &out_of_memory);
    return !out_of_memory;
}

static int store_plugins(ecosystem *install) {
    cJSON *targets = plugin_targets(install);
    cJSON *mentioned = targets == NULL ? NULL : mentioned_plugins(install->values, install->run.catalog);
    int stored = mentioned != NULL;
    const cJSON *target;
    cJSON_ArrayForEach(target, targets) {
        const char *id = runtime_json_text(target, "id");
        stored = stored && store_plugin(install, target) &&
                 (!is_in_draft(install, id) || !needs_enabling(install, id, mentioned) || note_enabling(install, id));
    }
    cJSON_Delete(mentioned);
    cJSON_Delete(targets);
    return stored;
}

static int is_text(const char *text, const char *expected) {
    return text != NULL && strcmp(text, expected) == 0;
}

/** Stores id, in use already and of kind, as the catalog lists it now; 0 only when memory runs out. */
static int store_again(ecosystem *install, const char *id, const char *kind) {
    if (!is_text(kind, "plugin")) {
        return runtime_install_pinned_one(&install->run, id, kind);
    }
    int out_of_memory = 0;
    if (!is_hosted(install, id, &out_of_memory)) {
        install->run.is_incomplete = 1;
        return !out_of_memory;
    }
    return runtime_install_pinned_one(&install->run, id, kind);
}

/**
 * Stores every other plugin, language host, interface and library in use, so that the whole set moves together and none
 * is left at a version written for the hosts before.
 *
 * @implNote What only names what each host boots, as a set without items does, says nothing of an interface or a
 * language host no plugin here needs, so those are left out unless the draft holds what they boot.
 */
static int store_in_use(ecosystem *install) {
    const cJSON *used;
    int stored = 1;
    cJSON_ArrayForEach(used, install->run.in_use) {
        const char *kind = runtime_json_text(item_of(install, used->string), "kind");
        int is_booted = cJSON_HasObjectItem(cJSON_GetObjectItemCaseSensitive(install->run.draft, "hosts"),
                                            used->string);
        int is_wanted = is_text(kind, "plugin") || is_text(kind, "library") ||
                        (is_booted && (is_text(kind, "language-host") || is_text(kind, "interface")));
        if (stored && is_wanted && !cJSON_HasObjectItem(install->run.stored, used->string)) {
            stored = store_again(install, used->string, kind);
        }
    }
    return stored;
}

static const char *item_member(const ecosystem *install, const char *id, const char *member) {
    return runtime_json_text(
        cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(install->run.catalog, "items"), id), member);
}

/**
 * Adds language to languages unless it holds it already or the catalog lists no host item for it, whose plugins were
 * reported unavailable when they were refused; 0 when memory runs out.
 */
static int add_language(const ecosystem *install, cJSON *languages, const char *language) {
    int out_of_memory = 0;
    if (language == NULL || runtime_install_holds(languages, language)) {
        return 1;
    }
    if (runtime_language_host_item(install->run.catalog, language, &out_of_memory) == NULL) {
        return !out_of_memory;
    }
    return runtime_install_add_text(languages, language);
}

/**
 * The languages whose host this install stores: each one a plugin of the draft is written in, as an array of texts;
 * NULL when memory runs out.
 *
 * @implNote A loader's in-process entry runs its front door's layer, the language of its first required plugin or
 * else of the plugins it enables, so its host comes with that plugin and an entry needs no host of its own.
 */
static cJSON *hosted_languages(const ecosystem *install) {
    cJSON *languages = cJSON_CreateArray();
    int built = languages != NULL;
    const cJSON *item;
    cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(install->run.draft, "items")) {
        built = built && add_language(install, languages, runtime_plugin_language(install->run.catalog, item->string));
    }
    if (!built) {
        cJSON_Delete(languages);
        return NULL;
    }
    return languages;
}

/** Whether a host of the draft, a language host or a background host, starts on the JavaScript runtime. */
static int starts_javascript(const ecosystem *install) {
    const cJSON *item;
    cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(install->run.draft, "items")) {
        if (is_text(item_member(install, item->string, "kind"), "language-host") &&
            is_text(item_member(install, item->string, "runtime"), RUNTIME_LAYER_JAVASCRIPT)) {
            return 1;
        }
    }
    cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(install->unfinished, "background")) {
        if (is_text(item_member(install, runtime_json_text(item, "id"), "runtime"), RUNTIME_LAYER_JAVASCRIPT)) {
            return 1;
        }
    }
    return 0;
}

/**
 * @implNote A language's host and forebay-library come only with a plugin written in that language. forebay-library
 * comes with every language host because any plugin it runs may consume the services the host offers from it.
 */
static int store_language_hosts(ecosystem *install) {
    cJSON *languages = hosted_languages(install);
    int stored = languages != NULL && (cJSON_GetArraySize(languages) == 0 ||
                                       runtime_install_pinned_one(&install->run, RUNTIME_FOREBAY_LIBRARY_ID,
                                                                  "library"));
    const cJSON *language;
    cJSON_ArrayForEach(language, languages) {
        stored = stored && runtime_install_language_host(&install->run, language->valuestring);
    }
    cJSON_Delete(languages);
    return stored;
}

/** Finds the Node the hosts of the draft pin when one starts on it, noting it to be used once they are in use. */
static int store_javascript(ecosystem *install) {
    return !starts_javascript(install) ||
           (runtime_install_acquire_javascript(&install->run) &&
            runtime_install_copy_into(install->unfinished, "javascript",
                                      cJSON_GetObjectItemCaseSensitive(install->run.report, "javascript")));
}

/** Reports that two interface items or more are listed and none is chosen, naming each; 0 when memory runs out. */
static int report_unchosen(ecosystem *install, const cJSON *ids) {
    char *listed = runtime_joined_interface_ids(ids);
    const char *parts[3] = {"the catalog lists more than one interface, ", listed,
                            ", and spisor-host's interface setting chooses none"};
    const char *fix_parts[3] = {"set spisor-host's interface setting to one of ", listed, ", or to none"};
    char *message = listed == NULL ? NULL : spisor_joined_text(parts, 3);
    char *fix = listed == NULL ? NULL : spisor_joined_text(fix_parts, 3);
    int reported = message != NULL && fix != NULL &&
                   runtime_install_report_unavailable(install->run.report, RUNTIME_INTERFACE_SETTING, message, fix);
    spisor_memory_release(fix);
    spisor_memory_release(message);
    spisor_memory_release(listed);
    return reported;
}

/** Stores the interface item id, which boots runtime; 0 only when memory runs out. */
static int store_chosen_interface(ecosystem *install, const char *id) {
    static const char *const libraries[1] = {RUNTIME_LIBRARY_ID};
    return runtime_install_pinned_one(&install->run, id, "interface") &&
           runtime_draft_boot(&install->run, id, libraries, 1);
}

/**
 * Stores the interface spisor-host's `interface` setting names, none for `none`, else the catalog's one interface
 * item; an install with none is headless. 0 only when memory runs out.
 */
static int install_interface(ecosystem *install) {
    runtime_interface_choice choice = runtime_choose_interface(install->values, install->run.catalog);
    int done = choice.kind == RUNTIME_INTERFACE_HEADLESS;
    if (choice.kind == RUNTIME_INTERFACE_CHOSEN) {
        done = store_chosen_interface(install, choice.id);
    } else if (choice.kind == RUNTIME_INTERFACE_UNCHOSEN) {
        done = report_unchosen(install, choice.listed);
    }
    runtime_free_interface_choice(&choice);
    return done;
}

static int take_report(void *taker) {
    ecosystem *install = taker;
    install->is_taken = install->take == NULL || install->take(install->run.report, install->taken) == SPISOR_OK;
    return install->is_taken;
}

/** Takes done out of what the set keeps, with the report taken first, and taken again when a refusal adds to it. */
static int settle_taken(ecosystem *install, const cJSON *done) {
    cJSON *refusal = NULL;
    return take_report(install) &&
           (runtime_settle_done(&install->run, done, &refusal) ||
            (refusal != NULL &&
             runtime_install_report_refusal(install->run.report, RUNTIME_ECOSYSTEM_HOST_ID, refusal) &&
             take_report(install)));
}

/** Whether the finish did or refused something after the report was taken with the parts that are no host's. */
static int has_more_to_tell(const ecosystem *install, const runtime_finished *finished) {
    const cJSON *rows;
    cJSON_ArrayForEach(rows, finished->done) {
        if (cJSON_GetArraySize(rows) > 0) {
            return 1;
        }
    }
    return !install->is_taken || finished->is_refused;
}

/** Does what stands in the set as unfinished, now that it is in use. */
static int finish(ecosystem *install) {
    runtime_finished finished = {NULL, 0};
    int is_finished = runtime_finish_steps(&install->run, install->unfinished, RUNTIME_FINISH_EVERYTHING, &finished) &&
                      (!has_more_to_tell(install, &finished) || settle_taken(install, finished.done));
    cJSON_Delete(finished.done);
    return is_finished;
}

/** Stores every item of the set beside the installed ones, none of which is touched; 0 only when memory runs out. */
static int store_all(ecosystem *install) {
    static const char *const libraries[1] = {RUNTIME_LIBRARY_ID};
    runtime_install_run *run = &install->run;
    return runtime_install_pinned_one(run, RUNTIME_ECOSYSTEM_HOST_ID, "host") &&
           runtime_install_pinned_one(run, RUNTIME_LIBRARY_ID, "library") &&
           runtime_draft_boot(run, RUNTIME_ECOSYSTEM_HOST_ID, libraries, 1) && store_plugins(install) &&
           runtime_install_store_loaders(run, install->unfinished) &&
           runtime_install_store_native_hosts(run, install->unfinished) &&
           store_in_use(install) && store_language_hosts(install) && install_interface(install) &&
           store_javascript(install);
}

/** Notes what every finish needs from this call: the sources, the applications settled and the names approved. */
static int note_call(ecosystem *install) {
    return cJSON_AddTrueToObject(install->unfinished, RUNTIME_UNFINISHED_OWN_HOST) != NULL &&
           runtime_install_copy_into(install->unfinished, "sources", install->sources) &&
           runtime_install_copy_into(install->unfinished, "applications",
                                     cJSON_GetObjectItemCaseSensitive(install->run.report, "applications")) &&
           runtime_install_copy_into(install->unfinished, "approvedCommands", install->run.approved_commands);
}

static int install_all(ecosystem *install, cJSON **refusal) {
    install->values = read_catalog(install, install->sources, refusal)
                          ? runtime_install_settings_values(&install->settings, 1, 1, refusal)
                          : NULL;
    install->run.values = install->values;
    if (install->values == NULL || !runtime_may_install(&install->run, refusal) ||
        !runtime_install_knows_hosts(&install->run, refusal) ||
        !runtime_install_knows_commands(&install->run, refusal) ||
        !runtime_start_draft(&install->run, refusal) ||
        !runtime_install_resolve_applications(&install->run, refusal) || !note_call(install) || !store_all(install)) {
        return 0;
    }
    runtime_switch outcome = runtime_switch_to_draft(&install->run, install->unfinished);
    return outcome == RUNTIME_SWITCHED ? finish(install) : outcome == RUNTIME_STAYED && take_report(install);
}

static int read_request(const runtime_install_ecosystem_request *request, ecosystem *install) {
    install->run.places = request->places;
    install->run.portable = runtime_install_place(request->places, "portable");
    install->run.state = runtime_install_place(request->places, "state");
    install->run.cache = runtime_install_place(request->places, "cache");
    install->run.environment = request->environment;
    install->run.choices = request->choices;
    install->run.approved_commands = request->approved_commands;
    install->run.hosts = request->hosts;
    install->run.platform = request->platform == NULL ? runtime_platform_key() : request->platform;
    install->defaults = request->defaults;
    install->requested = request->requested;
    return install->run.portable != NULL && install->run.state != NULL && install->run.cache != NULL &&
           cJSON_IsObject(install->run.environment) && is_choice_map(install->run.choices) &&
           (install->defaults == NULL || is_text_array(install->defaults)) &&
           (install->requested == NULL || is_text_array(install->requested)) &&
           (install->run.hosts == NULL || is_text_array(install->run.hosts)) && install->run.platform != NULL &&
           runtime_is_platform_key(install->run.platform);
}

/**
 * Whether sources is an array of catalog sources as catalog.sources reads them; 0 with *refusal set otherwise, or
 * left NULL when memory ran out reading them.
 */
static int are_sources(const cJSON *sources, cJSON **refusal) {
    runtime_catalog_location *read = NULL;
    size_t count = 0;
    char *problem = NULL;
    int is_array = cJSON_IsArray(sources);
    int usable = is_array && runtime_catalog_sources_of(sources, &read, &count, &problem);
    if (!usable && (!is_array || problem != NULL)) {
        const char *parts[2] = {"the sources hold an entry that is no catalog source: ",
                                problem == NULL ? "they are not an array" : problem};
        *refusal = spisor_refusal_json(parts, 2, ECOSYSTEM_FIX);
    }
    spisor_memory_release(problem);
    spisor_memory_release(read);
    return usable;
}

cJSON *runtime_install_ecosystem(const runtime_install_ecosystem_request *request,
                                 runtime_install_ecosystem_taker take, void *taken, cJSON **refusal) {
    *refusal = NULL;
    if (!are_sources(request->sources, refusal)) {
        return NULL;
    }
    ecosystem install;
    memset(&install, 0, sizeof install);
    install.run.servers = &install.servers;
    install.take = take;
    install.taken = taken;
    install.run.take_report = take_report;
    install.run.taker = &install;
    if (!read_request(request, &install)) {
        *refusal = runtime_refusal("the call carries no usable sources, places, environment or choices", ECOSYSTEM_FIX);
        return NULL;
    }
    install.home = runtime_install_own_home(install.run.state, RUNTIME_ECOSYSTEM_HOST_ID);
    install.settings.home = install.home;
    install.settings.portable = install.run.portable;
    install.settings.state = install.run.state;
    install.sources = request->sources;
    install.are_sources_recorded = request->are_sources_recorded;
    install.run.report = runtime_install_new_report();
    install.unfinished = cJSON_CreateObject();
    int done = install.home != NULL && install.run.report != NULL && install.unfinished != NULL &&
               install_all(&install, refusal);
    cJSON *report = done ? install.run.report : NULL;
    if (!done) {
        cJSON_Delete(install.run.report);
    }
    runtime_end_draft(&install.run);
    cJSON_Delete(install.unfinished);
    cJSON_Delete(install.values);
    cJSON_Delete(install.run.catalog);
    spisor_memory_release(install.home);
    return report;
}
