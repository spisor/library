#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "host_facts.h"
#include "identity.h"
#include "pages_world.h"

#if !defined(_WIN32)
#include <signal.h>
#include <unistd.h>
#endif

/**
 * @file
 * What the shared pages say and do, told to a stand-in for the terminal: every action's run is a real child.
 */

/** Longer than a stop takes; a run that is not stopped never ends. */
#define STOPPED_AT_ONCE_MILLISECONDS 3000.0

static cJSON *child_report(void) {
    char *text = text_in(scratch, "report.json");
    cJSON *report = parsed(text);
    spisor_memory_release(text);
    return report;
}

static void open_plugin(pages_world *world) {
    book_open(&world->book, PLUGINS_PAGE);
    book_choose(&world->book, "plugin/" PLUGIN);
    check_text(book_page(&world->book), PLUGIN_PAGE, "the page of the plugin");
}

static void lists_what_is_on_missing_off_and_on_offer(void) {
    static pages_world world;
    start_pages_world("pages-plugins");
    list_plugin("idle", "1.1.0", "1.1.0");
    mark_installed("bundles", "idle", "1.1.0");
    activate("idle", "1.1.0");
    write_in(cache, "bundles/idle/1.1.0/plugin.json",
             "{\"id\":\"idle\",\"version\":\"1.1.0\",\"entry\":\"index.js\"}");
    list_plugin("fresh", "1.2.0", "1.2.0");
    write_catalog();
    write_ecosystem_settings("{\"plugins\":{\"" PLUGIN "\":{\"enabled\":true},\"idle\":{\"enabled\":false},"
                             "\"ruined\":{\"enabled\":true}}}");
    open_pages_of(&world, LOADER);
    page_book *book = &world.book;
    book_open(book, PLUGINS_PAGE);
    book_expect(book, "row Orchard | 1.0.0 | on\n");
    book_expect(book, "row ruined |  | not installed | ruined is enabled but not installed; ");
    book_expect(book, "row idle | 1.1.0 | off\n");
    book_expect(book, "heading On offer\nrow fresh | 1.2.0 | not installed\n");
    book_expect_not(book, "No plugin is on");
    book_choose(book, "plugin/ruined");
    book_expect(book, "text ruined is enabled but not installed; ");
    close_world(&world);
}

static void says_when_no_plugin_is_on(void) {
    static pages_world world;
    start_pages_world("pages-none");
    write_ecosystem_settings("{}");
    open_pages_of(&world, LOADER);
    book_open(&world.book, PLUGINS_PAGE);
    book_expect(&world.book, "text No plugin is on.\n");
    close_world(&world);
}

static void never_calls_unreadable_settings_nothing_chosen(void) {
    static pages_world world;
    start_pages_world("pages-unreadable");
    write_in(application_home, "config/settings.json", "{\"plugins\": {");
    open_pages_of(&world, LOADER);
    book_open(&world.book, PLUGINS_PAGE);
    book_expect_not(&world.book, "No plugin is on");
    book_expect(&world.book, "settings.json");
    close_world(&world);
}

static void shows_the_reason_for_a_host_that_is_not_registered(void) {
    static pages_world world;
    start_pages_world("pages-stranger");
    open_pages_of(&world, "stranger");
    book_open(&world.book, PLUGINS_PAGE);
    book_expect(&world.book, "stranger");
    book_expect(&world.book, "not registered");
    book_expect_not(&world.book, "No plugin is on");
    book_end(&world.book);
    book_open(&world.book, PLUGIN_PAGE);
    book_expect(&world.book, "not registered");
    close_world(&world);
}

static void shows_a_plugin_s_settings_and_actions(void) {
    pages_world *world = open_world("pages-plugin");
    page_book *book = &world->book;
    open_plugin(world);
    book_expect(book, "title Orchard | 1.0.0\n");
    book_expect(book, "field How deep | 2\n");
    book_expect(book, "field mode | \n");
    book_expect(book, "field Token |  | Not set.\n");
    book_expect(book, "heading Rarely needed\nfield trace | ");
    book_expect(book, "heading Actions\nrow Greet\n");
    book_expect(book, "row Switch off\n");
    close_world(world);
}

static void saves_all_but_the_refused_field_and_names_it(void) {
    pages_world *world = open_world("pages-save");
    page_book *book = &world->book;
    open_plugin(world);
    book_fill(book, "setting/depth", "deep");
    book_expect(book, "status Not saved yet: choose Save.\n");
    book_fill(book, "setting/mode", "far");
    book_choose(book, "save");
    book_expect(book, "status Not saved: How deep. Everything else is saved.\n");
    book_expect(book, "field How deep | deep | ");
    book_escape(book);
    book_choose(book, "plugin/" PLUGIN);
    book_expect(book, "field How deep | 2\n");
    book_expect(book, "field mode | far\n");
    close_world(world);
}

/** Holds the lock file name in rest below place while the user saves mode and the token, expecting that says is told in time. */
static void save_while_held(const char *label, const char *place, const char *rest, const char *name,
                            const char *says) {
    pages_world *world = open_world(label);
    page_book *book = &world->book;
    spisor_lock *held = NULL;
    char *folder = runtime_joined(place, rest);
    char *path = runtime_joined(folder, name);
    open_plugin(world);
    CHECK(spisor_make_directories(folder) == SPISOR_OK && spisor_lock_file(path, &held) == SPISOR_OK);
    book_fill(book, "setting/mode", "far");
    book_fill(book, "setting/depth", "7");
    book_fill(book, "setting/token", KEY);
    choose_at_once(book, "save");
    book_expect(book, "status Saving...\n");
    book_expect_id(book, "stop");
    book_expect_not(book, "field ");
    book_wait(book);
    book_expect(book, says);
    book_expect(book, " is locked by another program");
    spisor_unlock(held);
    book_choose(book, "save");
    book_expect(book, "status Saved.\n");
    book_expect(book, "field mode | far\n");
    spisor_memory_release(path);
    spisor_memory_release(folder);
    close_world(world);
}

static void says_who_holds_what_it_cannot_save(void) {
    save_while_held("pages-save-held", portable, "plugins/" PLUGIN, ".settings.lock",
                    "status Not saved: How deep, mode. ");
    save_while_held("pages-save-secret-held", secrets_directory, "", "secrets.json.lock", "status Not saved: Token. ");
}

/** The world with mode and depth filled in and their file's lock held by the test. */
static pages_world *open_a_held_save(const char *label, spisor_lock **held) {
    pages_world *world = open_world(label);
    char *folder = runtime_joined(portable, "plugins/" PLUGIN);
    char *path = runtime_joined(folder, ".settings.lock");
    open_plugin(world);
    CHECK(spisor_make_directories(folder) == SPISOR_OK && spisor_lock_file(path, held) == SPISOR_OK);
    book_fill(&world->book, "setting/mode", "far");
    book_fill(&world->book, "setting/depth", "7");
    spisor_memory_release(path);
    spisor_memory_release(folder);
    return world;
}

static void each_field_of_a_save_waits_for_itself(void) {
    spisor_lock *held = NULL;
    pages_world *world = open_a_held_save("pages-save-each", &held);
    page_book *book = &world->book;
    choose_at_once(book, "save");
    runtime_pause_milliseconds(7000);
    spisor_unlock(held);
    book_wait(book);
    book_expect(book, "status Not saved: How deep. Everything else is saved.\n");
    book_expect(book, "field How deep | 7 | ");
    book_choose(book, "save");
    book_expect(book, "status Saved.\n");
    book_expect(book, "field mode | far\n");
    close_world(world);
}

static void a_save_is_stopped_on_its_page(void) {
    spisor_lock *held = NULL;
    pages_world *world = open_a_held_save("pages-save-stopped", &held);
    page_book *book = &world->book;
    choose_at_once(book, "save");
    double started = runtime_now_milliseconds();
    book_choose(book, "stop");
    book_wait(book);
    CHECK(runtime_now_milliseconds() - started < ANSWERED_WITHIN_MILLISECONDS);
    book_expect(book, "status Not saved: How deep, mode. ");
    spisor_unlock(held);
    book_expect(book, "field mode | far | ");
    close_world(world);
}

static void a_save_goes_on_when_its_page_is_left(void) {
    spisor_lock *held = NULL;
    pages_world *world = open_a_held_save("pages-save-left", &held);
    page_book *book = &world->book;
    choose_at_once(book, "save");
    book_escape(book);
    spisor_unlock(held);
    book_wait(book);
    book_expect(book, "status The settings of Orchard are saved.\n");
    book_choose(book, "plugin/" PLUGIN);
    book_expect(book, "field mode | far\n");
    close_world(world);
}

static void a_save_whose_page_was_left_says_what_it_could_not_save(void) {
    spisor_lock *held = NULL;
    pages_world *world = open_a_held_save("pages-save-left-held", &held);
    page_book *book = &world->book;
    book_fill(book, "setting/depth", "2");
    choose_at_once(book, "save");
    book_escape(book);
    book_wait(book);
    book_expect(book, "status The settings of Orchard: Not saved: How deep, mode. ");
    spisor_unlock(held);
    close_world(world);
}

static void closing_gives_a_save_the_time_of_one_wait(void) {
    spisor_lock *held = NULL;
    pages_world *world = open_a_held_save("pages-save-close", &held);
    choose_at_once(&world->book, "save");
    double started = runtime_now_milliseconds();
    close_pages_of(world);
    CHECK(runtime_now_milliseconds() - started < 8000.0);
    spisor_unlock(held);
    finish_pages_world();
}

static void says_that_a_plugin_s_settings_cannot_be_read(void) {
    pages_world *world = open_world("pages-plugin-unreadable");
    page_book *book = &world->book;
    open_plugin(world);
    book_fill(book, "setting/mode", "far");
    book_choose(book, "save");
    book_expect(book, "status Saved.\n");
    book_escape(book);
    write_in(application_home, "config/" PLUGIN ".json", "{\"mode\": ");
    book_choose(book, "plugin/" PLUGIN);
    book_expect(book, PLUGIN ".json");
    book_expect_not(book, "field ");
    CHECK(!book_has_id(book, "save"));
    close_world(world);
}

static void run_with_the_key(page_book *book, const char *action) {
    book_choose(book, action);
    book_fill(book, "input/endpoint", "near");
    book_fill(book, "input/key", KEY);
    book_choose(book, "run");
    book_wait(book);
}

static void never_shows_a_secret(void) {
    pages_world *world = open_world("pages-secret");
    page_book *book = &world->book;
    open_plugin(world);
    book_fill(book, "setting/token", KEY);
    book_expect(book, "field Token | held | It is saved when you save.\n");
    book_choose(book, "save");
    book_expect(book, "status Saved.\n");
    book_expect(book, "field Token | held | Saved. Left empty, it stays as it is.\n");
    book_fill(book, "setting/token", "");
    book_choose(book, "save");
    book_expect(book, "status Nothing was changed.\n");
    run_with_the_key(book, "action/tell-secret");
    book_expect(book, "status It did not work: ");
    book_expect(book, "refused");
    book_escape(book);
    run_with_the_key(book, "action/crash");
    CHECK(strstr(book->told, KEY) == NULL);
    close_world(world);
}

static void takes_a_secret_out_only_by_a_choice_of_its_own(void) {
    pages_world *world = open_world("pages-take-out");
    page_book *book = &world->book;
    open_plugin(world);
    CHECK(!book_has_id(book, "take-out/token"));
    book_fill(book, "setting/token", KEY);
    book_choose(book, "save");
    book_escape(book);
    book_choose(book, "plugin/" PLUGIN);
    book_expect(book, "field Token | held | Saved. ");
    book_choose(book, "take-out/token");
    book_expect(book, "It is taken out when you save.");
    book_expect(book, "row Keep the stored Token\n");
    book_choose(book, "take-out/token");
    book_expect(book, "row Take the stored Token out\n");
    book_choose(book, "take-out/token");
    book_choose(book, "save");
    book_expect(book, "field Token |  | Not set.\n");
    CHECK(!book_has_id(book, "take-out/token"));
    close_world(world);
}

static void forgets_a_typed_secret_when_its_field_is_emptied(void) {
    pages_world *world = open_world("pages-emptied");
    page_book *book = &world->book;
    open_plugin(world);
    book_fill(book, "setting/token", KEY);
    book_fill(book, "setting/token", "");
    book_expect(book, "field Token |  | Not set.\n");
    book_choose(book, "save");
    book_expect(book, "status Nothing was changed.\n");
    close_world(world);
}

static void says_that_switching_off_drops_what_was_typed(void) {
    pages_world *world = open_world("pages-switch-typed");
    page_book *book = &world->book;
    open_plugin(world);
    book_choose(book, "switch-off");
    book_expect_not(book, "is lost");
    book_choose(book, "no");
    book_fill(book, "setting/depth", "7");
    book_choose(book, "switch-off");
    book_expect(book, "text What you typed and did not save is lost.\n");
    book_choose(book, "no");
    book_expect(book, "field How deep | 7\n");
    close_world(world);
}

static void asks_before_a_plugin_is_switched_off_or_on(void) {
    pages_world *world = open_world("pages-switch");
    page_book *book = &world->book;
    open_plugin(world);
    book_choose(book, "switch-off");
    book_expect(book, "text Switch Orchard off?\n");
    book_expect(book, "row No, leave it on\nrow Yes, switch it off\n");
    book_choose(book, "no");
    book_expect(book, "row Switch off\n");
    book_choose(book, "switch-off");
    book_choose(book, "yes");
    check_text(book_page(book), PLUGIN_PAGE, "the page after the switch");
    book_expect(book, "status It is off.\n");
    book_expect(book, "text It is not on.\n");
    book_escape(book);
    book_expect(book, "| off\n");
    book_choose(book, "plugin/" PLUGIN);
    book_choose(book, "switch-on");
    book_expect(book, "text Switch " PLUGIN " 1.0.0 on?\ntext It wants to access:\n");
    book_expect(book, "told network, connect | what its setting places names | the places it reaches\n");
    book_expect(book, "row No, leave it\nrow Yes, switch it on\n");
    book_choose(book, "no");
    book_expect(book, "text It is not on.\n");
    book_choose(book, "switch-on");
    book_choose(book, "yes");
    book_expect(book, "status It is on.\n");
    book_expect(book, "row Switch off\n");
    close_world(world);
}

#define LISTED_AS "git:0123456789abcdef0123456789abcdef01234567/tool"

/** Installs a plugin that calls itself `tool`, on, and listed as LISTED_AS. */
static void install_under_another_name(void) {
    char rest[300];
    int unfit = 0;
    char *folder = runtime_item_folder(LISTED_AS, &unfit);
    CHECK(folder != NULL);
    cJSON *item = catalog_item(LISTED_AS, "plugin", "1.0.0");
    cJSON *listed = cJSON_AddObjectToObject(cJSON_GetObjectItemCaseSensitive(item, "versions"), "1.0.0");
    cJSON_AddItemToObject(cJSON_AddObjectToObject(listed, "files"), "plugin.json",
                          served_reference("tool", "1.0.0", "plugin.json", "{}", "{}"));
    cJSON_ReplaceItemInObjectCaseSensitive(item, "language", cJSON_CreateString(LANGUAGE));
    mark_installed("bundles", folder, "1.0.0");
    CHECK((size_t)snprintf(rest, sizeof rest, "bundles/%s/1.0.0/plugin.json", folder) < sizeof rest);
    write_in(cache, rest, "{\"id\":\"tool\",\"version\":\"1.0.0\",\"language\":\"" LANGUAGE "\",\"displayName\":\"Tool\","
                          "\"capabilities\":{\"provides\":[],\"consumes\":[]},\"settings\":{\"mode\":{\"type\":\"text\"}},"
                          "\"actions\":{\"greet\":{" CHILD_CALL ",\"label\":\"Greet\"}}}");
    activate(LISTED_AS, "1.0.0");
    write_catalog();
    write_ecosystem_settings("{\"plugins\":{\"" LISTED_AS "\":{\"enabled\":true}}}");
    spisor_memory_release(folder);
}

static void opens_a_plugin_the_catalog_lists_under_another_name(void) {
    static pages_world world;
    page_book *book = &world.book;
    start_pages_world("pages-listed-as");
    install_under_another_name();
    open_pages_of(&world, LOADER);
    book_open(book, PLUGINS_PAGE);
    book_expect(book, "row Tool | 1.0.0 | on\n");
    book_choose(book, "plugin/" LISTED_AS);
    book_expect(book, "title Tool | 1.0.0\n");
    book_fill(book, "setting/mode", "far");
    book_choose(book, "save");
    book_expect(book, "status Saved.\n");
    char *stored = text_in(portable, "plugins/tool/config.json");
    CHECK(stored != NULL && strstr(stored, "far") != NULL);
    spisor_memory_release(stored);
    book_choose(book, "action/greet");
    book_expect(book, "title Greet");
    book_wait(book);
    book_expect(book, "status Done.\n");
    book_escape(book);
    book_choose(book, "switch-off");
    book_expect(book, "text Switch Tool off?\n");
    book_choose(book, "yes");
    book_expect(book, "status It is off.\n");
    CHECK(!is_enabled(LISTED_AS));
    book_choose(book, "switch-on");
    book_choose(book, "yes");
    book_expect(book, "status It is on.\n");
    close_world(&world);
}

static void shows_a_plugin_that_is_missing_whatever_its_name(void) {
    static pages_world world;
    page_book *book = &world.book;
    start_pages_world("pages-named-catalog");
    write_ecosystem_settings("{\"plugins\":{\"catalog\":{\"enabled\":true}}}");
    open_pages_of(&world, LOADER);
    book_open(book, PLUGINS_PAGE);
    book_expect(book, "row catalog |  | not installed | catalog is enabled but not installed; ");
    book_choose(book, "plugin/catalog");
    book_expect_id(book, "install");
    book_expect_id(book, "switch-off");
    close_world(&world);
}

/** Lists id at 1.0.0 and installs it with the manifest given. */
static void install_with_manifest(const char *id, const char *manifest) {
    char rest[128];
    list_plugin(id, "1.0.0", "1.0.0");
    mark_installed("bundles", id, "1.0.0");
    activate(id, "1.0.0");
    snprintf(rest, sizeof rest, "bundles/%s/1.0.0/plugin.json", id);
    write_in(cache, rest, manifest);
}

/** Lets the catalog's item of id state name. */
static void state_name(const char *id, const char *name) {
    cJSON_AddStringToObject(cJSON_GetObjectItemCaseSensitive(catalog_items, id), "displayName", name);
}

#define DOOR_MANIFEST(id) "{\"id\":\"" id "\",\"version\":\"1.0.0\",\"entry\":\"index.js\",\"frontDoor\":{}}"

/** The front doors of another loader are on here too, because the user's settings hold for both. */
static void says_why_each_plugin_that_is_on_does_not_run(void) {
    static pages_world world;
    page_book *book = &world.book;
    start_pages_world("pages-not-running");
    register_facts_in(state, LOADER, "{\"frontDoor\":\"" PLUGIN "\"}");
    install_with_manifest("broken", "{\"id\":");
    install_with_manifest("neighbour", DOOR_MANIFEST("neighbour"));
    install_with_manifest("nameless", DOOR_MANIFEST("nameless"));
    state_name("neighbour", "The Neighbour");
    write_catalog();
    write_ecosystem_settings("{\"plugins\":{\"" PLUGIN "\":{\"enabled\":true},\"missing\":{\"enabled\":true},"
                             "\"broken\":{\"enabled\":true},\"neighbour\":{\"enabled\":true},"
                             "\"nameless\":{\"enabled\":true}}}");
    open_pages_of(&world, LOADER);
    book_open(book, PLUGINS_PAGE);
    book_expect(book, "row Orchard | 1.0.0 | on\n");
    book_expect(book, "row missing |  | not installed | missing is enabled but not installed; ");
    book_expect(book, "row broken | 1.0.0 | damaged | ");
    book_expect(book, "row The Neighbour |  | for another application | neighbour serves another application and ");
    book_expect(book, "row nameless |  | for another application | nameless serves another application and ");
    book_expect_role(book, "plugin/broken", TERMINAL_ROLE_DANGER_TEXT);
    book_expect_role(book, "plugin/neighbour", TERMINAL_ROLE_TEXT_MUTED);
    book_choose(book, "plugin/neighbour");
    book_expect(book, "title The Neighbour");
    book_expect(book, "text neighbour serves another application and runs only in its sessions; ");
    CHECK(book->text_role == TERMINAL_ROLE_TEXT);
    book_expect_id(book, "switch-off");
    close_world(&world);
}

/** It is on, though not for this application, so the page never says that none is. */
static void counts_a_plugin_of_another_application_as_on(void) {
    static pages_world world;
    start_pages_world("pages-neighbour-alone");
    register_facts_in(state, LOADER, "{\"frontDoor\":\"" PLUGIN "\"}");
    install_with_manifest("neighbour", DOOR_MANIFEST("neighbour"));
    write_catalog();
    write_ecosystem_settings("{\"plugins\":{\"neighbour\":{\"enabled\":true}}}");
    open_pages_of(&world, LOADER);
    book_open(&world.book, PLUGINS_PAGE);
    book_expect(&world.book, "row neighbour |  | for another application | ");
    book_expect_not(&world.book, "No plugin is on.");
    close_world(&world);
}

static void runs_an_action_for_this_host_in_its_places(void) {
    pages_world *world = open_world("pages-run");
    page_book *book = &world->book;
    open_plugin(world);
    book_choose(book, "action/greet");
    check_text(book_page(book), ACTION_PAGE("greet"), "the page of the action");
    book_wait(book);
    book_expect(book, "status Done.\n");
    book_expect(book, "told Answer | hello\n");
    cJSON *report = child_report();
    const cJSON *arguments = cJSON_GetObjectItemCaseSensitive(report, "arguments");
    check_text(cJSON_GetStringValue(cJSON_GetArrayItem(arguments, 2)), LOADER, "the host the run is for");
    check_text(cJSON_GetStringValue(cJSON_GetArrayItem(arguments, 5)), "greet", "the action");
    const char *result = cJSON_GetStringValue(cJSON_GetArrayItem(arguments, 7));
    CHECK(result != NULL && strstr(result, "-pages-run") != NULL && strstr(result, "results") != NULL);
    check_text(text_at(report, "mark"), "the caller's environment", "the environment of the run");
    cJSON_Delete(report);
    close_world(world);
}

static void shows_why_an_action_failed(void) {
    pages_world *world = open_world("pages-fail");
    page_book *book = &world->book;
    open_plugin(world);
    book_choose(book, "action/fail");
    book_wait(book);
    book_expect(book, "status It did not work: ");
    book_expect(book, "the fixture's action failed");
    book_expect(book, "row fail\n");
    book_choose(book, "run");
    book_wait(book);
    book_expect(book, "the fixture's action failed");
    book_escape(book);
    book_choose(book, "action/garbage");
    book_wait(book);
    book_expect(book, "the result the action's run wrote could not be read as JSON");
    close_world(world);
}

static void asks_what_an_action_still_wants(void) {
    pages_world *world = open_world("pages-ask");
    page_book *book = &world->book;
    open_plugin(world);
    book_choose(book, "action/ask-place");
    CHECK(!book_has_id(book, "input/tags"));
    book_choose(book, "run");
    book_expect(book, "this is still empty");
    book_fill(book, "input/name", "ulm");
    book_choose(book, "run");
    book_wait(book);
    book_expect(book, "text which?\n");
    CHECK(!book_has_id(book, "input/name"));
    book_fill(book, "input/tags", "river, old");
    book_choose(book, "run");
    book_wait(book);
    book_expect(book, "status Done.\n");
    cJSON *report = child_report();
    const cJSON *arguments = cJSON_GetObjectItemCaseSensitive(report, "arguments");
    const char *input = cJSON_GetStringValue(cJSON_GetArrayItem(arguments, 6));
    CHECK(input != NULL && strstr(input, "\"ulm\"") != NULL && strstr(input, "[\"river\",\"old\"]") != NULL);
    cJSON_Delete(report);
    close_world(world);
}

static void asks_before_an_action_reaches_more(void) {
    pages_world *world = open_world("pages-reach");
    page_book *book = &world->book;
    open_plugin(world);
    book_choose(book, "action/add-place");
    book_fill(book, "input/name", "ulm");
    book_fill(book, "input/url", "https://ulm.test");
    book_choose(book, "run");
    check_text(book_page(book), AGREE_PAGE("add-place"), "the page of the question");
    book_expect(book, "Orchard may then reach ");
    book_expect(book, "ulm.test");
    book_expect(book, "row No, leave it\nrow Yes, Add a place\n");
    book_choose(book, "no");
    check_text(book_page(book), ACTION_PAGE("add-place"), "the page after no");
    book_expect(book, "field name | ulm\n");
    book_choose(book, "run");
    book_escape(book);
    book_expect(book, "field name | ulm\n");
    CHECK(!exists_in(scratch, "report.json"));
    book_choose(book, "run");
    book_choose(book, "yes");
    book_wait(book);
    book_expect(book, "status Done.\n");
    CHECK(exists_in(scratch, "report.json"));
    close_world(world);
}

static void asks_an_action_s_own_question_each_time(void) {
    pages_world *world = open_world("pages-confirm");
    page_book *book = &world->book;
    open_plugin(world);
    book_choose(book, "action/forget");
    book_expect(book, "text Forget everything?\nheading \nrow No, leave it\nrow Yes, Forget all\n");
    CHECK(!exists_in(scratch, "report.json"));
    book_choose(book, "no");
    check_text(book_page(book), PLUGIN_PAGE, "the page after no");
    book_choose(book, "action/forget");
    book_choose(book, "yes");
    book_wait(book);
    book_expect(book, "status Done.\n");
    book_escape(book);
    book_choose(book, "action/forget");
    book_expect(book, "text Forget everything?\n");
    close_world(world);
}

static void a_yes_is_for_one_run_alone(void) {
    pages_world *world = open_world("pages-confirm-again");
    page_book *book = &world->book;
    open_plugin(world);
    book_choose(book, "action/fail-with-reason");
    book_fill(book, "input/name", "ulm");
    book_choose(book, "run");
    book_choose(book, "yes");
    book_wait(book);
    book_expect(book, "the plugin said why");
    book_choose(book, "run");
    check_text(book_page(book), AGREE_PAGE("fail-with-reason"), "the page before a second run");
    close_world(world);
}

static void a_yes_lasts_for_the_questions_its_run_asks_and_no_longer(void) {
    pages_world *world = open_world("pages-confirm-asked");
    page_book *book = &world->book;
    open_plugin(world);
    book_choose(book, "action/ask-twice");
    book_choose(book, "yes");
    book_wait(book);
    book_expect(book, "text which?\n");
    book_fill(book, "input/tags", "fail");
    book_choose(book, "run");
    check_text(book_page(book), ACTION_PAGE("ask-twice"), "the page while its question is answered");
    book_wait(book);
    book_expect(book, "asked and failed");
    book_choose(book, "run");
    check_text(book_page(book), AGREE_PAGE("ask-twice"), "the page before it runs anew");
    close_world(world);
}

static void starts_nothing_on_a_page_opened_by_name(void) {
    pages_world *world = open_world("pages-by-name");
    page_book *book = &world->book;
    book_open(book, ACTION_PAGE("greet"));
    book_expect(book, "row Greet\n");
    book_expect_not(book, "Working");
    book_end(book);
    book_open(book, AGREE_PAGE("forget"));
    CHECK(book->open_count == 0);
    book_open(book, PREFIX "plugin/nobody");
    CHECK(book->open_count == 0);
    book_open(book, PREFIX "elsewhere");
    CHECK(book->open_count == 0);
    CHECK(!exists_in(scratch, "report.json"));
    close_world(world);
}

static void start_hanging(pages_world *world) {
    open_plugin(world);
    book_choose(&world->book, "action/hang");
    book_expect(&world->book, "status Working...\n");
    book_expect_id(&world->book, "stop");
}

static void stops_a_hung_action_and_all_it_started(void) {
    pages_world *world = open_world("pages-stop");
    page_book *book = &world->book;
    start_hanging(world);
    wait_until_it_hangs();
    book_choose(book, "stop");
    book_wait(book);
    book_expect(book, "status Stopped before it finished.\n");
    book_expect(book, "row hang\n");
    expect_nothing_hangs(STOPPED_AT_ONCE_MILLISECONDS);
    close_world(world);
}

static void stops_an_action_that_has_not_started_yet(void) {
    pages_world *world = open_world("pages-stop-first");
    page_book *book = &world->book;
    start_hanging(world);
    book_choose(book, "stop");
    book_wait(book);
    book_expect(book, "status Stopped before it finished.\n");
    expect_nothing_hangs(STOPPED_AT_ONCE_MILLISECONDS);
    close_world(world);
}

#if !defined(_WIN32)
static volatile sig_atomic_t is_signal_taken;

static void take_the_signal(int number) {
    (void)number;
    is_signal_taken = 1;
}

/** So a program that waits for the user's Ctrl+C is the one it wakes, though a page has something running. */
static void a_signal_is_left_to_the_program_while_an_action_runs(void) {
    struct sigaction action = {.sa_handler = take_the_signal};
    struct sigaction before;
    sigset_t held;
    sigset_t pending;
    pages_world *world = open_world("pages-signal");
    start_hanging(world);
    wait_until_it_hangs();
    sigemptyset(&held);
    sigaddset(&held, SIGUSR1);
    CHECK(sigaction(SIGUSR1, &action, &before) == 0 && pthread_sigmask(SIG_BLOCK, &held, NULL) == 0);
    CHECK(kill(getpid(), SIGUSR1) == 0);
    runtime_pause_milliseconds(200);
    CHECK(!is_signal_taken && sigpending(&pending) == 0 && sigismember(&pending, SIGUSR1) == 1);
    pthread_sigmask(SIG_UNBLOCK, &held, NULL);
    sigaction(SIGUSR1, &before, NULL);
    close_world(world);
}
#endif

static void leaving_an_action_s_page_stops_its_run(void) {
    pages_world *world = open_world("pages-leave");
    page_book *book = &world->book;
    start_hanging(world);
    wait_until_it_hangs();
    book_escape(book);
    check_text(book_page(book), PLUGIN_PAGE, "the page below");
    expect_nothing_hangs(STOPPED_AT_ONCE_MILLISECONDS);
    close_world(world);
}

static void closing_waits_for_every_run_it_stops(void) {
    pages_world *world = open_world("pages-close");
    start_hanging(world);
    wait_until_it_hangs();
    close_pages_of(world);
    expect_nothing_hangs(0);
    CHECK(results_left() == 0);
    finish_pages_world();
}

static void closing_waits_for_a_run_that_has_not_started_yet(void) {
    pages_world *world = open_world("pages-close-first");
    start_hanging(world);
    close_pages_of(world);
    expect_nothing_hangs(0);
    CHECK(results_left() == 0);
    finish_pages_world();
}

/** Holds the lock of the settings the places stand in. */
static spisor_lock *hold_the_places(void) {
    spisor_lock *held = NULL;
    char *folder = runtime_joined(portable, "access");
    char *path = runtime_joined(folder, ".settings.lock");
    CHECK(spisor_make_directories(folder) == SPISOR_OK && spisor_lock_file(path, &held) == SPISOR_OK);
    spisor_memory_release(path);
    spisor_memory_release(folder);
    return held;
}

static void add_a_place_with(pages_world *world, const char *action) {
    page_book *book = &world->book;
    open_plugin(world);
    book_choose(book, action);
    book_fill(book, "input/name", "ulm");
    book_fill(book, "input/url", "https://ulm.test");
    book_choose(book, "run");
    book_choose(book, "yes");
    book_expect(book, "status Working...\n");
}

static void closing_does_not_wait_for_an_action_that_waits(void) {
    pages_world *world = open_world("pages-close-held");
    spisor_lock *held = hold_the_places();
    add_a_place_with(world, "action/add-place");
    runtime_pause_milliseconds(500);
    double started = runtime_now_milliseconds();
    close_pages_of(world);
    CHECK(runtime_now_milliseconds() - started < 3000.0);
    spisor_unlock(held);
    CHECK(!exists_in(portable, "access/" PLUGIN ".json"));
    finish_pages_world();
}

static void says_what_a_stopped_action_could_not_take_back(void) {
    pages_world *world = open_world("pages-kept");
    page_book *book = &world->book;
    add_a_place_with(world, "action/hang-place");
    wait_until_it_hangs();
    spisor_lock *held = hold_the_places();
    book_choose(book, "stop");
    book_expect(book, "status Stopping...\n");
    book_wait(book);
    book_expect(book, "status Stopped before it finished. But what it added to the setting places stays there, since the "
                      "settings folder is locked by another program; take it out of that setting yourself\n");
    spisor_unlock(held);
    expect_nothing_hangs(STOPPED_AT_ONCE_MILLISECONDS);
    close_world(world);
}

#define KEPT                                                                                                        \
    "what it added to the setting places stays there, since the settings folder is locked by another program; "      \
    "take it out of that setting yourself"
#define KEPT_NEWS "status An action of Orchard has ended, but " KEPT "\n"

/** Has an action that added a place hang, and holds the settings that place would be taken out of. */
static spisor_lock *hang_and_hold_the_places(pages_world *world) {
    add_a_place_with(world, "action/hang-place");
    wait_until_it_hangs();
    return hold_the_places();
}

static void what_stayed_after_an_action_is_told_though_its_page_was_left(void) {
    pages_world *world = open_world("pages-kept-left");
    page_book *book = &world->book;
    spisor_lock *held = hang_and_hold_the_places(world);
    book_escape(book);
    check_text(book_page(book), PLUGIN_PAGE, "the page below");
    book_wait(book);
    book_expect(book, KEPT_NEWS);
    spisor_unlock(held);
    book_escape(book);
    book_open(book, PLUGINS_PAGE);
    book_expect_not(book, "status ");
    close_pages_of(world);
    expect_told_anew(world, NULL);
    close_world(world);
}

static int is_noted_as_begun(const void *unused) {
    (void)unused;
    return hung_process("child") > 0;
}

static void what_stayed_after_a_failed_action_is_told_though_its_page_was_left(void) {
    pages_world *world = open_world("pages-kept-failed");
    page_book *book = &world->book;
    add_a_place_with(world, "action/late-garbage-place");
    CHECK(wait_until(is_noted_as_begun, NULL, PATIENCE_MILLISECONDS));
    spisor_lock *held = hold_the_places();
    write_in(pids, "go", "");
    runtime_pause_milliseconds(2500);
    book_escape(book);
    book_wait(book);
    book_expect(book, KEPT_NEWS);
    spisor_unlock(held);
    close_world(world);
}

static void what_stayed_after_an_action_is_told_once_when_the_pages_are_opened_again(void) {
    static pages_world other;
    pages_world *world = open_world("pages-kept-closed");
    spisor_lock *held = hang_and_hold_the_places(world);
    close_pages_of(world);
    spisor_unlock(held);
    CHECK(strstr(kept_untold(), "places") != NULL);
    CHECK(strstr(kept_untold(), "ulm") == NULL);
    open_pages_of(&other, LOADER);
    expect_told_anew(world, KEPT_NEWS);
    check_text(kept_untold(), "", "what is left to tell");
    book_open(&other.book, PLUGINS_PAGE);
    book_expect_not(&other.book, "status ");
    book_end(&other.book);
    close_pages_of(&other);
    book_end(&world->book);
    close_pages_of(world);
    expect_told_anew(world, NULL);
    close_world(world);
}

static void what_nobody_saw_is_told_by_the_pages_after(void) {
    pages_world *world = open_world("pages-kept-unseen");
    spisor_lock *held = hang_and_hold_the_places(world);
    close_pages_of(world);
    spisor_unlock(held);
    open_pages_of(world, LOADER);
    close_pages_of(world);
    expect_told_anew(world, KEPT_NEWS);
    close_world(world);
}

static void what_a_newer_version_left_to_tell_is_let_be(void) {
    static const char newer[] = "{\"format\":2,\"news\":[{\"text\":\"later\",\"role\":5}]}";
    pages_world *world = open_world("pages-kept-newer");
    write_in(state, "hosts/" LOADER "/untold/1.json", newer);
    book_open(&world->book, PLUGINS_PAGE);
    book_expect_not(&world->book, "status ");
    check_text(kept_untold(), newer, "what the newer version left");
    close_world(world);
}

static void nothing_is_left_to_tell_of_a_host_that_was_removed(void) {
    pages_world *world = open_world("pages-kept-removed");
    spisor_lock *held = hang_and_hold_the_places(world);
    char *registration = runtime_joined(state, "hosts/" LOADER ".json");
    char *folder = runtime_joined(state, "hosts/" LOADER);
    CHECK(runtime_remove_tree(registration) == SPISOR_OK && runtime_remove_tree(folder) == SPISOR_OK);
    close_pages_of(world);
    spisor_unlock(held);
    CHECK(runtime_probe_entry(folder) == RUNTIME_ENTRY_MISSING);
    spisor_memory_release(folder);
    spisor_memory_release(registration);
    finish_pages_world();
}

static void a_save_that_closing_gave_up_is_told_when_the_pages_are_opened_again(void) {
    spisor_lock *held = NULL;
    pages_world *world = open_a_held_save("pages-save-given-up", &held);
    book_fill(&world->book, "setting/depth", "471147");
    book_fill(&world->book, "setting/token", KEY);
    choose_at_once(&world->book, "save");
    close_pages_of(world);
    spisor_unlock(held);
    CHECK(strstr(kept_untold(), "How deep") != NULL);
    CHECK(strstr(kept_untold(), "471147") == NULL && strstr(kept_untold(), KEY) == NULL);
    expect_told_anew(world, "status The settings of Orchard: Not saved: How deep, mode");
    book_open(&world->book, PLUGIN_PAGE);
    book_expect_not(&world->book, "status ");
    close_world(world);
}

static page_book *a_page_of_one_s_own(void) {
    static page_book book;
    book_start(&book);
    return &book;
}

static void a_program_asks_on_a_page_of_its_own(void) {
    page_book *book = a_page_of_one_s_own();
    const uint32_t size = (uint32_t)sizeof(runtime_pages_note);
    runtime_pages_note notes[] = {{size, "tar -x orchard.tar", TERMINAL_ROLE_ACCENT_TEXT},
                                  {size, "It is not undone.", TERMINAL_ROLE_WARNING_TEXT}};
    runtime_pages_question question = SPISOR_INIT(runtime_pages_question);
    question.title = "Install";
    question.question = "Run this command?";
    question.notes = notes;
    question.note_count = 2;
    CHECK(pages_service()->ask(NULL, &book->writer, &question, NULL) == SPISOR_OK);
    CHECK(pages_service()->offer_answers(NULL, &book->writer, "leave it", "run it", NULL) == SPISOR_OK);
    check_text(book->sheet,
               "title Install\ntext Run this command?\ntext tar -x orchard.tar\ntext It is not undone.\n"
               "heading \nrow No, leave it\nrow Yes, run it\n",
               "the page that asks");
    book_expect_keys(book, "no", "enter leave it");
    book_expect_keys(book, "yes", "enter run it");
}

/** A note as a later version may have it. */
typedef struct longer_note {
    runtime_pages_note note;
    const char *later;
} longer_note;

static void a_note_of_a_later_version_is_found_by_its_size(void) {
    page_book *book = a_page_of_one_s_own();
    const uint32_t size = (uint32_t)sizeof(longer_note);
    const longer_note notes[] = {{{size, "First.", TERMINAL_ROLE_TEXT}, "more"}, {{size, "Second.", TERMINAL_ROLE_TEXT}, "more"}};
    runtime_pages_question question = SPISOR_INIT(runtime_pages_question);
    question.question = "Run this command?";
    question.notes = &notes[0].note;
    question.note_count = 2;
    CHECK(pages_service()->ask(NULL, &book->writer, &question, NULL) == SPISOR_OK);
    check_text(book->sheet, "title Are you sure?\ntext Run this command?\ntext First.\ntext Second.\n", "the page that asks");
}

static void a_question_without_a_title_asks_whether_one_is_sure(void) {
    page_book *book = a_page_of_one_s_own();
    runtime_pages_question question = SPISOR_INIT(runtime_pages_question);
    question.question = "Drop the harvest?";
    question.role = TERMINAL_ROLE_DANGER_TEXT;
    CHECK(pages_service()->ask(NULL, &book->writer, &question, NULL) == SPISOR_OK);
    check_text(book->sheet, "title Are you sure?\ntext Drop the harvest?\n", "the page that asks");
}

static void expect_answer(const char *row, const char *key, uint32_t expected) {
    uint32_t answer = 99;
    CHECK(pages_service()->read_answer(NULL, row, key, &answer) == SPISOR_OK);
    if (answer != expected) {
        fprintf(stderr, "`%s` on `%s` is read as %u\n", key, row, answer);
        check_failures++;
    }
}

static void only_enter_on_an_answer_is_one(void) {
    expect_answer("yes", "enter", RUNTIME_PAGES_ANSWER_YES);
    expect_answer("no", "enter", RUNTIME_PAGES_ANSWER_NO);
    expect_answer("yes", "y", RUNTIME_PAGES_ANSWER_NONE);
    expect_answer("no", "n", RUNTIME_PAGES_ANSWER_NONE);
    expect_answer("yesterday", "enter", RUNTIME_PAGES_ANSWER_NONE);
}

static void expect_refused(spisor_status status, spisor_refusal *refusal, const char *says) {
    CHECK(status == SPISOR_MALFORMED && refusal->detail != NULL && strstr(refusal->detail, says) != NULL);
    pages_service()->release_refusal(NULL, refusal);
}

static void refuses_a_question_out_of_shape(void) {
    page_book *book = a_page_of_one_s_own();
    const runtime_pages_definition *service = pages_service();
    runtime_pages_question question = SPISOR_INIT(runtime_pages_question);
    const uint32_t size = (uint32_t)sizeof(runtime_pages_note);
    runtime_pages_note empty = {size, NULL, TERMINAL_ROLE_TEXT};
    runtime_pages_note unsized[] = {{size, "First.", TERMINAL_ROLE_TEXT}, {0, "Second.", TERMINAL_ROLE_TEXT}};
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    uint32_t answer = 0;
    expect_refused(service->ask(NULL, &book->writer, NULL, &refusal), &refusal, "short");
    expect_refused(service->ask(NULL, &book->writer, &question, &refusal), &refusal, "question");
    question.question = "Run this command?";
    expect_refused(service->ask(NULL, NULL, &question, &refusal), &refusal, "writer");
    question.note_count = 1;
    expect_refused(service->ask(NULL, &book->writer, &question, &refusal), &refusal, "notes");
    question.notes = &empty;
    expect_refused(service->ask(NULL, &book->writer, &question, &refusal), &refusal, "text");
    question.notes = &unsized[1];
    expect_refused(service->ask(NULL, &book->writer, &question, &refusal), &refusal, "short");
    question.notes = unsized;
    question.note_count = 2;
    expect_refused(service->ask(NULL, &book->writer, &question, &refusal), &refusal, "short");
    question.note_count = 0;
    question.size = 4;
    expect_refused(service->ask(NULL, &book->writer, &question, &refusal), &refusal, "short");
    expect_refused(service->offer_answers(NULL, NULL, "leave it", "run it", &refusal), &refusal, "writer");
    expect_refused(service->offer_answers(NULL, &book->writer, NULL, "run it", &refusal), &refusal, "no");
    expect_refused(service->offer_answers(NULL, &book->writer, "leave it", NULL, &refusal), &refusal, "yes");
    CHECK(service->read_answer(NULL, NULL, "enter", &answer) == SPISOR_MALFORMED);
    CHECK(service->read_answer(NULL, "yes", NULL, &answer) == SPISOR_MALFORMED);
    CHECK(service->read_answer(NULL, "yes", "enter", NULL) == SPISOR_MALFORMED);
    check_text(book->sheet, "", "the page after a refusal");
}

static void refuse_open(const runtime_pages_open_argument *argument, const char *says) {
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    runtime_pages_handle *pages = NULL;
    const terminal_program *program = NULL;
    CHECK(pages_service()->open(NULL, argument, &pages, &program, &refusal) == SPISOR_MALFORMED);
    CHECK(pages == NULL && program == NULL && refusal.detail != NULL && strstr(refusal.detail, says) != NULL);
    pages_service()->release_refusal(NULL, &refusal);
}

static void refuses_an_argument_out_of_shape(void) {
    static page_book book;
    start_pages_world("pages-shape");
    book_start(&book);
    runtime_pages_open_argument argument = pages_argument(&book);
    argument.writer = NULL;
    refuse_open(&argument, "writer");
    argument = pages_argument(&book);
    argument.prefix = NULL;
    refuse_open(&argument, "prefix");
    argument = pages_argument(&book);
    argument.host_id = "no/host";
    refuse_open(&argument, "host");
    argument = pages_argument(&book);
    argument.size = 4;
    refuse_open(&argument, "pages");
    pages_service()->close(NULL, NULL);
    finish_pages_world();
}

int main(void) {
    lists_what_is_on_missing_off_and_on_offer();
    says_when_no_plugin_is_on();
    never_calls_unreadable_settings_nothing_chosen();
    shows_the_reason_for_a_host_that_is_not_registered();
    shows_a_plugin_s_settings_and_actions();
    saves_all_but_the_refused_field_and_names_it();
    says_who_holds_what_it_cannot_save();
    each_field_of_a_save_waits_for_itself();
    a_save_is_stopped_on_its_page();
    a_save_goes_on_when_its_page_is_left();
    a_save_whose_page_was_left_says_what_it_could_not_save();
    closing_gives_a_save_the_time_of_one_wait();
    says_that_a_plugin_s_settings_cannot_be_read();
    never_shows_a_secret();
    takes_a_secret_out_only_by_a_choice_of_its_own();
    forgets_a_typed_secret_when_its_field_is_emptied();
    says_that_switching_off_drops_what_was_typed();
    asks_before_a_plugin_is_switched_off_or_on();
    opens_a_plugin_the_catalog_lists_under_another_name();
    shows_a_plugin_that_is_missing_whatever_its_name();
    says_why_each_plugin_that_is_on_does_not_run();
    counts_a_plugin_of_another_application_as_on();
    runs_an_action_for_this_host_in_its_places();
    shows_why_an_action_failed();
    asks_what_an_action_still_wants();
    asks_before_an_action_reaches_more();
    asks_an_action_s_own_question_each_time();
    a_yes_is_for_one_run_alone();
    a_yes_lasts_for_the_questions_its_run_asks_and_no_longer();
    starts_nothing_on_a_page_opened_by_name();
    stops_a_hung_action_and_all_it_started();
    stops_an_action_that_has_not_started_yet();
#if !defined(_WIN32)
    a_signal_is_left_to_the_program_while_an_action_runs();
#endif
    leaving_an_action_s_page_stops_its_run();
    closing_waits_for_every_run_it_stops();
    closing_waits_for_a_run_that_has_not_started_yet();
    closing_does_not_wait_for_an_action_that_waits();
    says_what_a_stopped_action_could_not_take_back();
    what_stayed_after_an_action_is_told_though_its_page_was_left();
    what_stayed_after_a_failed_action_is_told_though_its_page_was_left();
    what_stayed_after_an_action_is_told_once_when_the_pages_are_opened_again();
    what_nobody_saw_is_told_by_the_pages_after();
    what_a_newer_version_left_to_tell_is_let_be();
    nothing_is_left_to_tell_of_a_host_that_was_removed();
    a_save_that_closing_gave_up_is_told_when_the_pages_are_opened_again();
    refuses_an_argument_out_of_shape();
    a_program_asks_on_a_page_of_its_own();
    a_note_of_a_later_version_is_found_by_its_size();
    a_question_without_a_title_asks_whether_one_is_sure();
    only_enter_on_an_answer_is_one();
    refuses_a_question_out_of_shape();
    return check_summary("pages_test");
}
