#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "fetch_file.h"
#include "file_times.h"
#include "followed_entry.h"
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
#define OFFERED_ACCESS "[{\"kind\":\"network\",\"mode\":\"connect\",\"target\":\"https://fresh.test\",\"why\":\"to ask it\"}]"

#define WIDER_ACCESS "[{\"kind\":\"network\",\"mode\":\"connect\",\"target\":\"any\",\"why\":\"to ask all\"}]"
#define OTHER_HASH "44136fa355b3678a1146ad16f7e8649e94fb4fc21fe77e8310c060f61caaff8a"
#define STALLED_MILLISECONDS 60000u
#define STOPPED_WITHIN_MILLISECONDS 2000.0

/** Lists a plugin of version wanting access that is not installed, served from the scratch folder, in what an install extends. */
static void offer_a_plugin(const char *version, const char *access) {
    char manifest[1024];
    snprintf(manifest, sizeof manifest, "{\"id\":\"" OFFERED "\",\"version\":\"%s\",\"language\":\"" LANGUAGE
             "\",\"capabilities\":{\"provides\":[],\"consumes\":[]},\"access\":%s}", version, access);
    cJSON *item = catalog_item(OFFERED, "plugin", version);
    cJSON *listed = cJSON_AddObjectToObject(cJSON_GetObjectItemCaseSensitive(item, "versions"), version);
    cJSON_ReplaceItemInObjectCaseSensitive(item, "language", cJSON_CreateString(LANGUAGE));
    cJSON_AddItemToObject(cJSON_AddObjectToObject(listed, "files"), "plugin.json",
                          served_reference(OFFERED, version, "plugin.json", manifest, manifest));
    cJSON *host = (cJSON *)value_at(catalog_items, LANGUAGE "-host/versions/" LAYER_VERSION);
    cJSON_DeleteItemFromObjectCaseSensitive(host, RUNTIME_LIBRARY_FORM_MEMBER);
    cJSON_AddNumberToObject(host, RUNTIME_LIBRARY_FORM_MEMBER, RUNTIME_LIBRARY_FORM);
    write_in(scratch, "library.json", "{\"" RUNTIME_LIBRARY_FORM_MEMBER "\":1}");
    write_catalog();
    activate(LANGUAGE "-host", LAYER_VERSION);
}

static int is_there_a_folder(const char *base, const char *rest) {
    int out_of_memory = 0;
    char *path = runtime_joined(base, rest);
    int is_there = runtime_is_followed_directory(path, &out_of_memory);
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
    book_expect(book, "status Fetching it to see what it wants to access...\n");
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
    book_expect(book, "status Installing...\n");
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
    snprintf(rest, sizeof rest, "bundles/" DETECTED "/%s/plugin.json", version);
    snprintf(manifest, sizeof manifest, "{\"id\":\"" DETECTED "\",\"version\":\"%s\",\"language\":\"" LANGUAGE
             "\",\"capabilities\":{\"provides\":[],\"consumes\":[]},\"access\":%s}", version, access);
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
    book_choose(book, "stop");
    book_expect(book, "status Stopping...\n");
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

/** Holds the settings, so that an install that has begun to switch over stands still before the plugin is on. */
static spisor_lock *hold_the_settings(void) {
    spisor_lock *held = NULL;
    char *path = runtime_joined(application_home, "config/.settings.lock");
    CHECK(spisor_lock_file(path, &held) == SPISOR_OK && held != NULL);
    spisor_memory_release(path);
    return held;
}

/** Says yes to the offered plugin and leaves its page once the install switches over, held up by the lock answered. */
static spisor_lock *leave_while_it_switches_over(pages_world *world, const char *label) {
    ask_about_the_offered(world, label);
    spisor_lock *held = hold_the_settings();
    book_choose(&world->book, "yes");
    book_expect(&world->book, "status Installing...\n");
    CHECK(wait_until(is_switching_over, NULL, PATIENCE_MILLISECONDS));
    book_escape(&world->book);
    check_text(book_page(&world->book), PLUGINS_PAGE, "the page the user went back to");
    return held;
}

static void a_begun_switch_over_is_finished_and_not_begun_twice(void) {
    static pages_world world;
    page_book *book = &world.book;
    spisor_lock *held = leave_while_it_switches_over(&world, "take-begun");
    book_choose(book, "plugin/" OFFERED);
    CHECK(!book_has_id(book, "install"));
    book_expect(book, "status What was begun before is coming to its end...\n");
    spisor_unlock(held);
    book_wait(book);
    book_expect(book, "status fresh is installed and on.\n");
    book_expect(book, "row Switch off\n");
    CHECK(is_enabled(OFFERED));
    close_world(&world);
}

static void switches_nothing_on_when_a_newer_version_came_during_the_switch_over(void) {
    static pages_world world;
    page_book *book = &world.book;
    ask_about_the_offered(&world, "take-overtaken-late");
    spisor_lock *held = hold_the_settings();
    book_choose(book, "yes");
    CHECK(wait_until(is_switching_over, NULL, PATIENCE_MILLISECONDS));
    have_a_wider_version_installed();
    spisor_unlock(held);
    book_wait(book);
    book_expect(book, "status another version of fresh would run by now");
    book_expect(book, "choose it again");
    CHECK(!is_enabled(OFFERED));
    close_world(&world);
}

static void a_failure_is_told_on_whichever_page_is_seen(void) {
    static pages_world world;
    page_book *book = &world.book;
    spisor_lock *held = leave_while_it_switches_over(&world, "take-left-failure");
    write_in(application_home, "config/settings.json", "{\"plugins\": {");
    spisor_unlock(held);
    book_wait(book);
    check_text(book_page(book), PLUGINS_PAGE, "the page the user is on");
    book_expect(book, "status fresh could not be installed: ");
    close_world(&world);
}

static void closing_finishes_a_begun_switch_over(void) {
    static pages_world world;
    spisor_lock *held = leave_while_it_switches_over(&world, "take-close-begun");
    spisor_unlock(held);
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

int main(void) {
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
    a_loading_plugin_is_stopped_on_its_page();
    leaving_the_page_stops_what_still_loads();
    closing_stops_what_still_loads();
    a_begun_switch_over_is_finished_and_not_begun_twice();
    switches_nothing_on_when_a_newer_version_came_during_the_switch_over();
    a_failure_is_told_on_whichever_page_is_seen();
    closing_finishes_a_begun_switch_over();
    closing_lets_go_of_what_was_fetched_and_not_yet_shown();
    keeps_a_sweep_away_while_it_asks();
    says_why_a_plugin_could_not_be_fetched();
    return check_summary("pages_take_test");
}
