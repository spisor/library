#include "install_fixture.h"

#include "change_reversal_hooks.h"
#include "changes.h"
#include "runtime/config.h"
#include "directory_tree.h"
#include "hosts.h"
#include "install_plugins.h"
#include "links.h"
#include "own_settings.h"
#include "pause.h"
#include "registry.h"
#include "spisor/allocation.h"
#include "spisor/lock.h"
#include "thread.h"
#include "tree_snapshot.h"

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

#define LOADER "amber-loader"
#define HOME "homes/amber"
#define SETTINGS HOME "/config/settings.json"
#define LOCK HOME "/config/.settings.lock"

/** An ecosystem that lists a loader which cannot run without the plugin wanted; its application has no home yet. */
static void prepare_world(install_base *base, const char *label) {
    start_install_base(base, "own-settings", label);
    list_foundation(base);
    list_plugin(base, "wanted", "1.0.0", "fixture-one");
    list_plugin(base, "extra", "1.0.0", "fixture-one");
    list_loader_requiring(base, LOADER, "1.0.0", application_json("amber", "amber-binary", "{}"), "[]", 0, "[]",
                          "[\"wanted\"]");
    write_catalog(base);
#if defined(_WIN32)
    write_in(base->path, "amber-binary.cmd", "@echo off\r\n");
#else
    char *binary = runtime_joined(base->path, "amber-binary");
    write_file(binary, "#!/bin/sh\n");
    CHECK(chmod(binary, 0755) == 0);
    spisor_memory_release(binary);
#endif
}

static void make_folder(const install_base *base, const char *rest) {
    char *folder = runtime_joined(base->user, rest);
    CHECK(spisor_make_directories(folder) == SPISOR_OK);
    spisor_memory_release(folder);
}

static void install_loader(const install_base *base) {
    cJSON *report = expect_report(install_with(base, "{\"defaults\": []}", NULL), "the ecosystem");
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(report, "loaders")) == 1);
    cJSON_Delete(report);
}

static void expect_enabled(const install_base *base, const char *plugin) {
    char slashed[128];
    snprintf(slashed, sizeof slashed, "plugins/%s/enabled", plugin);
    cJSON *settings = json_in(base->user, SETTINGS);
    CHECK(cJSON_IsTrue(value_at(settings, slashed)));
    cJSON_Delete(settings);
}

static void install_extra(const install_base *base) {
    cJSON *places = places_of(base);
    cJSON *environment = environment_of(base);
    cJSON *plugins = parsed("[\"extra\"]");
    cJSON *refusal = NULL;
    runtime_install_plugins_request request = {places, environment, LOADER, plugins, NULL, NULL};
    cJSON *report = runtime_install_plugins(&request, &refusal);
    expect_json(cJSON_GetObjectItemCaseSensitive(report, "enabled"), "[\"extra\"]", "what the install enabled");
    cJSON_Delete(refusal);
    cJSON_Delete(report);
    cJSON_Delete(plugins);
    cJSON_Delete(environment);
    cJSON_Delete(places);
}

static cJSON *removal_refusal(const install_base *base) {
    cJSON *refusal = NULL;
    cJSON *removed = runtime_hosts_remove(base->state, base->cache, LOADER, NULL, NULL, &refusal);
    CHECK(removed == NULL && refusal != NULL);
    cJSON_Delete(removed);
    return refusal;
}

/** Removes the loader; what it left because the user changed it, as {sequence, kind, detail}. */
static cJSON *remove_loader(const install_base *base) {
    cJSON *refusal = NULL;
    cJSON *removed = runtime_hosts_remove(base->state, base->cache, LOADER, NULL, NULL, &refusal);
    CHECK(removed != NULL && refusal == NULL);
    cJSON *drifted = cJSON_DetachItemFromObjectCaseSensitive(removed, "drifted");
    cJSON_Delete(refusal);
    cJSON_Delete(removed);
    return drifted;
}

static void expect_removed_leaving_nothing_named(const install_base *base) {
    cJSON *drifted = remove_loader(base);
    expect_json(drifted, "[]", "what the removal names");
    cJSON_Delete(drifted);
}

/** The user's file keeps the folder it is in, which is named, and nothing else is. */
static void expect_removed_naming_the_folder(const install_base *base) {
    cJSON *drifted = remove_loader(base);
    CHECK(cJSON_GetArraySize(drifted) == 1);
    CHECK(check_text(runtime_json_text(cJSON_GetArrayItem(drifted, 0), "kind"), "directory", "what is named"));
    cJSON_Delete(drifted);
}

static void set_by_user(const install_base *base, const char *key, const char *value_json) {
    char *home = runtime_joined(base->user, HOME);
    cJSON *value = parsed(value_json);
    cJSON *refusal = NULL;
    CHECK(runtime_set_ecosystem_setting(home, base->portable, key, value, RUNTIME_SETTINGS_LAYER_APPLICATION,
                                        &refusal));
    cJSON_Delete(refusal);
    cJSON_Delete(value);
    spisor_memory_release(home);
}

static void expect_as_before(const install_base *base, char *before) {
    char *after = tree_snapshot(base->user, NULL);
    CHECK(check_text(after, before, "what the user has after the removal"));
    spisor_memory_release(after);
    spisor_memory_release(before);
}

static void what_the_installs_wrote_goes_with_the_loader(void) {
    install_base base;
    prepare_world(&base, "goes");
    make_folder(&base, HOME);
    char *before = tree_snapshot(base.user, NULL);
    install_loader(&base);
    expect_enabled(&base, "wanted");
    install_extra(&base);
    expect_enabled(&base, "extra");
    install_loader(&base);
    CHECK(exists_in(base.user, LOCK));
    expect_removed_leaving_nothing_named(&base);
    expect_as_before(&base, before);
    finish_install_base(&base);
}

static void a_home_made_for_the_settings_goes_too(void) {
    install_base base;
    prepare_world(&base, "no-home");
    char *before = tree_snapshot(base.user, NULL);
    install_loader(&base);
    expect_enabled(&base, "wanted");
    expect_removed_leaving_nothing_named(&base);
    expect_as_before(&base, before);
    finish_install_base(&base);
}

static void nothing_of_the_users_is_removed(void) {
    install_base base;
    prepare_world(&base, "users");
    make_folder(&base, HOME "/keys");
    write_in(base.user, HOME "/accounts.json", "{\"accounts\": [\"mine\"]}\n");
    write_in(base.user, HOME "/keys/private.key", "a key");
    make_folder(&base, HOME "/config");
    write_in(base.user, HOME "/config/accounts.json", "{\"accounts\": [\"mine too\"]}\n");
    write_in(base.user, SETTINGS, "{ \"theme\":\"dark\",\n     \"plugins\": {\"mine\": {\"enabled\": true}} }\n");
    char *before = tree_snapshot(base.user, NULL);
    install_loader(&base);
    expect_enabled(&base, "wanted");
    expect_removed_leaving_nothing_named(&base);
    expect_as_before(&base, before);
    finish_install_base(&base);
}

static void what_the_user_put_there_after_the_install_stays(void) {
    install_base base;
    prepare_world(&base, "added");
    make_folder(&base, HOME);
    install_loader(&base);
    write_in(base.user, HOME "/config/accounts.json", "{\"accounts\": [\"mine\"]}\n");
    write_in(base.user, HOME "/config/private.key", "a key");
    set_by_user(&base, "theme", "\"dark\"");
    cJSON_Delete(remove_loader(&base));
    cJSON *settings = json_in(base.user, SETTINGS);
    expect_json(settings, "{\"theme\": \"dark\"}", "the user's own settings");
    cJSON_Delete(settings);
    CHECK(exists_in(base.user, HOME "/config/accounts.json") && exists_in(base.user, HOME "/config/private.key"));
    CHECK(!exists_in(base.user, LOCK));
    finish_install_base(&base);
}

static void a_setting_the_user_changed_stays_and_is_named(void) {
    install_base base;
    prepare_world(&base, "changed");
    make_folder(&base, HOME);
    install_loader(&base);
    set_by_user(&base, "plugins.wanted.enabled", "false");
    cJSON *drifted = remove_loader(&base);
    char *named = cJSON_PrintUnformatted(drifted);
    CHECK(named != NULL && strstr(named, "the key plugins.wanted.enabled in ") != NULL);
    cJSON *settings = json_in(base.user, SETTINGS);
    expect_json(settings, "{\"plugins\": {\"wanted\": {\"enabled\": false}}}", "the setting the user changed");
    cJSON_Delete(settings);
    cJSON_free(named);
    cJSON_Delete(drifted);
    finish_install_base(&base);
}

static void a_value_the_user_put_in_the_place_of_ours_stays(const char *label, const char *theirs) {
    install_base base;
    prepare_world(&base, label);
    make_folder(&base, HOME);
    install_loader(&base);
    write_in(base.user, SETTINGS, theirs);
    expect_removed_naming_the_folder(&base);
    cJSON *settings = json_in(base.user, SETTINGS);
    expect_json(settings, theirs, "the settings the user wrote");
    cJSON_Delete(settings);
    CHECK(!exists_in(base.user, LOCK));
    finish_install_base(&base);
}

/** The user keeps the settings in a folder of their own and links to them, as a manager of dotfiles does. */
static void a_link_to_the_settings_stays_and_ours_goes_from_behind_it(void) {
    install_base base;
    prepare_world(&base, "linked");
    make_folder(&base, HOME);
    make_folder(&base, "dotfiles");
    install_loader(&base);
    char *settings = runtime_joined(base.user, SETTINGS);
    char *kept = runtime_joined(base.user, "dotfiles/settings.json");
    CHECK(rename(settings, kept) == 0);
    if (create_link_or_skip(settings, kept)) {
        expect_removed_naming_the_folder(&base);
        CHECK(is_link(settings));
        cJSON *left = json_in(base.user, "dotfiles/settings.json");
        expect_json(left, "{}", "what the link leads to");
        cJSON_Delete(left);
        CHECK(remove(settings) == 0);
    }
    spisor_memory_release(kept);
    spisor_memory_release(settings);
    finish_install_base(&base);
}

/** One may hold the lock of the file the link leads to, and the next writer would lock another once the link is gone. */
static void a_link_in_the_place_of_the_lock_file_stays_and_is_named(void) {
    install_base base;
    prepare_world(&base, "linked-lock");
    make_folder(&base, "dotfiles");
    install_loader(&base);
    char *lock = runtime_joined(base.user, LOCK);
    char *kept = runtime_joined(base.user, "dotfiles/settings.lock");
    CHECK(rename(lock, kept) == 0);
    if (create_link_or_skip(lock, kept)) {
        cJSON *drifted = remove_loader(&base);
        const cJSON *named = cJSON_GetArrayItem(drifted, 0);
        CHECK(check_text(runtime_json_text(named, "kind"), "file", "what is named first"));
        const char *detail = runtime_json_text(named, "detail");
        CHECK(detail != NULL && strstr(detail, ".settings.lock") != NULL && strstr(detail, "link") != NULL);
        CHECK(is_link(lock) && exists_in(base.user, "dotfiles/settings.lock"));
        cJSON_Delete(drifted);
        CHECK(remove(lock) == 0);
    }
    spisor_memory_release(kept);
    spisor_memory_release(lock);
    finish_install_base(&base);
}

static void what_the_user_enabled_before_the_install_stays(void) {
    install_base base;
    prepare_world(&base, "enabled-before");
    make_folder(&base, HOME);
    set_by_user(&base, "plugins.wanted.enabled", "true");
    char *before = tree_snapshot(base.user, NULL);
    install_loader(&base);
    expect_removed_leaving_nothing_named(&base);
    expect_as_before(&base, before);
    finish_install_base(&base);
}

static void a_plugin_whose_setting_the_user_took_out_is_enabled_again_by_the_next_install(void) {
    install_base base;
    prepare_world(&base, "taken-out");
    make_folder(&base, HOME);
    char *before = tree_snapshot(base.user, NULL);
    install_loader(&base);
    write_in(base.user, SETTINGS, "{}\n");
    install_loader(&base);
    expect_enabled(&base, "wanted");
    expect_removed_leaving_nothing_named(&base);
    expect_as_before(&base, before);
    finish_install_base(&base);
}

static void a_plugin_the_user_turned_off_and_then_installed_is_off_again_after_the_removal(void) {
    install_base base;
    prepare_world(&base, "turned-off");
    make_folder(&base, HOME);
    set_by_user(&base, "plugins.extra.enabled", "false");
    char *before = tree_snapshot(base.user, NULL);
    install_loader(&base);
    install_extra(&base);
    expect_enabled(&base, "extra");
    cJSON *registration = json_in(base.state, "hosts/" LOADER ".json");
    char *text = cJSON_PrintUnformatted(registration);
    CHECK(text != NULL && strstr(text, "\"untold\"") == NULL);
    expect_removed_leaving_nothing_named(&base);
    expect_as_before(&base, before);
    cJSON_free(text);
    cJSON_Delete(registration);
    finish_install_base(&base);
}

static void a_plugin_the_user_turned_off_after_an_install_is_enabled_by_the_next_one(void) {
    install_base base;
    prepare_world(&base, "off-again");
    make_folder(&base, HOME);
    install_loader(&base);
    install_extra(&base);
    set_by_user(&base, "plugins.extra.enabled", "false");
    install_extra(&base);
    expect_enabled(&base, "extra");
    cJSON_Delete(remove_loader(&base));
    cJSON *settings = json_in(base.user, SETTINGS);
    expect_json(settings, "{\"plugins\": {\"extra\": {\"enabled\": false}}}", "what the user had set");
    cJSON_Delete(settings);
    finish_install_base(&base);
}

/** Drops the records of the settings, as a removal that stopped after them leaves the registration. */
static void let_the_settings_go(const install_base *base) {
    char *settings = runtime_joined(base->user, SETTINGS);
    CHECK(remove(settings) == 0);
    spisor_memory_release(settings);
    cJSON *registration = json_in(base->state, "hosts/" LOADER ".json");
    cJSON *change = cJSON_GetObjectItemCaseSensitive(registration, "changes")->child;
    while (change != NULL) {
        cJSON *next = change->next;
        if (strcmp(runtime_json_text(change, "kind"), "json-key") == 0) {
            cJSON_Delete(cJSON_DetachItemViaPointer(cJSON_GetObjectItemCaseSensitive(registration, "changes"), change));
        }
        change = next;
    }
    char *text = cJSON_PrintUnformatted(registration);
    write_in(base->state, "hosts/" LOADER ".json", text);
    cJSON_free(text);
    cJSON_Delete(registration);
}

/** A writer of the settings that read them, holds their lock and has yet to write. */
typedef struct settings_writer {
    const install_base *base;
    spisor_lock *lock;
} settings_writer;

static void write_after_a_while(void *argument) {
    settings_writer *writer = argument;
    runtime_pause_milliseconds(500);
    write_in(writer->base->user, SETTINGS, "{\"theme\": \"dark\", \"plugins\": {\"wanted\": {\"enabled\": true}}}\n");
    spisor_unlock(writer->lock);
}

static void a_removal_waits_for_a_writer_of_the_settings(void) {
    install_base base;
    prepare_world(&base, "waits");
    make_folder(&base, HOME);
    install_loader(&base);
    settings_writer writer = {&base, NULL};
    runtime_thread thread;
    char *lock = runtime_joined(base.user, LOCK);
    CHECK(spisor_lock_file(lock, &writer.lock) == SPISOR_OK);
    CHECK(runtime_thread_start(&thread, write_after_a_while, &writer));
    cJSON_Delete(remove_loader(&base));
    runtime_thread_join(&thread);
    cJSON *settings = json_in(base.user, SETTINGS);
    expect_json(settings, "{\"theme\": \"dark\"}", "what the writer wrote, without ours");
    cJSON_Delete(settings);
    spisor_memory_release(lock);
    finish_install_base(&base);
}

static void release_late(void *argument) {
    settings_writer *writer = argument;
    runtime_pause_milliseconds(20000);
    spisor_unlock(writer->lock);
}

static void hold_a_while(void *argument) {
    settings_writer *writer = argument;
    runtime_pause_milliseconds(500);
    char *lock = runtime_joined(writer->base->user, LOCK);
    CHECK(runtime_probe_entry(lock) == RUNTIME_ENTRY_OTHER);
    spisor_memory_release(lock);
    spisor_unlock(writer->lock);
}

/** The user took the setting out, so the lock file is all the removal finds of the installs there. */
static void the_lock_file_is_not_deleted_while_another_holds_it(void) {
    install_base base;
    prepare_world(&base, "held");
    char *before = tree_snapshot(base.user, NULL);
    install_loader(&base);
    let_the_settings_go(&base);
    settings_writer writer = {&base, NULL};
    runtime_thread thread;
    char *lock = runtime_joined(base.user, LOCK);
    CHECK(spisor_lock_file(lock, &writer.lock) == SPISOR_OK);
    CHECK(runtime_thread_start(&thread, hold_a_while, &writer));
    cJSON_Delete(remove_loader(&base));
    runtime_thread_join(&thread);
    expect_as_before(&base, before);
    spisor_memory_release(lock);
    finish_install_base(&base);
}

static void a_removal_is_refused_when_the_settings_stay_locked(void) {
    install_base base;
    prepare_world(&base, "locked");
    make_folder(&base, HOME);
    char *before = tree_snapshot(base.user, NULL);
    install_loader(&base);
    settings_writer writer = {&base, NULL};
    runtime_thread thread;
    char *lock = runtime_joined(base.user, LOCK);
    CHECK(spisor_lock_file(lock, &writer.lock) == SPISOR_OK);
    CHECK(runtime_thread_start(&thread, release_late, &writer));
    cJSON *refusal = removal_refusal(&base);
    const char *message = runtime_json_text(refusal, "message");
    CHECK(message != NULL && strstr(message, "the settings folder is locked by") != NULL);
    CHECK(check_text(runtime_json_text(refusal, "fix"),
                     "wait until it is done or close it, then try again", "what to do"));
    cJSON_Delete(refusal);
    runtime_thread_join(&thread);
    expect_removed_leaving_nothing_named(&base);
    expect_as_before(&base, before);
    spisor_memory_release(lock);
    finish_install_base(&base);
}

static void an_install_that_crashed_before_enabling_leaves_nothing(int is_repeated) {
    install_base base;
    prepare_world(&base, is_repeated ? "crashed-repeated" : "crashed");
    char *before = tree_snapshot(base.user, NULL);
    install_loader(&base);
    let_the_settings_go(&base);
    if (is_repeated) {
        install_loader(&base);
        expect_enabled(&base, "wanted");
    }
    expect_removed_leaving_nothing_named(&base);
    expect_as_before(&base, before);
    finish_install_base(&base);
}

/** Registers the loader with the home of the settings and nothing else, so what is recorded is of the enabling alone. */
static void register_loader(const install_base *base) {
    char *home = runtime_joined(base->user, HOME);
    cJSON *registration = parsed("{\"id\": \"" LOADER "\", \"kind\": \"host\", \"version\": \"1.0.0\"}");
    CHECK(spisor_make_directories(base->state) == SPISOR_OK);
    CHECK(cJSON_AddStringToObject(registration, "home", home) != NULL);
    CHECK(runtime_registry_store(base->state, registration) == RUNTIME_REGISTRY_OK);
    cJSON_Delete(registration);
    spisor_memory_release(home);
}

static int enable_in_settings(const install_base *base, const char *ids_json, cJSON **refusal) {
    char *home = runtime_joined(base->user, HOME);
    cJSON *ids = parsed(ids_json);
    const runtime_own_settings settings = {base->state, LOADER, home};
    int is_enabled = runtime_enable_in_own_settings(&settings, ids, NULL, refusal);
    cJSON_Delete(ids);
    spisor_memory_release(home);
    return is_enabled;
}

static void take_back_what_is_recorded(const install_base *base) {
    cJSON *refusal = NULL;
    cJSON *answer = runtime_changes_reverse(base->state, LOADER, &refusal);
    CHECK(answer != NULL && refusal == NULL);
    cJSON_Delete(refusal);
    cJSON_Delete(answer);
}

#if defined(_WIN32)
#define TRIES_TO_BE_IN_TIME 20

/** An application that opens its settings the moment ours show in them, as the C library does: nobody can replace them. */
typedef struct settings_reader {
    char *path;
    FILE *opened;
    volatile long is_over;
} settings_reader;

static int holds_ours(const char *path) {
    size_t length = 0;
    spisor_read_outcome outcome;
    uint8_t *bytes = spisor_read_file_reporting(path, &length, &outcome);
    int is_there = bytes != NULL && strstr((const char *)bytes, "first") != NULL;
    spisor_memory_release(bytes);
    return is_there;
}

static void open_once_ours_show(void *argument) {
    settings_reader *reader = argument;
    while (reader->opened == NULL && !reader->is_over) {
        reader->opened = holds_ours(reader->path) ? fopen(reader->path, "rb") : NULL;
    }
}

/** Has the second plugin refused while the settings are open; whether ours stayed in them, as they were in time. */
static int is_refused_leaving_ours(const install_base *base) {
    settings_reader reader = {runtime_joined(base->user, SETTINGS), NULL, 0};
    runtime_thread thread;
    cJSON *refusal = NULL;
    CHECK(runtime_thread_start(&thread, open_once_ours_show, &reader));
    CHECK(!enable_in_settings(base, "[\"first\", \"second\"]", &refusal) && refusal != NULL);
    reader.is_over = 1;
    runtime_thread_join(&thread);
    int is_left = holds_ours(reader.path);
    if (reader.opened != NULL) {
        fclose(reader.opened);
    }
    cJSON_Delete(refusal);
    spisor_memory_release(reader.path);
    return is_left;
}

static void what_a_refused_enabling_could_not_undo_goes_with_the_loader(void) {
    int is_left = 0;
    for (int tries = 0; !is_left && tries < TRIES_TO_BE_IN_TIME; tries++) {
        install_base base;
        prepare_world(&base, "refused-open");
        make_folder(&base, HOME "/config");
        write_in(base.user, SETTINGS, "{\"theme\": \"dark\", \"plugins\": {\"second\": 5}}\n");
        char *before = tree_snapshot(base.user, NULL);
        register_loader(&base);
        is_left = is_refused_leaving_ours(&base);
        take_back_what_is_recorded(&base);
        expect_as_before(&base, before);
        finish_install_base(&base);
    }
    CHECK(is_left);
}
#endif

/** What a process that is gone leaves beside a file it was about to replace. */
#define ABANDONED SETTINGS ".7ffffffe00000001.tmp"

static void a_write_of_the_settings_a_crash_stopped_goes_with_the_loader(void) {
    install_base base;
    prepare_world(&base, "stopped-write");
    char *before = tree_snapshot(base.user, NULL);
    install_loader(&base);
    write_in(base.user, ABANDONED, "{\"plugins\": {\"wan");
    expect_removed_leaving_nothing_named(&base);
    expect_as_before(&base, before);
    finish_install_base(&base);
}

/** A write through a link replaces the file it leads to, so what a crash leaves lies there and not beside the link. */
static void a_stopped_write_goes_from_beside_the_file_a_link_leads_to(void) {
    install_base base;
    prepare_world(&base, "linked-stopped-write");
    make_folder(&base, HOME);
    make_folder(&base, "dotfiles");
    install_loader(&base);
    char *settings = runtime_joined(base.user, SETTINGS);
    char *kept = runtime_joined(base.user, "dotfiles/settings.json");
    CHECK(rename(settings, kept) == 0);
    if (create_link_or_skip(settings, kept)) {
        write_in(base.user, "dotfiles/settings.json.7ffffffe00000001.tmp", "{\"plugins\": {\"wan");
        expect_removed_naming_the_folder(&base);
        CHECK(!exists_in(base.user, "dotfiles/settings.json.7ffffffe00000001.tmp"));
        CHECK(exists_in(base.user, "dotfiles/settings.json"));
        CHECK(remove(settings) == 0);
    }
    spisor_memory_release(kept);
    spisor_memory_release(settings);
    finish_install_base(&base);
}

/** The crash came before the settings held ours, so the disk says that nothing was written. */
static void a_first_write_a_crash_stopped_goes_with_what_was_recorded_for_it(void) {
    install_base base;
    prepare_world(&base, "stopped-first-write");
    make_folder(&base, HOME "/config");
    write_in(base.user, SETTINGS, "{\"theme\": \"dark\"}\n");
    char *before = tree_snapshot(base.user, NULL);
    cJSON *refusal = NULL;
    register_loader(&base);
    CHECK(enable_in_settings(&base, "[\"first\"]", &refusal) && refusal == NULL);
    cJSON *registration = json_in(base.state, "hosts/" LOADER ".json");
    cJSON *change;
    cJSON_ArrayForEach(change, cJSON_GetObjectItemCaseSensitive(registration, "changes")) {
        if (strcmp(runtime_json_text(change, "kind"), "json-key") == 0) {
            CHECK(cJSON_SetValuestring(cJSON_GetObjectItemCaseSensitive(change, "state"), "pending") != NULL);
        }
    }
    CHECK(runtime_registry_store(base.state, registration) == RUNTIME_REGISTRY_OK);
    write_in(base.user, SETTINGS, "{\"theme\": \"dark\"}\n");
    write_in(base.user, ABANDONED, "{\"theme\": \"da");
    take_back_what_is_recorded(&base);
    expect_as_before(&base, before);
    cJSON_Delete(registration);
    finish_install_base(&base);
}

/** Two locks one after the other: the registry for longer than a wait for the settings lasts, and then the settings. */
typedef struct both_locks {
    spisor_lock *registry;
    spisor_lock *settings;
} both_locks;

static void release_one_after_the_other(void *argument) {
    both_locks *locks = argument;
    runtime_pause_milliseconds(RUNTIME_LOCK_LIMIT_MILLISECONDS + 500);
    spisor_unlock(locks->registry);
    runtime_pause_milliseconds(1000);
    spisor_unlock(locks->settings);
}

static void the_settings_are_waited_for_from_when_the_registry_is_held(void) {
    install_base base;
    prepare_world(&base, "waits-anew");
    make_folder(&base, HOME "/config");
    register_loader(&base);
    char *lock = runtime_joined(base.user, LOCK);
    both_locks locks = {NULL, NULL};
    runtime_thread thread;
    cJSON *refusal = NULL;
    CHECK(runtime_hosts_lock(base.state, &locks.registry) == SPISOR_OK);
    CHECK(spisor_lock_file(lock, &locks.settings) == SPISOR_OK);
    CHECK(runtime_thread_start(&thread, release_one_after_the_other, &locks));
    CHECK(enable_in_settings(&base, "[\"first\"]", &refusal) && refusal == NULL);
    runtime_thread_join(&thread);
    cJSON_Delete(refusal);
    spisor_memory_release(lock);
    finish_install_base(&base);
}

/** Stops the taking back after count changes; 1 when that was before the last one. */
static int stop_after(const install_base *base, long count) {
    cJSON *refusal = NULL;
    runtime_changes_allow_reversals(count);
    cJSON *answer = runtime_changes_reverse(base->state, LOADER, &refusal);
    runtime_changes_allow_reversals(-1);
    CHECK(answer != NULL && refusal == NULL);
    cJSON_Delete(answer);
    return exists_in(base->user, "homes");
}

static void a_removal_stopped_anywhere_is_finished_by_the_next(void) {
    int is_stopped = 1;
    for (long count = 1; is_stopped; count++) {
        install_base base;
        prepare_world(&base, "stopped");
        char *before = tree_snapshot(base.user, NULL);
        install_loader(&base);
        is_stopped = stop_after(&base, count);
        CHECK(count > 1 || is_stopped);
        expect_removed_leaving_nothing_named(&base);
        expect_as_before(&base, before);
        finish_install_base(&base);
    }
}

int main(void) {
    user_path_guard guard;
    guard_user_path(&guard);
    what_the_installs_wrote_goes_with_the_loader();
    a_home_made_for_the_settings_goes_too();
    nothing_of_the_users_is_removed();
    what_the_user_put_there_after_the_install_stays();
    a_setting_the_user_changed_stays_and_is_named();
    a_value_the_user_put_in_the_place_of_ours_stays("parent-false", "{\"plugins\": {\"wanted\": false}}");
    a_value_the_user_put_in_the_place_of_ours_stays("parent-null", "{\"plugins\": null}");
    a_link_to_the_settings_stays_and_ours_goes_from_behind_it();
    a_link_in_the_place_of_the_lock_file_stays_and_is_named();
    what_the_user_enabled_before_the_install_stays();
    a_plugin_whose_setting_the_user_took_out_is_enabled_again_by_the_next_install();
    a_plugin_the_user_turned_off_and_then_installed_is_off_again_after_the_removal();
    a_plugin_the_user_turned_off_after_an_install_is_enabled_by_the_next_one();
    a_removal_waits_for_a_writer_of_the_settings();
    the_lock_file_is_not_deleted_while_another_holds_it();
    a_removal_is_refused_when_the_settings_stay_locked();
    an_install_that_crashed_before_enabling_leaves_nothing(0);
    an_install_that_crashed_before_enabling_leaves_nothing(1);
    a_removal_stopped_anywhere_is_finished_by_the_next();
#if defined(_WIN32)
    what_a_refused_enabling_could_not_undo_goes_with_the_loader();
#endif
    a_write_of_the_settings_a_crash_stopped_goes_with_the_loader();
    a_stopped_write_goes_from_beside_the_file_a_link_leads_to();
    a_first_write_a_crash_stopped_goes_with_what_was_recorded_for_it();
    the_settings_are_waited_for_from_when_the_registry_is_held();
    expect_user_path_unchanged(&guard);
    return summary_with_links("own_settings_test");
}
