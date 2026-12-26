#include "install_fixture.h"
#include "recorded_hints.h"

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

#include "active_set.h"
#include "cache.h"
#include "config.h"
#include "install_draft.h"
#include "install_finish.h"
#include "file_times.h"
#include "updates_catalog.h"

#define LOADER "claude-loader"
#define DOOR "door"
#if defined(_WIN32)
#define STARTER "spisor-boot.exe"
#else
#define STARTER "spisor-boot"
#endif

static void place_application(const install_base *base) {
#if defined(_WIN32)
    write_in(base->path, "claude.cmd", "@echo off\r\n");
#else
    char *path = runtime_joined(base->path, "claude");
    write_file(path, "#!/bin/sh\n");
    CHECK(chmod(path, 0755) == 0);
    spisor_memory_release(path);
#endif
}

/** spisor-host at version, the spisor-boot it carries holding that version. */
static void list_spisor_host(install_base *base, const char *version) {
    char key[128];
    list_host(base, "spisor-host", version, "native", NULL);
    snprintf(key, sizeof key, "%s/" STARTER, runtime_platform_key());
    cJSON *versions = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(base->items, "spisor-host"),
                                                       "versions");
    cJSON *files = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(versions, version), "files");
    cJSON_AddItemToObject(files, key, served_reference(base, "spisor-host", version, key, version));
}

static void expect_starter(const install_base *base, const char *version, const char *label) {
    char *starter = text_in(base->cache, "boot/" STARTER);
    check_text(starter, version, label);
    spisor_memory_release(starter);
}

/**
 * The set at version: a loader asking for the command fx and the plugin door, that plugin, its host and the libraries.
 */
static void list_set(install_base *base, const char *version) {
    cJSON *application = application_with_hook_entry("claude", "claude", "{}");
    cJSON_ReplaceItemInObjectCaseSensitive(application, "label", cJSON_CreateString("Claude Code"));
    list_loader_requiring(base, LOADER, version, application, "[\"fx\"]", 0, "[]", "[\"" DOOR "\"]");
    list_plugin(base, DOOR, version, "fixture-one");
    list_plugin(base, "announcer", version, "fixture-one");
    list_spisor_host(base, version);
    list_library(base, "runtime", version);
    list_library(base, "forebay-library", version);
    list_language_host(base, "fixture-one", "native", version, "{\"entry\": \"program\", \"runtime\": \"native\"}");
    write_catalog(base);
}

static cJSON *install(const install_base *base, const char *label) {
    return expect_report(install_with(base, "{\"defaults\": [\"announcer\"]}", NULL), label);
}

static void start_with_set(install_base *base, const char *label) {
    start_install_base(base, "switch", label);
    place_application(base);
    list_set(base, "1.0.0");
    cJSON *report = install(base, "the first set");
    expect_json(cJSON_GetObjectItemCaseSensitive(report, "unavailable"), "[]", "the first set's unavailable");
    cJSON_Delete(report);
}

/** Every version the record holds is version, and so is the spisor-boot in place. */
static void expect_set(const install_base *base, const char *version, const char *label) {
    expect_starter(base, version, label);
    static const char *const ids[] = {"spisor-host", "runtime", "forebay-library", "fixture-one-host", LOADER, DOOR,
                                      "announcer"};
    cJSON *set = recorded_set(base->cache);
    for (size_t index = 0; index < sizeof ids / sizeof ids[0]; index++) {
        check_text(runtime_active_version(set, ids[index]), version, label);
    }
    check_text(text_at(set, "host"), version, label);
    check_text(cJSON_GetStringValue(value_at(set, "libraries/runtime/version")), version, label);
    check_text(cJSON_GetStringValue(value_at(set, "hosts/fixture-one-host/host")), version, label);
    check_text(cJSON_GetStringValue(value_at(set, "hosts/fixture-one-host/libraries/forebay-library/version")), version,
               label);
    cJSON_Delete(set);
}

static void expect_registered(const install_base *base, const char *version, const char *label) {
    cJSON *loader = json_in(base->state, "hosts/" LOADER ".json");
    cJSON *host = json_in(base->state, "hosts/spisor-host.json");
    check_text(text_at(loader, "version"), version, label);
    check_text(text_at(host, "version"), version, label);
    cJSON_Delete(host);
    cJSON_Delete(loader);
}

/** What a start of the loader would run, whose own home names no catalog source. */
static void expect_started(const install_base *base, const char *expected_json, const char *label) {
    char *home = runtime_joined(base->user, "homes/claude");
    int failed = 0;
    cJSON *catalog = NULL;
    cJSON *refusal = NULL;
    cJSON *settings = runtime_read_ecosystem_settings(home, NULL, base->portable, &failed);
    cJSON *resolved = runtime_updates_resolve_plugins(settings, NULL, base->cache, &catalog, &refusal);
    expect_json(value_at(resolved, "run"), expected_json, label);
    cJSON_Delete(resolved);
    cJSON_Delete(settings);
    cJSON_Delete(refusal);
    cJSON_Delete(catalog);
    spisor_memory_release(home);
}

static cJSON *swept(const install_base *base) {
    cJSON *refusal = NULL;
    cJSON *removed = runtime_cache_sweep(base->cache, base->state, &refusal);
    CHECK(removed != NULL);
    cJSON_Delete(refusal);
    return removed;
}

static void unserve(const install_base *base, const char *rest) {
    char *served = runtime_joined(base->catalog, rest);
    CHECK(remove(served) == 0);
    spisor_memory_release(served);
}

/** Installs 1.1.0 with the file at rest missing, which has to leave everything the first set reads as it was. */
static void expect_nothing_changed_without(const char *label, const char *missing_id, const char *rest) {
    install_base base;
    start_with_set(&base, label);
    char *record = text_in(base.cache, "hosts/spisor-host.json");
    char *settings = text_in(base.state, "home/spisor-host/config/settings.json");
    list_set(&base, "1.1.0");
    unserve(&base, rest);
    cJSON *report = install(&base, label);
    char *unavailable = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(report, "unavailable"));
    CHECK(unavailable != NULL && strstr(unavailable, missing_id) != NULL &&
          strstr(unavailable, "the installed ones stay in use") != NULL);
    expect_json(cJSON_GetObjectItemCaseSensitive(report, "loaders"), "[]", "no loader registered");
    cJSON_free(unavailable);
    cJSON_Delete(report);
    expect_set(&base, "1.0.0", label);
    expect_registered(&base, "1.0.0", label);
    expect_started(&base, "{\"announcer\":\"1.0.0\",\"door\":\"1.0.0\"}", label);
    char *record_after = text_in(base.cache, "hosts/spisor-host.json");
    char *settings_after = text_in(base.state, "home/spisor-host/config/settings.json");
    check_text(record_after, record, "the record");
    check_text(settings_after, settings, "spisor-host's settings");
    spisor_memory_release(settings_after);
    spisor_memory_release(record_after);
    spisor_memory_release(settings);
    spisor_memory_release(record);
    finish_install_base(&base);
}

static void leaves_the_set_as_it_is_when_one_item_of_the_new_one_cannot_be_stored(void) {
    expect_nothing_changed_without("door", "\"door\"", "files/door/1.1.0/plugin.json");
    expect_nothing_changed_without("plugin", "\"announcer\"", "files/announcer/1.1.0/plugin.json");
    expect_nothing_changed_without("loader", "\"" LOADER "\"", "files/" LOADER "/1.1.0/host.json");
    expect_nothing_changed_without("library", "\"forebay-library\"", "files/forebay-library/1.1.0/library.bin");
    expect_nothing_changed_without("language", "\"fixture-one-host\"", "files/fixture-one-host/1.1.0/host.json");
}

static void moves_everything_at_once_and_back_again_with_the_source(void) {
    install_base base;
    start_with_set(&base, "back");
    list_set(&base, "1.1.0");
    cJSON *report = install(&base, "forward");
    expect_json(cJSON_GetObjectItemCaseSensitive(report, "unavailable"), "[]", "forward's unavailable");
    cJSON_Delete(report);
    expect_set(&base, "1.1.0", "forward");
    expect_registered(&base, "1.1.0", "forward");
    expect_started(&base, "{\"announcer\":\"1.1.0\",\"door\":\"1.1.0\"}", "forward");
    cJSON *set = recorded_set(base.cache);
    CHECK(value_at(set, "unfinished") == NULL);
    check_text(cJSON_GetStringValue(value_at(set, "previous/door/version")), "1.0.0", "the set before");
    cJSON_Delete(set);
    cJSON_Delete(swept(&base));
    CHECK(exists_in(base.cache, "bundles/door/1.0.0/plugin.json"));

    cJSON_Delete(base.items);
    base.items = cJSON_CreateObject();
    list_set(&base, "1.0.0");
    char *index = runtime_joined(base.catalog, "catalog.json");
    char *older = runtime_joined(base.catalog, "older.json");
    CHECK(rename(index, older) == 0);
    cJSON *sources = local_sources(&base);
    cJSON_ReplaceItemInObjectCaseSensitive(sources->child, "path", cJSON_CreateString(older));
    char *text = cJSON_PrintUnformatted(sources);
    char extra[2048];
    snprintf(extra, sizeof extra, "{\"sources\": %s}", text);
    cJSON_Delete(expect_report(install_with(&base, extra, NULL), "back"));
    expect_set(&base, "1.0.0", "back");
    expect_registered(&base, "1.0.0", "back");
    expect_started(&base, "{\"announcer\":\"1.0.0\",\"door\":\"1.0.0\"}", "back");
    cJSON *settings = ecosystem_settings(&base, 1, 0);
    check_text(text_at(value_at(settings, "catalog/sources")->child, "path"), older,
               "the source gone back to is first");
    cJSON_Delete(settings);
    cJSON_free(text);
    cJSON_Delete(sources);
    spisor_memory_release(older);
    spisor_memory_release(index);
    finish_install_base(&base);
}

/** What an install stopped right after its switch leaves: the new record over the registrations of the set before. */
static void stop_after_the_switch(install_base *base, const cJSON *unfinished) {
    cJSON *set = recorded_set(base->cache);
    CHECK(cJSON_AddItemToObject(set, "unfinished", cJSON_Duplicate(unfinished, 1)));
    write_recorded_set(base->cache, set);
    cJSON_Delete(set);
}

static cJSON *finish(const install_base *base, int *finished) {
    cJSON *places = places_of(base);
    cJSON *environment = environment_of(base);
    cJSON *refusal = NULL;
    *finished = runtime_finish_install(places, environment, RUNTIME_FINISH_EVERYTHING, NULL, &refusal);
    cJSON_Delete(environment);
    cJSON_Delete(places);
    return refusal;
}

static void whatever_starts_next_finishes_an_install_stopped_after_its_switch(void) {
    install_base base;
    int finished = 0;
    start_with_set(&base, "stopped");
    list_set(&base, "1.1.0");
    char *old_loader = text_in(base.state, "hosts/" LOADER ".json");
    char *old_host = text_in(base.state, "hosts/spisor-host.json");
    cJSON_Delete(install(&base, "the set that was stopped"));
    write_in(base.state, "hosts/" LOADER ".json", old_loader);
    write_in(base.state, "hosts/spisor-host.json", old_host);
    cJSON *unfinished = parsed("{\"ownHost\": true, \"enable\": [\"" DOOR "\"], \"applications\": [], "
                               "\"background\": []}");
    cJSON *loader = cJSON_AddObjectToObject(unfinished, "row");
    cJSON_AddStringToObject(loader, "id", LOADER);
    loader = cJSON_DetachItemFromObjectCaseSensitive(unfinished, "row");
    cJSON_AddItemToArray(cJSON_AddArrayToObject(unfinished, "loaders"), loader);
    stop_after_the_switch(&base, unfinished);
    expect_registered(&base, "1.0.0", "stopped before it registered");
    CHECK(finish(&base, &finished) == NULL && finished);
    expect_registered(&base, "1.1.0", "finished");
    cJSON *set = recorded_set(base.cache);
    CHECK(value_at(set, "unfinished") == NULL);
    cJSON_Delete(set);
    expect_set(&base, "1.1.0", "the finished set");
    cJSON_Delete(unfinished);
    spisor_memory_release(old_host);
    spisor_memory_release(old_loader);
    finish_install_base(&base);
}

/** A step refused is kept for the next start, which finds it done once what refused it is gone. */
static void keeps_what_was_refused_after_the_switch_until_it_succeeds(void) {
    install_base base;
    int finished = 1;
    start_with_set(&base, "refused");
    char *settings = runtime_joined(base.state, "home/spisor-host/config/settings.json");
    char *held = text_in(base.state, "home/spisor-host/config/settings.json");
    CHECK(remove(settings) == 0);
    write_in(settings, "held", "a folder in the place of the settings");
    list_set(&base, "1.1.0");
    cJSON *unfinished = cJSON_CreateObject();
    cJSON_AddItemToObject(unfinished, "sources", local_sources(&base));
    stop_after_the_switch(&base, unfinished);
    cJSON *refusal = finish(&base, &finished);
    CHECK(!finished && text_at(refusal, "message") != NULL && text_at(refusal, "fix") != NULL);
    cJSON *set = recorded_set(base.cache);
    CHECK(value_at(set, "unfinished/sources") != NULL);
    cJSON_Delete(set);
    CHECK(runtime_remove_tree(settings) == SPISOR_OK);
    write_file(settings, held);
    cJSON_Delete(refusal);
    refusal = finish(&base, &finished);
    CHECK(finished && refusal == NULL);
    cJSON_Delete(refusal);
    cJSON_Delete(unfinished);
    spisor_memory_release(held);
    spisor_memory_release(settings);
    finish_install_base(&base);
}

/** An install of the base's catalog, its draft started; places and environment stay the caller's. */
static runtime_install_run started_run(const install_base *base, const cJSON *places, const cJSON *environment) {
    runtime_install_run run;
    cJSON *refusal = NULL;
    memset(&run, 0, sizeof run);
    run.places = places;
    run.portable = base->portable;
    run.state = base->state;
    run.cache = base->cache;
    run.environment = environment;
    run.platform = runtime_platform_key();
    run.catalog = cJSON_CreateObject();
    cJSON_AddItemToObject(run.catalog, "items", cJSON_Duplicate(base->items, 1));
    run.report = parsed("{\"installed\": [], \"cached\": [], \"unavailable\": []}");
    CHECK(runtime_start_draft(&run, &refusal));
    return run;
}

static void keeps_what_another_install_added_while_it_stored(void) {
    install_base base;
    int out_of_memory = 0;
    start_with_set(&base, "beside-another");
    list_plugin(&base, "theirs", "1.0.0", "fixture-one");
    list_plugin(&base, "ours", "1.0.0", "fixture-one");
    write_catalog(&base);
    cJSON *places = places_of(&base);
    cJSON *environment = environment_of(&base);
    runtime_install_run run = started_run(&base, places, environment);
    cJSON_Delete(expect_report(install_with(&base, "{\"requested\": [\"theirs\"]}", NULL), "the other install"));
    cJSON *target = parsed("{\"id\": \"ours\"}");
    check_text(runtime_install_drafted(&run, target, "plugin", &out_of_memory), "1.0.0", "stored meanwhile");
    cJSON *unfinished = cJSON_CreateObject();
    CHECK(runtime_switch_to_draft(&run, unfinished) == RUNTIME_SWITCHED);
    cJSON *set = recorded_set(base.cache);
    check_text(runtime_active_version(set, "theirs"), "1.0.0", "what the other install added");
    check_text(runtime_active_version(set, "ours"), "1.0.0", "what this one added");
    runtime_end_draft(&run);
    cJSON_Delete(set);
    cJSON_Delete(unfinished);
    cJSON_Delete(target);
    cJSON_Delete(run.catalog);
    cJSON_Delete(run.report);
    cJSON_Delete(environment);
    cJSON_Delete(places);
    finish_install_base(&base);
}

/** The run record of an open window of the loader. */
static void open_window(const install_base *base) {
    char window[512];
    snprintf(window, sizeof window,
             "{\"pid\": %d, \"aliveAt\": %.0f, \"checkMilliseconds\": 60000, \"run\": {\"" LOADER "\": \"1.0.0\"}}",
             (int)fixture_process_id(), runtime_now_milliseconds());
    write_in(base->state, "bundles/runs/" LOADER "/window.json", window);
}

/** What stands in the place of the record, NULL for nothing there. */
static void replace_record(const install_base *base, const char *text) {
    char *record = runtime_joined(base->cache, "hosts/spisor-host.json");
    CHECK(remove(record) == 0);
    if (text != NULL) {
        write_file(record, text);
    }
    spisor_memory_release(record);
}

/** An open window is seen by its own record, also where the one of what is in use says nothing. */
static void refuses_beside_an_open_window_without_a_record_it_can_read(void) {
    static const char *const texts[] = {NULL, "", "[]", "{\"libraries\": {}, \"host\": \"1.0.0\", \"items\": 5}"};
    for (size_t index = 0; index < sizeof texts / sizeof texts[0]; index++) {
        install_base base;
        start_with_set(&base, "window-without-record");
        list_set(&base, "1.1.0");
        replace_record(&base, texts[index]);
        open_window(&base);
        catalog_answer answer = install_with(&base, "{\"defaults\": [\"announcer\"]}", NULL);
        const char *message = text_at(answer.tree, "message");
        CHECK(message != NULL && strstr(message, "an open window of Claude Code still runs") != NULL);
        cJSON_Delete(answer.tree);
        char *after = text_in(base.cache, "hosts/spisor-host.json");
        CHECK(texts[index] == NULL ? after == NULL : after != NULL && strcmp(after, texts[index]) == 0);
        spisor_memory_release(after);
        finish_install_base(&base);
    }
}

/** A record another version wrote, or a hand, is taken for none: nothing of it is used, and an install keeps a copy. */
static void takes_a_record_of_another_shape_for_unreadable(void) {
    static const char *const changes[] = {
        "{\"items\": {\"door\": {}}}",
        "{\"items\": {\"door\": \"1.0.0\"}}",
        "{\"items\": {\"door\": {\"version\": 5, \"content\": \"x\"}}}",
        "{\"items\": []}",
        "{\"hosts\": {\"fixture-one-host\": 5}}",
        "{\"hosts\": \"x\"}",
        "{\"libraries\": []}",
        "{\"host\": 5}",
        "{\"previous\": {\"door\": \"1.0.0\"}}",
        "{\"unfinished\": \"x\"}",
        "{\"unfinished\": {\"loaders\": [{\"name\": \"x\"}]}}",
        "{\"unfinished\": {\"loaders\": [5]}}",
        "{\"unfinished\": {\"background\": [{}]}}",
        "{\"unfinished\": {\"enable\": [5]}}",
        "{\"unfinished\": {\"sources\": \"x\"}}",
        "{\"unfinished\": {\"applications\": [5]}}",
        "{\"unfinished\": {\"approvedCommands\": [5]}}",
        "{\"unfinished\": {\"javascript\": 5}}",
    };
    for (size_t index = 0; index < sizeof changes / sizeof changes[0]; index++) {
        install_base base;
        int finished = 0;
        int out_of_memory = 0;
        start_with_set(&base, "other-shape");
        cJSON *set = recorded_set(base.cache);
        cJSON *change = parsed(changes[index]);
        cJSON *member = cJSON_DetachItemViaPointer(change, change->child);
        cJSON_DeleteItemFromObjectCaseSensitive(set, member->string);
        cJSON_AddItemToObject(set, member->string, member);
        write_recorded_set(base.cache, set);
        CHECK(runtime_read_active_set(base.cache, &out_of_memory) == NULL && !out_of_memory);
        cJSON *refusal = finish(&base, &finished);
        CHECK(finished && refusal == NULL);
        char *record = text_in(base.cache, "hosts/spisor-host.json");
        list_set(&base, "1.1.0");
        cJSON *report = install(&base, changes[index]);
        expect_json(value_at(report, "unavailable"), "[]", changes[index]);
        expect_set(&base, "1.1.0", changes[index]);
        expect_registered(&base, "1.1.0", changes[index]);
        char *kept = text_in(base.cache, "hosts/spisor-host.json.unreadable");
        check_text(kept, record, "the copy of what could not be read");
        spisor_memory_release(kept);
        spisor_memory_release(record);
        cJSON_Delete(report);
        cJSON_Delete(refusal);
        cJSON_Delete(change);
        cJSON_Delete(set);
        finish_install_base(&base);
    }
}

/** An older version beside a newer one never puts its own record in the place of the newer one's. */
static void leaves_a_record_of_a_newer_format_as_it_is(void) {
    install_base base;
    int out_of_memory = 0;
    start_with_set(&base, "newer-format");
    cJSON *set = recorded_set(base.cache);
    cJSON_AddNumberToObject(set, "format", 2);
    write_recorded_set(base.cache, set);
    CHECK(runtime_read_active_set(base.cache, &out_of_memory) == NULL && !out_of_memory);
    char *record = text_in(base.cache, "hosts/spisor-host.json");
    list_set(&base, "1.1.0");
    catalog_answer answer = install_with(&base, "{\"defaults\": [\"announcer\"]}", NULL);
    char *after = text_in(base.cache, "hosts/spisor-host.json");
    char *kept = text_in(base.cache, "hosts/spisor-host.json.unreadable");
    check_text(after, record, "the record a newer version wrote");
    CHECK(kept == NULL);
    cJSON_Delete(answer.tree);
    spisor_memory_release(kept);
    spisor_memory_release(after);
    spisor_memory_release(record);
    cJSON_Delete(set);
    finish_install_base(&base);
}

/** A window that opens while the files arrive is found by the last look, which a start cannot slip past. */
static void stays_when_a_window_opened_while_it_stored(void) {
    install_base base;
    start_with_set(&base, "window");
    list_set(&base, "0.9.0");
    char *record = text_in(base.cache, "hosts/spisor-host.json");
    cJSON *places = places_of(&base);
    cJSON *environment = environment_of(&base);
    int out_of_memory = 0;
    runtime_install_run run = started_run(&base, places, environment);
    cJSON *target = parsed("{\"id\": \"spisor-host\"}");
    check_text(runtime_install_drafted(&run, target, "host", &out_of_memory), "0.9.0", "stored beside the old one");
    open_window(&base);
    cJSON *unfinished = cJSON_CreateObject();
    CHECK(runtime_switch_to_draft(&run, unfinished) == RUNTIME_STAYED);
    cJSON_Delete(unfinished);
    const cJSON *row = value_at(run.report, "unavailable")->child;
    check_text(text_at(row, "message"), "an open window of Claude Code still runs what this install replaces", "why");
    const char *fix = text_at(row, "fix");
    CHECK(fix != NULL && strstr(fix, "close every Claude Code window, wait a few seconds, then try again") == fix);
    char *after = text_in(base.cache, "hosts/spisor-host.json");
    check_text(after, record, "the record");
    expect_starter(&base, "1.0.0", "the starter beside the window");
    cJSON_Delete(swept(&base));
    CHECK(exists_in(base.cache, "bundles/spisor-host/0.9.0/host.json"));
    runtime_end_draft(&run);
    cJSON_Delete(swept(&base));
    CHECK(!exists_in(base.cache, "bundles/spisor-host/0.9.0/host.json"));
    cJSON_Delete(target);
    cJSON_Delete(run.catalog);
    cJSON_Delete(run.report);
    cJSON_Delete(environment);
    cJSON_Delete(places);
    spisor_memory_release(after);
    spisor_memory_release(record);
    finish_install_base(&base);
}

/** What every command starts through is only replaced by what the catalog named. */
static void stays_when_the_starter_it_stored_was_changed(void) {
    install_base base;
    start_with_set(&base, "starter-changed");
    list_set(&base, "1.1.0");
    cJSON *places = places_of(&base);
    cJSON *environment = environment_of(&base);
    int out_of_memory = 0;
    runtime_install_run run = started_run(&base, places, environment);
    cJSON *target = parsed("{\"id\": \"spisor-host\"}");
    check_text(runtime_install_drafted(&run, target, "host", &out_of_memory), "1.1.0", "stored beside the old one");
    char carried[256];
    snprintf(carried, sizeof carried, "bundles/spisor-host/1.1.0/%s/" STARTER, runtime_platform_key());
    write_in(base.cache, carried, "1.1");
    cJSON *unfinished = cJSON_CreateObject();
    CHECK(runtime_switch_to_draft(&run, unfinished) == RUNTIME_STAYED);
    const cJSON *row = value_at(run.report, "unavailable")->child;
    const char *message = text_at(row, "message");
    CHECK(message != NULL && strstr(message, STARTER " is gone or changed since it was stored") != NULL);
    check_text(text_at(row, "fix"), "install again", "the fix");
    expect_set(&base, "1.0.0", "the set before");
    runtime_end_draft(&run);
    cJSON_Delete(unfinished);
    cJSON_Delete(target);
    cJSON_Delete(run.catalog);
    cJSON_Delete(run.report);
    cJSON_Delete(environment);
    cJSON_Delete(places);
    finish_install_base(&base);
}

static void refuses_a_pin_the_catalog_does_not_list_naming_it(void) {
    install_base base;
    start_with_set(&base, "pin");
    list_set(&base, "1.1.0");
    set_portable(&base, "plugins.announcer.pin", cJSON_CreateString("0.9.0"));
    cJSON *report = install(&base, "a pin nothing holds");
    const cJSON *row = value_at(report, "unavailable")->child;
    check_text(text_at(row, "id"), "announcer", "the pinned plugin is named");
    CHECK(row == NULL || row->next == NULL || strcmp(text_at(row->next, "id"), "announcer") != 0);
    CHECK(text_at(row, "fix") != NULL && strstr(text_at(row, "fix"), "plugins.announcer.pin") != NULL);
    cJSON_Delete(report);
    expect_set(&base, "1.0.0", "a pin nothing holds");
    finish_install_base(&base);
}

/** Every version a spisor-host before 0.2.0 stored carries the marker of that time alone. */
static void takes_a_pin_that_an_older_spisor_host_installed(void) {
    install_base base;
    start_with_set(&base, "old-pin");
    char *stored = runtime_joined(base.cache, "bundles/announcer/1.0.0/.stored.json");
    char *marker = text_in(base.cache, "bundles/announcer/1.0.0/.stored.json");
    CHECK(remove(stored) == 0);
    write_in(base.cache, "bundles/announcer/1.0.0/.installed.json", marker);
    cJSON *set = recorded_set(base.cache);
    cJSON_DeleteItemFromObjectCaseSensitive(set, "items");
    write_recorded_set(base.cache, set);
    cJSON_DeleteItemFromObjectCaseSensitive(base.items, "announcer");
    list_set(&base, "1.1.0");
    set_portable(&base, "plugins.announcer.pin", cJSON_CreateString("1.0.0"));
    cJSON *report = install(&base, "a pin from before");
    expect_json(value_at(report, "unavailable"), "[]", "a pin from before");
    cJSON *after = recorded_set(base.cache);
    check_text(runtime_active_version(after, "announcer"), "1.0.0", "the pinned version");
    check_text(runtime_active_version(after, DOOR), "1.1.0", "the others move");
    expect_started(&base, "{\"announcer\":\"1.0.0\",\"door\":\"1.1.0\"}", "a pin from before");
    cJSON_Delete(after);
    cJSON_Delete(report);
    cJSON_Delete(set);
    spisor_memory_release(marker);
    spisor_memory_release(stored);
    finish_install_base(&base);
}

/** A set without items is what spisor-host 0.1.0 recorded; the old versions stay for the way back. */
static void takes_over_every_plugin_of_a_set_that_names_no_items(void) {
    install_base base;
    start_with_set(&base, "no-items");
    cJSON *set = recorded_set(base.cache);
    cJSON_DeleteItemFromObjectCaseSensitive(set, "items");
    write_recorded_set(base.cache, set);
    cJSON_Delete(set);
    list_set(&base, "1.1.0");
    cJSON_Delete(expect_report(install_with(&base, "{}", NULL), "over a set without items"));
    expect_set(&base, "1.1.0", "over a set without items");
    cJSON_Delete(swept(&base));
    CHECK(exists_in(base.cache, "bundles/door/1.0.0/plugin.json") &&
          exists_in(base.cache, "bundles/spisor-host/1.0.0/host.json"));
    finish_install_base(&base);
}

int main(void) {
#if defined(_WIN32)
    user_path_guard guard;
    guard_user_path(&guard);
#endif
    leaves_the_set_as_it_is_when_one_item_of_the_new_one_cannot_be_stored();
    moves_everything_at_once_and_back_again_with_the_source();
    whatever_starts_next_finishes_an_install_stopped_after_its_switch();
    keeps_what_was_refused_after_the_switch_until_it_succeeds();
    keeps_what_another_install_added_while_it_stored();
    stays_when_a_window_opened_while_it_stored();
    stays_when_the_starter_it_stored_was_changed();
    refuses_beside_an_open_window_without_a_record_it_can_read();
    takes_a_record_of_another_shape_for_unreadable();
    leaves_a_record_of_a_newer_format_as_it_is();
    refuses_a_pin_the_catalog_does_not_list_naming_it();
    takes_a_pin_that_an_older_spisor_host_installed();
    takes_over_every_plugin_of_a_set_that_names_no_items();
#if defined(_WIN32)
    expect_user_path_unchanged(&guard);
#endif
    return check_summary("install_switch_test");
}
