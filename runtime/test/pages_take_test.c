#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "own_settings_hooks.h"
#include "directory_tree.h"
#include "fetch_file.h"
#include "file_times.h"
#include "followed_entry.h"
#include "hosts_lock.h"
#include "install_holds.h"
#include "library_form.h"
#include "pages_world.h"
#include "spisor/lock.h"
#include "thread.h"

/**
 * @file
 * How a plugin that is off or only on offer comes to be on: what the user is asked, that what they agreed to is what runs, and
 * that what still loads can be stopped.
 */

#define OFFERED "fresh"
#define OFFERED_TOO "later"
#define OFFERED_ACCESS "[{\"kind\":\"network\",\"mode\":\"connect\",\"target\":\"https://fresh.test\",\"why\":\"to ask it\"}]"

#define WIDER_ACCESS "[{\"kind\":\"network\",\"mode\":\"connect\",\"target\":\"any\",\"why\":\"to ask all\"}]"
#define OTHER_HASH "44136fa355b3678a1146ad16f7e8649e94fb4fc21fe77e8310c060f61caaff8a"
/** The argument that has this very test do nothing but stand there, as another program. */
#define STANDS_STILL "stands-still"
#define STALLED_MILLISECONDS 60000u
#define STOPPED_WITHIN_MILLISECONDS 2000.0
/** Longer than the five seconds waited once and shorter than twice as long. */
#define CLOSED_WITHIN_MILLISECONDS 8000.0
/** The five seconds a page waits for its locks, and what the rest of the work takes on a busy machine. */
#define GIVEN_UP_WITHIN_MILLISECONDS 15000.0

/** After this long, more than the five seconds, a run that waits for a lock has given up. */
#define LOCK_GIVEN_UP_MILLISECONDS 7000u

static const char *itself;

/** Lists the plugin id, not installed, at version and wanting access, served from the scratch folder, for an install to extend. */
static void offer(const char *id, const char *version, const char *access) {
    char manifest[1024];
    CHECK((size_t)snprintf(manifest, sizeof manifest, "{\"id\":\"%s\",\"version\":\"%s\",\"language\":\"" LANGUAGE
             "\",\"capabilities\":{\"provides\":[],\"consumes\":[]},\"access\":%s}", id, version, access) < sizeof manifest);
    cJSON *item = catalog_item(id, "plugin", version);
    cJSON *listed = cJSON_AddObjectToObject(cJSON_GetObjectItemCaseSensitive(item, "versions"), version);
    cJSON_ReplaceItemInObjectCaseSensitive(item, "language", cJSON_CreateString(LANGUAGE));
    cJSON_AddItemToObject(cJSON_AddObjectToObject(listed, "files"), "plugin.json",
                          served_reference(id, version, "plugin.json", manifest, manifest));
    cJSON *host = (cJSON *)value_at(catalog_items, LANGUAGE "-host/versions/" LAYER_VERSION);
    cJSON_DeleteItemFromObjectCaseSensitive(host, RUNTIME_LIBRARY_FORM_MEMBER);
    cJSON_AddNumberToObject(host, RUNTIME_LIBRARY_FORM_MEMBER, RUNTIME_LIBRARY_FORM);
    write_in(scratch, "library.json", "{\"" RUNTIME_LIBRARY_FORM_MEMBER "\":1}");
    write_catalog();
    activate(LANGUAGE "-host", LAYER_VERSION);
}

static void offer_a_plugin(const char *version, const char *access) {
    offer(OFFERED, version, access);
}

static int is_there_a_folder(const char *base, const char *rest) {
    int out_of_memory = 0;
    char *path = runtime_joined(base, rest);
    int is_there = spisor_is_followed_directory(path, &out_of_memory);
    spisor_memory_release(path);
    return is_there;
}

static void asks_what_a_plugin_on_offer_may_access_before_it_is_installed(void) {
    static pages_world world;
    page_book *book = &world.book;
    start_pages_world("take-install");
    offer_a_plugin("1.2.0", OFFERED_ACCESS);
    open_pages_of(&world, LOADER);
    book_open(book, PREFIX "plugin/" OFFERED);
    book_expect(book, "text It is not installed.\nrow Install and switch on\n");
    book_choose(book, "install");
    book_wait(book);
    book_expect(book, "text Install fresh 1.2.0 and switch it on?\ntext It wants to access:\n");
    book_expect(book, "told network, connect | https://fresh.test | to ask it\n");
    book_expect(book, "row No, leave it\nrow Yes, install it\n");
    book_choose(book, "no");
    book_expect(book, "row Install and switch on\n");
    CHECK(!is_enabled(OFFERED));
    CHECK(!is_there_a_folder(cache, "bundles/" OFFERED));
    book_choose(book, "install");
    book_wait(book);
    book_escape(book);
    CHECK(!is_there_a_folder(cache, "bundles/" OFFERED));
    CHECK(!is_enabled(OFFERED));
    book_choose(book, "install");
    book_wait(book);
    CHECK(!is_enabled(OFFERED));
    book_choose(book, "yes");
    book_wait(book);
    book_expect(book, "status It is installed and on.\n");
    book_expect(book, "row Switch off\n");
    CHECK(is_enabled(OFFERED));
    close_world(&world);
}

/** Has the user asked about the plugin on offer at 1.2.0. */
static void ask_about_the_offered(pages_world *world, const char *label) {
    start_pages_world(label);
    offer_a_plugin("1.2.0", OFFERED_ACCESS);
    open_pages_of(world, LOADER);
    book_open(&world->book, PLUGINS_PAGE);
    book_choose(&world->book, "plugin/" OFFERED);
    book_choose(&world->book, "install");
    book_wait(&world->book);
    book_expect(&world->book, "text Install fresh 1.2.0 and switch it on?\n");
}

static void installs_the_version_that_was_shown_and_not_a_newer_one(void) {
    static pages_world world;
    page_book *book = &world.book;
    ask_about_the_offered(&world, "take-shown");
    offer_a_plugin("1.3.0", WIDER_ACCESS);
    book_choose(book, "yes");
    book_wait(book);
    book_expect(book, "status It is installed and on.\n");
    book_expect(book, "title fresh | 1.2.0\n");
    CHECK(is_enabled(OFFERED));
    CHECK(!exists_in(cache, "bundles/" OFFERED "/1.3.0/plugin.json"));
    close_world(&world);
}

static int is_switching_over(const void *unused) {
    (void)unused;
    cJSON *set = recorded_set(cache);
    int is_in_use = runtime_active_version(set, OFFERED) != NULL;
    cJSON_Delete(set);
    return is_in_use;
}

/** Has the user say yes, expecting that they are asked anew since says, and that nothing is on or in use. */
static void expect_asked_again(pages_world *world, const char *says) {
    page_book *book = &world->book;
    book_choose(book, "yes");
    book_wait(book);
    book_expect(book, says);
    book_expect(book, "choose it again");
    CHECK(!is_enabled(OFFERED));
    CHECK(!is_switching_over(NULL));
}

/** Lists 1.3.0, which wants more, and has it lie whole in the cache, as another host's update leaves it. */
static void have_a_wider_version_installed(void) {
    offer_a_plugin("1.3.0", WIDER_ACCESS);
    char *manifest = text_in(catalog_folder, OFFERED "/1.3.0/plugin.json");
    mark_installed("bundles", OFFERED, "1.3.0");
    write_in(cache, "bundles/" OFFERED "/1.3.0/plugin.json", manifest);
    spisor_memory_release(manifest);
}

static void switches_nothing_on_when_a_newer_version_would_run(void) {
    static pages_world world;
    ask_about_the_offered(&world, "take-newer");
    have_a_wider_version_installed();
    expect_asked_again(&world, "another version of fresh would run by now");
    close_world(&world);
}

static void switches_nothing_on_when_the_settings_pin_another_version(void) {
    static pages_world world;
    ask_about_the_offered(&world, "take-pinned");
    offer_a_plugin("1.3.0", WIDER_ACCESS);
    write_ecosystem_settings("{\"plugins\":{\"" OFFERED "\":{\"pin\":\"1.3.0\"}}}");
    expect_asked_again(&world, "another version of fresh would run by now");
    close_world(&world);
}

static void installs_nothing_whose_files_changed_since_they_were_shown(void) {
    static pages_world world;
    ask_about_the_offered(&world, "take-changed");
    write_in(cache, "bundles/" OFFERED "/1.2.0/.stored.json",
             "{\"files\":{\"plugin.json\":\"" OTHER_HASH "\"},\"sizes\":{\"plugin.json\":2}}");
    expect_asked_again(&world, "are gone or changed");
    close_world(&world);
}

static void installs_nothing_whose_file_was_changed_before_the_yes(void) {
    static pages_world world;
    page_book *book = &world.book;
    ask_about_the_offered(&world, "take-changed-file");
    write_in(cache, "bundles/" OFFERED "/1.2.0/plugin.json", "{}");
    book_choose(book, "yes");
    book_wait(book);
    book_expect(book, "status file plugin.json of fresh@1.2.0 is gone or changed since it was fetched");
    CHECK(!is_enabled(OFFERED));
    CHECK(!exists_in(cache, "bundles/" OFFERED "/1.2.0/.stored.json"));
    close_world(&world);
}

/** @implNote A plugin the settings have on runs as soon as a version of it is marked, whatever the user answers. */
static void a_no_leaves_nothing_a_start_could_run(void) {
    static pages_world world;
    page_book *book = &world.book;
    start_pages_world("take-missing");
    offer_a_plugin("1.2.0", WIDER_ACCESS);
    write_ecosystem_settings("{\"plugins\":{\"" OFFERED "\":{\"enabled\":true}}}");
    open_pages_of(&world, LOADER);
    book_open(book, PREFIX "plugin/" OFFERED);
    book_choose(book, "install");
    book_wait(book);
    book_expect(book, "told network, connect | anything | to ask all\n");
    CHECK(!exists_in(cache, "bundles/" OFFERED "/1.2.0/.stored.json"));
    book_choose(book, "no");
    CHECK(!is_there_a_folder(cache, "bundles/" OFFERED));
    book_expect(book, "enabled but not installed");
    book_choose(book, "install");
    book_wait(book);
    book_choose(book, "yes");
    book_wait(book);
    book_expect(book, "status It is installed and on.\n");
    book_expect(book, "title fresh | 1.2.0\n");
    close_world(&world);
}

static void a_no_leaves_what_another_install_completed_meanwhile(void) {
    static pages_world world;
    ask_about_the_offered(&world, "take-completed");
    mark_installed("bundles", OFFERED, "1.2.0");
    book_choose(&world.book, "no");
    CHECK(exists_in(cache, "bundles/" OFFERED "/1.2.0/plugin.json"));
    close_world(&world);
}

static void installs_the_shown_version_though_it_is_listed_no_more(void) {
    static pages_world world;
    page_book *book = &world.book;
    ask_about_the_offered(&world, "take-unlisted");
    offer_a_plugin("1.3.0", WIDER_ACCESS);
    cJSON *item = cJSON_GetObjectItemCaseSensitive(catalog_items, OFFERED);
    cJSON_DeleteItemFromObjectCaseSensitive(cJSON_GetObjectItemCaseSensitive(item, "versions"), "1.2.0");
    write_catalog();
    book_choose(book, "yes");
    book_wait(book);
    book_expect(book, "status It is installed and on.\n");
    book_expect(book, "title fresh | 1.2.0\n");
    CHECK(is_enabled(OFFERED));
    close_world(&world);
}

#define DETECTED "idle"

static void install_detected(const char *version, const char *access) {
    char rest[200];
    char manifest[800];
    mark_installed("bundles", DETECTED, version);
    CHECK((size_t)snprintf(rest, sizeof rest, "bundles/" DETECTED "/%s/plugin.json", version) < sizeof rest);
    CHECK((size_t)snprintf(manifest, sizeof manifest, "{\"id\":\"" DETECTED "\",\"version\":\"%s\",\"language\":\"" LANGUAGE
             "\",\"capabilities\":{\"provides\":[],\"consumes\":[]},\"access\":%s}", version, access) < sizeof manifest);
    write_in(cache, rest, manifest);
}

/** Opens the page of a plugin that is off at 1.1.0, latest the newest the catalog lists. */
static void open_a_plugin_that_is_off(pages_world *world, const char *label, const char *latest) {
    start_pages_world(label);
    list_plugin(DETECTED, "1.1.0", latest);
    if (strcmp(latest, "1.1.0") != 0) {
        list_plugin(DETECTED, latest, latest);
    }
    cJSON_ReplaceItemInObjectCaseSensitive(cJSON_GetObjectItemCaseSensitive(catalog_items, DETECTED), "language",
                                           cJSON_CreateString(LANGUAGE));
    install_detected("1.1.0", "[]");
    activate(DETECTED, "1.1.0");
    write_catalog();
    write_ecosystem_settings("{\"plugins\":{\"" DETECTED "\":{\"enabled\":false}}}");
    open_pages_of(world, LOADER);
    book_open(&world->book, PREFIX "plugin/" DETECTED);
}

static void asks_about_the_version_that_runs_once_it_is_on(void) {
    static pages_world world;
    page_book *book = &world.book;
    open_a_plugin_that_is_off(&world, "take-latest", "1.2.0");
    install_detected("1.2.0", WIDER_ACCESS);
    book_choose(book, "switch-on");
    book_expect(book, "text Switch idle 1.2.0 on?\n");
    book_expect(book, "told network, connect | anything | to ask all\n");
    book_choose(book, "yes");
    book_expect(book, "status It is on.\n");
    book_expect(book, "title idle | 1.2.0\n");
    close_world(&world);
}

static void switches_on_only_the_version_that_was_shown(void) {
    static pages_world world;
    page_book *book = &world.book;
    open_a_plugin_that_is_off(&world, "take-overtaken", "1.2.0");
    book_choose(book, "switch-on");
    book_expect(book, "text Switch idle 1.1.0 on?\n");
    install_detected("1.2.0", "[]");
    book_choose(book, "yes");
    book_expect(book, "status another version of idle would run by now");
    CHECK(!is_enabled(DETECTED));
    close_world(&world);
}

/* The keys of the rows. */

static void a_row_says_what_its_keys_do_and_each_asks_first(void) {
    static pages_world world;
    page_book *book = &world.book;
    start_pages_world("take-keys");
    offer_a_plugin("1.2.0", OFFERED_ACCESS);
    open_pages_of(&world, LOADER);
    book_open(book, PLUGINS_PAGE);
    book_expect_keys(book, "plugin/" PLUGIN, "enter open, f switch off");
    book_expect_keys(book, "plugin/" OFFERED, "enter open, i install");
    book_press(book, "plugin/" OFFERED, "i");
    book_wait(book);
    book_expect(book, "text Install fresh 1.2.0 and switch it on?\n");
    book_expect_keys(book, "no", "enter leave it");
    book_expect_keys(book, "yes", "enter install it");
    book_choose(book, "no");
    book_escape(book);
    CHECK(!is_enabled(OFFERED));
    book_press(book, "plugin/" PLUGIN, "f");
    book_expect(book, "title Switch off\n");
    book_expect_keys(book, "no", "enter leave it on");
    book_expect_keys(book, "yes", "enter switch it off");
    book_choose(book, "yes");
    check_text(book_page(book), PLUGIN_PAGE, "the page after switching off");
    book_expect(book, "status It is off.\n");
    book_expect_keys(book, "switch-on", "enter switch on");
    book_escape(book);
    book_expect_keys(book, "plugin/" PLUGIN, "enter open, o switch on");
    book_press(book, "plugin/" PLUGIN, "o");
    book_expect(book, " on?\n");
    book_expect_keys(book, "yes", "enter switch it on");
    book_choose(book, "yes");
    book_expect(book, "status It is on.\n");
    close_world(&world);
}

/** @implNote The cursor goes on to the next row when its own goes, so a key may come to a row that does not name it. */
static void a_key_the_row_does_not_name_does_nothing(void) {
    static pages_world world;
    page_book *book = &world.book;
    start_pages_world("take-other-keys");
    offer_a_plugin("1.2.0", OFFERED_ACCESS);
    open_pages_of(&world, LOADER);
    book_open(book, PLUGINS_PAGE);
    book_press(book, "plugin/" PLUGIN, "o");
    book_press(book, "plugin/" PLUGIN, "i");
    book_press(book, "plugin/" PLUGIN, "x");
    book_press(book, "plugin/" OFFERED, "f");
    book_press(book, "plugin/" OFFERED, "o");
    CHECK(book->program->chosen(book->program->context, PLUGINS_PAGE, "", "f") == SPISOR_OK);
    book_tell(book);
    check_text(book_page(book), PLUGINS_PAGE, "the page after keys that say nothing");
    book_choose(book, "plugin/" PLUGIN);
    book_fill(book, "setting/mode", "far");
    book_press(book, "save", "f");
    book_expect(book, "status Not saved yet: choose Save.\n");
    book_press(book, "switch-off", "o");
    check_text(book_page(book), PLUGIN_PAGE, "the page after a key of another row");
    book_choose(book, "switch-off");
    book_press(book, "yes", "f");
    book_expect(book, "title Switch off\n");
    CHECK(is_enabled(PLUGIN));
    close_world(&world);
}

/* Stopping. */

static void stall_the_download(int is_stalled) {
    runtime_fetch_stall_file_urls(is_stalled ? "/" OFFERED "/" : NULL, is_stalled ? STALLED_MILLISECONDS : 0);
}

/** Opens the offered plugin's page and has its download begin, which then stands still. */
static void start_a_stalled_download(pages_world *world, const char *label) {
    start_pages_world(label);
    offer_a_plugin("1.2.0", OFFERED_ACCESS);
    stall_the_download(1);
    open_pages_of(world, LOADER);
    book_open(&world->book, PLUGINS_PAGE);
    book_choose(&world->book, "plugin/" OFFERED);
    book_choose(&world->book, "install");
    book_expect(&world->book, "status Fetching it to see what it wants to access...\n");
    runtime_pause_milliseconds(200);
}

static void expect_nothing_was_left(double started) {
    double took = runtime_now_milliseconds() - started;
    if (took > STOPPED_WITHIN_MILLISECONDS) {
        fprintf(stderr, "the stop took %.0f milliseconds\n", took);
        check_failures++;
    }
    CHECK(!is_enabled(OFFERED));
    CHECK(!exists_in(cache, "bundles/" OFFERED "/1.2.0/plugin.json"));
    CHECK(!exists_in(cache, "bundles/" OFFERED "/1.2.0/.stored.json"));
    CHECK(!is_there_a_folder(cache, "bundles/" OFFERED));
    stall_the_download(0);
}

static void a_loading_plugin_is_stopped_on_its_page(void) {
    static pages_world world;
    page_book *book = &world.book;
    start_a_stalled_download(&world, "take-stop");
    double started = runtime_now_milliseconds();
    book_expect_keys(book, "stop", "enter stop");
    book_choose(book, "stop");
    book_wait(book);
    expect_nothing_was_left(started);
    book_expect(book, "status Stopped. Nothing was switched on.\n");
    book_expect(book, "row Install and switch on\n");
    book_choose(book, "install");
    book_wait(book);
    book_expect(book, "text Install fresh 1.2.0 and switch it on?\n");
    close_world(&world);
}

static void leaving_the_page_stops_what_still_loads(void) {
    static pages_world world;
    page_book *book = &world.book;
    start_a_stalled_download(&world, "take-leave");
    double started = runtime_now_milliseconds();
    book_escape(book);
    check_text(book_page(book), PLUGINS_PAGE, "the page the user went back to");
    book_wait(book);
    expect_nothing_was_left(started);
    book_expect(book, "row fresh | 1.2.0 | not installed\n");
    book_expect_not(book, "status ");
    close_world(&world);
}

static void closing_stops_what_still_loads(void) {
    static pages_world world;
    start_a_stalled_download(&world, "take-close");
    double started = runtime_now_milliseconds();
    close_pages_of(&world);
    expect_nothing_was_left(started);
    CHECK(results_left() == 0);
    finish_pages_world();
}

static int is_present(const void *path) {
    return spisor_probe_file(path) == SPISOR_FILE_PRESENT;
}

/** Holds the settings' lock as a program does that tells nobody of it. */
static spisor_lock *hold_the_settings(void) {
    spisor_lock *held = NULL;
    char *path = runtime_joined(application_home, "config/.settings.lock");
    CHECK(spisor_lock_file(path, &held) == SPISOR_OK && held != NULL);
    spisor_memory_release(path);
    return held;
}

static spisor_lock *hold_the_registry(void) {
    spisor_lock *held = NULL;
    CHECK(runtime_hosts_lock(state, &held) == SPISOR_OK && held != NULL);
    return held;
}

/** Holds the settings' lock with a note that pid, which started at started, does. */
static spisor_lock *hold_the_settings_noted(long pid, double started) {
    char note[64];
    int length = snprintf(note, sizeof note, " %ld %.0f\n", pid, started);
    char *path = runtime_joined(application_home, "config/.settings.lock");
    CHECK(spisor_replace_file(path, (const uint8_t *)note, (size_t)length) == SPISOR_OK);
    spisor_memory_release(path);
    return hold_the_settings();
}

static child_process standing;

/** As a program of another process does that says so. */
static spisor_lock *hold_the_settings_for_another(void) {
    return hold_the_settings_noted(standing.pid, runtime_process_start((double)standing.pid));
}

/** As one did that ended without letting go, whose id this very process has by now. */
static spisor_lock *hold_the_settings_with_an_old_note(void) {
    return hold_the_settings_noted((long)current_process_id(), 1);
}

/** Has the page book choose yes, until the install stands before a lock held by the test. */
static void say_yes_and_wait_for_the_lock(pages_world *world) {
    char *marker = runtime_joined(cache, "bundles/" OFFERED "/1.2.0/.stored.json");
    book_choose(&world->book, "yes");
    book_expect(&world->book, "status Installing...\n");
    CHECK(wait_until(is_present, marker, PATIENCE_MILLISECONDS));
    spisor_memory_release(marker);
    runtime_pause_milliseconds(300);
}

static void expect_within(double started, double limit, const char *what) {
    double took = runtime_now_milliseconds() - started;
    if (took > limit) {
        fprintf(stderr, "%s took %.0f milliseconds\n", what, took);
        check_failures++;
    }
}

static void expect_nothing_switched_over(void) {
    CHECK(!is_enabled(OFFERED));
    CHECK(!is_switching_over(NULL));
}

static void closing_does_not_wait_for_a_lock(const char *label, spisor_lock *(*hold)(void)) {
    static pages_world world;
    ask_about_the_offered(&world, label);
    spisor_lock *held = hold();
    say_yes_and_wait_for_the_lock(&world);
    double started = runtime_now_milliseconds();
    close_pages_of(&world);
    expect_within(started, STOPPED_WITHIN_MILLISECONDS, "closing");
    expect_nothing_switched_over();
    spisor_unlock(held);
    finish_pages_world();
}

static void closing_waits_once_for_all_it_takes_back(void) {
    static pages_world world;
    page_book *book = &world.book;
    ask_about_the_offered(&world, "take-close-two");
    offer(OFFERED_TOO, "1.0.0", OFFERED_ACCESS);
    book_open(book, PREFIX "plugin/" OFFERED_TOO);
    book_choose(book, "install");
    book_wait(book);
    book_expect(book, "text Install later 1.0.0 and switch it on?\n");
    char *path = runtime_joined(cache, ".markers.lock");
    spisor_lock *held = NULL;
    CHECK(spisor_lock_file(path, &held) == SPISOR_OK);
    double started = runtime_now_milliseconds();
    close_pages_of(&world);
    expect_within(started, CLOSED_WITHIN_MILLISECONDS, "closing with two questions open");
    CHECK(exists_in(cache, "bundles/" OFFERED "/1.2.0/plugin.json"));
    spisor_unlock(held);
    spisor_memory_release(path);
    finish_pages_world();
}

static spisor_lock *hold_the_markers(void) {
    spisor_lock *held = NULL;
    char *path = runtime_joined(cache, ".markers.lock");
    CHECK(spisor_lock_file(path, &held) == SPISOR_OK);
    spisor_memory_release(path);
    return held;
}

static void say_no(page_book *book) {
    choose_at_once(book, "no");
}

static void leave_the_question(page_book *book) {
    double started = runtime_now_milliseconds();
    book_escape(book);
    expect_within(started, ANSWERED_WITHIN_MILLISECONDS, "leaving the question");
}

static void a_no_holds_nobody_up(const char *label, void (*refuse)(page_book *book)) {
    static pages_world world;
    page_book *book = &world.book;
    ask_about_the_offered(&world, label);
    spisor_lock *held = hold_the_markers();
    refuse(book);
    book_expect(book, "status What was begun before is coming to its end...\n");
    CHECK(exists_in(cache, "bundles/" OFFERED "/1.2.0/plugin.json"));
    spisor_unlock(held);
    book_wait(book);
    book_expect(book, "row Install and switch on\n");
    CHECK(!is_there_a_folder(cache, "bundles/" OFFERED));
    close_world(&world);
}

/** Has the user say no while the cache is held for good, so that what was fetched stays. */
static void say_no_in_vain(pages_world *world, const char *label) {
    ask_about_the_offered(world, label);
    spisor_lock *held = hold_the_markers();
    say_no(&world->book);
    book_wait(&world->book);
    book_expect(&world->book, "row Install and switch on\n");
    CHECK(exists_in(cache, "bundles/" OFFERED "/1.2.0/plugin.json"));
    spisor_unlock(held);
}

static void a_second_no_takes_back_what_the_first_could_not(void) {
    static pages_world world;
    say_no_in_vain(&world, "take-second-no");
    book_choose(&world.book, "install");
    book_wait(&world.book);
    say_no(&world.book);
    CHECK(!is_there_a_folder(cache, "bundles/" OFFERED));
    close_world(&world);
}

static void closing_takes_back_what_a_no_could_not(void) {
    static pages_world world;
    say_no_in_vain(&world, "take-close-owed");
    close_pages_of(&world);
    CHECK(!is_there_a_folder(cache, "bundles/" OFFERED));
    finish_pages_world();
}

/** What a yes that came to nothing left unmarked, since the cache was held then, goes with the next no. */
static void what_a_refused_install_could_not_take_back_goes_later(void) {
    static pages_world world;
    page_book *book = &world.book;
    ask_about_the_offered(&world, "take-refused-owed");
    spisor_lock *held = hold_the_markers();
    book_choose(book, "yes");
    book_wait(book);
    book_expect(book, "the cache is locked by another program");
    CHECK(exists_in(cache, "bundles/" OFFERED "/1.2.0/plugin.json"));
    spisor_unlock(held);
    book_choose(book, "install");
    book_wait(book);
    say_no(book);
    CHECK(!is_there_a_folder(cache, "bundles/" OFFERED));
    close_world(&world);
}

static void leaving_the_page_ends_the_wait_for_a_lock(void) {
    static pages_world world;
    page_book *book = &world.book;
    ask_about_the_offered(&world, "take-leave-waiting");
    spisor_lock *held = hold_the_settings();
    say_yes_and_wait_for_the_lock(&world);
    double started = runtime_now_milliseconds();
    book_escape(book);
    book_wait(book);
    expect_within(started, STOPPED_WITHIN_MILLISECONDS, "leaving");
    check_text(book_page(book), PLUGINS_PAGE, "the page the user went back to");
    book_expect_not(book, "status ");
    expect_nothing_switched_over();
    spisor_unlock(held);
    close_world(&world);
}

static void a_stop_is_told_until_what_was_fetched_is_taken_back(void) {
    static pages_world world;
    page_book *book = &world.book;
    ask_about_the_offered(&world, "take-stop-waiting");
    spisor_lock *held = hold_the_markers();
    book_choose(book, "yes");
    book_expect(book, "status Installing...\n");
    book_choose(book, "stop");
    book_expect(book, "status Stopping...\n");
    spisor_unlock(held);
    book_wait(book);
    book_expect(book, "status Stopped. Nothing was switched on.\n");
    CHECK(!is_there_a_folder(cache, "bundles/" OFFERED));
    expect_nothing_switched_over();
    close_world(&world);
}

/** Has the user say yes while hold's lock is held for good, expecting that the page names holder and that nothing is on. */
static void gives_up_on_a_lock(const char *label, spisor_lock *(*hold)(void), const char *holder) {
    static pages_world world;
    page_book *book = &world.book;
    ask_about_the_offered(&world, label);
    spisor_lock *held = hold();
    double started = runtime_now_milliseconds();
    book_choose(book, "yes");
    book_wait(book);
    expect_within(started, GIVEN_UP_WITHIN_MILLISECONDS, "giving up");
    book_expect(book, holder);
    expect_nothing_switched_over();
    spisor_unlock(held);
    book_choose(book, "install");
    book_wait(book);
    book_choose(book, "yes");
    book_wait(book);
    CHECK(is_enabled(OFFERED));
    close_world(&world);
}

static void gives_up_on_a_lock_that_is_not_let_go(void) {
    char holder[200];
    const char *arguments[] = {STANDS_STILL};
    standing = start_child(itself, arguments, 1, 0, NULL);
    CHECK(standing.pid > 0);
    snprintf(holder, sizeof holder, "is locked by pages_take_test (process %ld); wait until it is done or close it",
             standing.pid);
    gives_up_on_a_lock("take-settings-held", hold_the_settings, "is locked by another program");
    gives_up_on_a_lock("take-settings-other", hold_the_settings_for_another, holder);
    gives_up_on_a_lock("take-settings-old-note", hold_the_settings_with_an_old_note, "is locked by another program");
    kill_child(&standing);
    release_child(&standing);
    gives_up_on_a_lock("take-registry-held", hold_the_registry,
                       "is in use by this program itself, by something else it does; try again in a moment");
}

static void switches_nothing_on_when_a_newer_version_came_during_the_wait(void) {
    static pages_world world;
    page_book *book = &world.book;
    ask_about_the_offered(&world, "take-overtaken-late");
    spisor_lock *held = hold_the_settings();
    say_yes_and_wait_for_the_lock(&world);
    have_a_wider_version_installed();
    spisor_unlock(held);
    book_wait(book);
    book_expect(book, "status another version of fresh would run by now");
    book_expect(book, "choose it again");
    expect_nothing_switched_over();
    close_world(&world);
}

/** Has the settings have the plugin on that is on offer, and the user say yes to installing it. */
static void agree_to_one_that_is_on(pages_world *world, const char *label) {
    start_pages_world(label);
    offer_a_plugin("1.2.0", OFFERED_ACCESS);
    write_ecosystem_settings("{\"plugins\":{\"" OFFERED "\":{\"enabled\":true}}}");
    open_pages_of(world, LOADER);
    book_open(&world->book, PREFIX "plugin/" OFFERED);
    book_choose(&world->book, "install");
}

static void a_stop_says_that_the_agreed_version_runs_all_the_same(void) {
    static pages_world world;
    page_book *book = &world.book;
    agree_to_one_that_is_on(&world, "take-stopped-whole");
    book_wait(book);
    spisor_lock *held = hold_the_registry();
    say_yes_and_wait_for_the_lock(&world);
    book_choose(book, "stop");
    book_wait(book);
    book_expect(book, "status Stopped. But 1.2.0 is fetched and the settings have it on, so it runs from the next start.\n");
    spisor_unlock(held);
    close_world(&world);
}

static void a_refusal_says_that_the_agreed_version_runs_all_the_same(void) {
    static pages_world world;
    page_book *book = &world.book;
    agree_to_one_that_is_on(&world, "take-refused-whole");
    book_wait(book);
    spisor_lock *held = hold_the_registry();
    book_choose(book, "yes");
    book_wait(book);
    book_expect(book, "is in use by this program itself");
    book_expect(book, "But 1.2.0 is fetched and the settings have it on, so it runs from the next start.\n");
    spisor_unlock(held);
    close_world(&world);
}

static void a_stop_before_the_question_says_that_nothing_was_installed(void) {
    static pages_world world;
    page_book *book = &world.book;
    stall_the_download(1);
    agree_to_one_that_is_on(&world, "take-stopped-early");
    runtime_pause_milliseconds(200);
    book_choose(book, "stop");
    book_wait(book);
    book_expect(book, "status Stopped. Nothing was installed.\n");
    stall_the_download(0);
    close_world(&world);
}

/* Switching on what is installed, while another program writes the settings. */

static void switches_on_once_the_settings_are_let_go(const char *label, int is_overtaken, const char *says) {
    static pages_world world;
    page_book *book = &world.book;
    open_a_plugin_that_is_off(&world, label, "1.2.0");
    book_choose(book, "switch-on");
    book_expect(book, "text Switch idle 1.1.0 on?\n");
    spisor_lock *held = hold_the_settings();
    choose_at_once(book, "yes");
    book_expect(book, "status Switching it on...\n");
    if (is_overtaken) {
        install_detected("1.2.0", WIDER_ACCESS);
    }
    spisor_unlock(held);
    book_wait(book);
    book_expect(book, says);
    CHECK(is_enabled(DETECTED) == !is_overtaken);
    close_world(&world);
}

static void switches_nothing_on_while_the_settings_are_held(void) {
    static pages_world world;
    page_book *book = &world.book;
    open_a_plugin_that_is_off(&world, "take-on-held", "1.1.0");
    book_choose(book, "switch-on");
    spisor_lock *held = hold_the_settings();
    double started = runtime_now_milliseconds();
    choose_at_once(book, "yes");
    book_wait(book);
    expect_within(started, GIVEN_UP_WITHIN_MILLISECONDS, "giving up");
    book_expect(book, "is locked by another program");
    book_expect(book, "row Switch on\n");
    CHECK(!is_enabled(DETECTED));
    spisor_unlock(held);
    close_world(&world);
}

/** The world where a yes to switching on waits for the settings, which the test holds. */
static spisor_lock *have_a_switch_wait(pages_world *world, const char *label) {
    open_a_plugin_that_is_off(world, label, "1.1.0");
    book_choose(&world->book, "switch-on");
    spisor_lock *held = hold_the_settings();
    choose_at_once(&world->book, "yes");
    return held;
}

static void a_switch_that_waits_is_stopped_on_its_page(void) {
    static pages_world world;
    page_book *book = &world.book;
    spisor_lock *held = have_a_switch_wait(&world, "take-on-stopped");
    double started = runtime_now_milliseconds();
    book_choose(book, "stop");
    book_wait(book);
    expect_within(started, STOPPED_WITHIN_MILLISECONDS, "stopping");
    book_expect(book, "status Stopped. It stays as it was.\n");
    book_expect(book, "row Switch on\n");
    spisor_unlock(held);
    CHECK(!is_enabled(DETECTED));
    close_world(&world);
}

static void a_switch_goes_on_when_its_page_is_left(void) {
    static pages_world world;
    page_book *book = &world.book;
    spisor_lock *held = have_a_switch_wait(&world, "take-on-left");
    book_escape(book);
    book_open(book, PLUGINS_PAGE);
    spisor_unlock(held);
    book_wait(book);
    book_expect(book, "status idle is on.\n");
    CHECK(is_enabled(DETECTED));
    close_world(&world);
}

static void a_switch_whose_page_was_left_says_why_it_failed(void) {
    static pages_world world;
    page_book *book = &world.book;
    spisor_lock *held = have_a_switch_wait(&world, "take-on-left-held");
    book_escape(book);
    book_open(book, PLUGINS_PAGE);
    book_wait(book);
    book_expect(book, "status idle could not be switched on: the settings folder is locked by another program");
    spisor_unlock(held);
    close_world(&world);
}

/** Has the plugin on be switched off too while the settings are held, the user staying on its page. */
static void switch_the_other_off(page_book *book) {
    book_open(book, PLUGINS_PAGE);
    book_choose(book, "plugin/" PLUGIN);
    book_choose(book, "switch-off");
    choose_at_once(book, "yes");
}

/** The world where one plugin is on and another off, and a yes to switching on the second waits, its page left. */
static spisor_lock *leave_a_waiting_switch(pages_world *world, const char *label) {
    open_a_plugin_that_is_off(world, label, "1.1.0");
    write_ecosystem_settings("{\"plugins\":{\"" PLUGIN "\":{\"enabled\":true},\"" DETECTED "\":{\"enabled\":false}}}");
    book_choose(&world->book, "switch-on");
    spisor_lock *held = hold_the_settings();
    choose_at_once(&world->book, "yes");
    book_escape(&world->book);
    return held;
}

static int is_the_first_switched(const void *unused) {
    (void)unused;
    return is_enabled(DETECTED);
}

static int are_both_switched(const void *unused) {
    (void)unused;
    return is_enabled(DETECTED) && !is_enabled(PLUGIN);
}

/** Lets the settings go and waits until both runs wrote theirs and ended. */
static void let_both_switch(spisor_lock *held) {
    spisor_unlock(held);
    CHECK(wait_until(are_both_switched, NULL, PATIENCE_MILLISECONDS));
    runtime_pause_milliseconds(1500);
}

static void tells_what_came_of_several_left_pages_together(void) {
    static pages_world world;
    page_book *book = &world.book;
    spisor_lock *held = leave_a_waiting_switch(&world, "take-two-left");
    switch_the_other_off(book);
    book_back(book);
    let_both_switch(held);
    book_tell(book);
    book_expect(book, "idle is on.\n");
    book_expect(book, "Orchard is off.\n");
    close_world(&world);
}

static void what_a_page_says_itself_stays_beside_what_came_of_a_left_one(void) {
    static pages_world world;
    page_book *book = &world.book;
    spisor_lock *held = leave_a_waiting_switch(&world, "take-own-and-left");
    switch_the_other_off(book);
    let_both_switch(held);
    book_tell(book);
    book_expect(book, "status It is off.\nidle is on.\n");
    close_world(&world);
}

static void let_the_first_switch(spisor_lock *held) {
    spisor_unlock(held);
    CHECK(wait_until(is_the_first_switched, NULL, PATIENCE_MILLISECONDS));
    runtime_pause_milliseconds(1500);
}

static void what_came_of_a_left_page_waits_until_the_page_seen_is_done(void) {
    static pages_world world;
    page_book *book = &world.book;
    spisor_lock *held = leave_a_waiting_switch(&world, "take-left-busy");
    book_open(book, PLUGINS_PAGE);
    book_choose(book, "plugin/" PLUGIN);
    book_choose(book, "action/hang");
    wait_until_it_hangs();
    runtime_pause_milliseconds(LOCK_GIVEN_UP_MILLISECONDS);
    spisor_unlock(held);
    book_tell(book);
    book_expect(book, "status Working...\n");
    book_expect_not(book, "idle could not be switched on");
    book_choose(book, "stop");
    book_wait(book);
    book_expect(book, "status Stopped before it finished.\nidle could not be switched on: ");
    close_world(&world);
}

static void what_came_of_a_left_page_is_not_told_on_one_that_goes_back(void) {
    static pages_world world;
    page_book *book = &world.book;
    spisor_lock *held = leave_a_waiting_switch(&world, "take-left-back");
    book_open_page(book, PLUGINS_PAGE);
    let_the_first_switch(held);
    book_open(book, PREFIX "plugin/gone");
    check_text(book_page(book), PLUGINS_PAGE, "the page seen in the end");
    book_expect(book, "status idle is on.\n");
    close_world(&world);
}

static void switches_that_closing_gave_up_are_told_when_the_pages_are_opened_again(void) {
    static pages_world world;
    page_book *book = &world.book;
    spisor_lock *held = leave_a_waiting_switch(&world, "take-two-given-up");
    switch_the_other_off(book);
    close_pages_of(&world);
    spisor_unlock(held);
    CHECK(!is_enabled(DETECTED) && is_enabled(PLUGIN));
    open_pages_of(&world, LOADER);
    book_open(book, PLUGINS_PAGE);
    book_expect(book, " switched on: ");
    book_expect(book, " switched off: ");
    CHECK(book->status_role == TERMINAL_ROLE_WARNING_TEXT || book->status_role == TERMINAL_ROLE_DANGER_TEXT);
    check_text(kept_untold(), "", "what is left to tell");
    close_world(&world);
}

/** Lets a lock go a while after it was given. */
typedef struct short_hold {
    spisor_lock *held;
    runtime_thread thread;
} short_hold;

static void let_go_soon(void *argument) {
    short_hold *hold = argument;
    runtime_pause_milliseconds(700);
    spisor_unlock(hold->held);
}

static void closing_gives_a_switch_its_time(void) {
    static pages_world world;
    short_hold hold;
    hold.held = have_a_switch_wait(&world, "take-on-close");
    CHECK(runtime_thread_start(&hold.thread, let_go_soon, &hold));
    close_pages_of(&world);
    runtime_thread_join(&hold.thread);
    check_text(kept_untold(), "", "what is left to tell of a switch that was done");
    CHECK(is_enabled(DETECTED));
    finish_pages_world();
}

static void switches_off_beside_the_page(void) {
    static pages_world world;
    page_book *book = &world.book;
    open_a_plugin_that_is_off(&world, "take-off-held", "1.1.0");
    book_choose(book, "switch-on");
    book_choose(book, "yes");
    book_expect(book, "status It is on.\n");
    book_choose(book, "switch-off");
    spisor_lock *held = hold_the_settings();
    choose_at_once(book, "yes");
    book_expect(book, "status Switching it off...\n");
    spisor_unlock(held);
    book_wait(book);
    book_expect(book, "status It is off.\n");
    CHECK(!is_enabled(DETECTED));
    close_world(&world);
}

/* A switch-over that has begun. */

static char *signal_path(const char *name) {
    char rest[80];
    CHECK((size_t)snprintf(rest, sizeof rest, "signals/%s", name) < sizeof rest);
    return runtime_joined(scratch, rest);
}

static void let_the_switch_over_go_on(void) {
    char *release = signal_path("release");
    CHECK(spisor_replace_file(release, (const uint8_t *)"", 0) == SPISOR_OK);
    spisor_memory_release(release);
}

/** Says that the install came this far, then holds it until let_the_switch_over_go_on. */
static void wait_to_go_on(void) {
    char *paused = signal_path("paused");
    char *release = signal_path("release");
    CHECK(spisor_replace_file(paused, (const uint8_t *)"", 0) == SPISOR_OK);
    CHECK(wait_until(is_present, release, PATIENCE_MILLISECONDS));
    spisor_memory_release(release);
    spisor_memory_release(paused);
}

/** Says yes to the offered plugin and leaves its page once the install switches over, which waits to be told to go on. */
static void leave_while_it_switches_over(pages_world *world, const char *label) {
    ask_about_the_offered(world, label);
    char *signals = runtime_joined(scratch, "signals");
    char *paused = signal_path("paused");
    CHECK(spisor_make_directories(signals) == SPISOR_OK);
    runtime_own_settings_before_enabling(wait_to_go_on);
    book_choose(&world->book, "yes");
    CHECK(wait_until(is_present, paused, PATIENCE_MILLISECONDS));
    CHECK(is_switching_over(NULL));
    spisor_memory_release(paused);
    spisor_memory_release(signals);
    book_escape(&world->book);
    check_text(book_page(&world->book), PLUGINS_PAGE, "the page the user went back to");
}

static void a_begun_switch_over_is_finished_and_not_begun_twice(void) {
    static pages_world world;
    page_book *book = &world.book;
    leave_while_it_switches_over(&world, "take-begun");
    book_choose(book, "plugin/" OFFERED);
    CHECK(!book_has_id(book, "install"));
    book_expect(book, "status What was begun before is coming to its end...\n");
    let_the_switch_over_go_on();
    book_wait(book);
    book_expect(book, "status fresh is installed and on.\n");
    book_expect(book, "row Switch off\n");
    CHECK(is_enabled(OFFERED));
    close_world(&world);
}

static void a_failure_is_told_on_whichever_page_is_seen(void) {
    static pages_world world;
    page_book *book = &world.book;
    leave_while_it_switches_over(&world, "take-left-failure");
    char *settings = runtime_joined(application_home, "config/settings.json");
    runtime_remove_file_entry(settings);
    CHECK(spisor_make_directories(settings) == SPISOR_OK);
    spisor_memory_release(settings);
    let_the_switch_over_go_on();
    book_wait(book);
    check_text(book_page(book), PLUGINS_PAGE, "the page the user is on");
    book_expect(book, "status fresh could not be installed: ");
    close_world(&world);
}

static void closing_finishes_a_begun_switch_over(void) {
    static pages_world world;
    leave_while_it_switches_over(&world, "take-close-begun");
    let_the_switch_over_go_on();
    close_pages_of(&world);
    CHECK(is_enabled(OFFERED));
    finish_pages_world();
}

static void expect_nothing_held(void) {
    int has_newer = 0;
    cJSON *held = runtime_held_versions(state, runtime_clock_milliseconds(), &has_newer);
    CHECK(held != NULL && cJSON_GetArraySize(held) == 0);
    cJSON_Delete(held);
}

static void closing_lets_go_of_what_was_fetched_and_not_yet_shown(void) {
    static pages_world world;
    start_pages_world("take-close-fetched");
    offer_a_plugin("1.2.0", OFFERED_ACCESS);
    open_pages_of(&world, LOADER);
    book_open(&world.book, PREFIX "plugin/" OFFERED);
    book_choose(&world.book, "install");
    char *manifest = runtime_joined(cache, "bundles/" OFFERED "/1.2.0/plugin.json");
    CHECK(wait_until(is_present, manifest, PATIENCE_MILLISECONDS));
    spisor_memory_release(manifest);
    runtime_pause_milliseconds(200);
    close_pages_of(&world);
    expect_nothing_held();
    CHECK(!is_there_a_folder(cache, "bundles/" OFFERED));
    finish_pages_world();
}

static void keeps_a_sweep_away_while_it_asks(void) {
    static pages_world world;
    int has_newer = 0;
    ask_about_the_offered(&world, "take-held");
    cJSON *held = runtime_held_versions(state, runtime_clock_milliseconds(), &has_newer);
    CHECK(cJSON_GetArraySize(held) == 1);
    check_text(text_at(cJSON_GetArrayItem(held, 0), OFFERED), "1.2.0", "the version the question holds");
    cJSON_Delete(held);
    book_choose(&world.book, "no");
    expect_nothing_held();
    close_world(&world);
}

static void says_why_a_plugin_could_not_be_fetched(void) {
    static pages_world world;
    page_book *book = &world.book;
    start_pages_world("take-failed");
    offer_a_plugin("1.2.0", OFFERED_ACCESS);
    write_in(catalog_folder, OFFERED "/1.2.0/plugin.json", "other bytes");
    open_pages_of(&world, LOADER);
    book_open(book, PREFIX "plugin/" OFFERED);
    book_choose(book, "install");
    book_wait(book);
    check_text(book_page(book), PREFIX "plugin/" OFFERED, "the page after a failed fetch");
    book_expect(book, "status ");
    book_expect(book, "row Install and switch on\n");
    close_world(&world);
}

int main(int count, char **arguments) {
    if (count == 2 && strcmp(arguments[1], STANDS_STILL) == 0) {
        runtime_pause_milliseconds(120000);
        return 0;
    }
    itself = arguments[0];
    asks_what_a_plugin_on_offer_may_access_before_it_is_installed();
    installs_the_version_that_was_shown_and_not_a_newer_one();
    switches_nothing_on_when_a_newer_version_would_run();
    switches_nothing_on_when_the_settings_pin_another_version();
    installs_nothing_whose_files_changed_since_they_were_shown();
    installs_nothing_whose_file_was_changed_before_the_yes();
    a_no_leaves_nothing_a_start_could_run();
    a_no_leaves_what_another_install_completed_meanwhile();
    installs_the_shown_version_though_it_is_listed_no_more();
    asks_about_the_version_that_runs_once_it_is_on();
    switches_on_only_the_version_that_was_shown();
    a_row_says_what_its_keys_do_and_each_asks_first();
    a_key_the_row_does_not_name_does_nothing();
    a_loading_plugin_is_stopped_on_its_page();
    leaving_the_page_stops_what_still_loads();
    closing_stops_what_still_loads();
    closing_does_not_wait_for_a_lock("take-close-settings", hold_the_settings);
    closing_does_not_wait_for_a_lock("take-close-registry", hold_the_registry);
    closing_waits_once_for_all_it_takes_back();
    a_no_holds_nobody_up("take-no-held", say_no);
    a_no_holds_nobody_up("take-escape-held", leave_the_question);
    a_second_no_takes_back_what_the_first_could_not();
    closing_takes_back_what_a_no_could_not();
    what_a_refused_install_could_not_take_back_goes_later();
    a_stop_is_told_until_what_was_fetched_is_taken_back();
    leaving_the_page_ends_the_wait_for_a_lock();
    gives_up_on_a_lock_that_is_not_let_go();
    switches_nothing_on_when_a_newer_version_came_during_the_wait();
    a_stop_says_that_the_agreed_version_runs_all_the_same();
    a_refusal_says_that_the_agreed_version_runs_all_the_same();
    a_stop_before_the_question_says_that_nothing_was_installed();
    switches_on_once_the_settings_are_let_go("take-on-waited", 0, "status It is on.\n");
    switches_on_once_the_settings_are_let_go("take-on-overtaken", 1, "status another version of idle would run by now");
    switches_nothing_on_while_the_settings_are_held();
    a_switch_that_waits_is_stopped_on_its_page();
    a_switch_goes_on_when_its_page_is_left();
    a_switch_whose_page_was_left_says_why_it_failed();
    tells_what_came_of_several_left_pages_together();
    what_a_page_says_itself_stays_beside_what_came_of_a_left_one();
    what_came_of_a_left_page_waits_until_the_page_seen_is_done();
    what_came_of_a_left_page_is_not_told_on_one_that_goes_back();
    switches_that_closing_gave_up_are_told_when_the_pages_are_opened_again();
    closing_gives_a_switch_its_time();
    switches_off_beside_the_page();
    a_begun_switch_over_is_finished_and_not_begun_twice();
    a_failure_is_told_on_whichever_page_is_seen();
    closing_finishes_a_begun_switch_over();
    closing_lets_go_of_what_was_fetched_and_not_yet_shown();
    keeps_a_sweep_away_while_it_asks();
    says_why_a_plugin_could_not_be_fetched();
    return check_summary("pages_take_test");
}
