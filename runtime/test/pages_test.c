#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "library_form.h"
#include "pages_world.h"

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

static void write_ecosystem_settings(const char *json) {
    write_tree(application_home, "config/settings.json", settings_with(json));
}

static void lists_what_is_on_damaged_off_and_on_offer(void) {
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
    book_expect(book, "row ruined |  | damaged | ruined is enabled but not installed; ");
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
    book_expect(book, "field Token | held | ");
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
    book_expect(book, "text Switch " PLUGIN " on?\ntext It wants to access:\n");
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

#define OFFERED "fresh"
#define OFFERED_ACCESS "[{\"kind\":\"network\",\"mode\":\"connect\",\"target\":\"https://fresh.test\",\"why\":\"to ask it\"}]"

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

static int is_enabled(const char *plugin) {
    char *text = text_in(application_home, "config/settings.json");
    cJSON *settings = parsed(text);
    const cJSON *choice = value_at(settings, "plugins");
    int enabled = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(choice, plugin), "enabled"));
    cJSON_Delete(settings);
    spisor_memory_release(text);
    return enabled;
}

static void asks_what_a_plugin_on_offer_may_access_before_it_is_installed(void) {
    static pages_world world;
    page_book *book = &world.book;
    start_pages_world("pages-install");
    offer_a_plugin("1.2.0", OFFERED_ACCESS);
    open_pages_of(&world, LOADER);
    book_open(book, PREFIX "plugin/" OFFERED);
    book_expect(book, "text It is not installed.\nrow Install and switch on\n");
    book_choose(book, "install");
    book_expect(book, "status Fetching it to see what it wants to access...\n");
    book_wait(book);
    book_expect(book, "text Install fresh and switch it on?\ntext It wants to access:\n");
    book_expect(book, "told network, connect | https://fresh.test | to ask it\n");
    book_expect(book, "row No, leave it\nrow Yes, install it\n");
    book_choose(book, "no");
    book_expect(book, "row Install and switch on\n");
    CHECK(!is_enabled(OFFERED));
    book_choose(book, "install");
    book_wait(book);
    book_escape(book);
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

static void installs_nothing_that_wants_more_than_was_agreed_to(void) {
    static pages_world world;
    page_book *book = &world.book;
    start_pages_world("pages-install-changed");
    offer_a_plugin("1.2.0", OFFERED_ACCESS);
    open_pages_of(&world, LOADER);
    book_open(book, PREFIX "plugin/" OFFERED);
    book_choose(book, "install");
    book_wait(book);
    offer_a_plugin("1.3.0", "[{\"kind\":\"network\",\"mode\":\"connect\",\"target\":\"any\",\"why\":\"to ask all\"}]");
    book_choose(book, "yes");
    book_wait(book);
    book_expect(book, "status what fresh wants to access changed since you were asked");
    CHECK(!is_enabled(OFFERED));
    book_choose(book, "install");
    book_wait(book);
    book_expect(book, "told network, connect | anything | to ask all\n");
    close_world(&world);
}

static void an_install_goes_on_when_its_page_is_left(void) {
    static pages_world world;
    page_book *book = &world.book;
    start_pages_world("pages-install-left");
    offer_a_plugin("1.2.0", OFFERED_ACCESS);
    open_pages_of(&world, LOADER);
    book_open(book, PLUGINS_PAGE);
    book_choose(book, "plugin/" OFFERED);
    book_choose(book, "install");
    book_wait(book);
    book_choose(book, "yes");
    book_escape(book);
    check_text(book_page(book), PLUGINS_PAGE, "the page the user went back to");
    book_wait(book);
    book_expect(book, "row fresh | 1.2.0 | on\n");
    close_world(&world);
}

static void says_why_a_plugin_could_not_be_fetched(void) {
    static pages_world world;
    page_book *book = &world.book;
    start_pages_world("pages-install-failed");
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
    book_expect(book, "row No, leave it\nrow Yes: Add a place\n");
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
    book_expect(book, "text Forget everything?\nrow No, leave it\nrow Yes: Forget all\n");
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
    lists_what_is_on_damaged_off_and_on_offer();
    says_when_no_plugin_is_on();
    never_calls_unreadable_settings_nothing_chosen();
    shows_the_reason_for_a_host_that_is_not_registered();
    shows_a_plugin_s_settings_and_actions();
    saves_all_but_the_refused_field_and_names_it();
    says_that_a_plugin_s_settings_cannot_be_read();
    never_shows_a_secret();
    takes_a_secret_out_only_by_a_choice_of_its_own();
    forgets_a_typed_secret_when_its_field_is_emptied();
    asks_before_a_plugin_is_switched_off_or_on();
    asks_what_a_plugin_on_offer_may_access_before_it_is_installed();
    installs_nothing_that_wants_more_than_was_agreed_to();
    an_install_goes_on_when_its_page_is_left();
    says_why_a_plugin_could_not_be_fetched();
    runs_an_action_for_this_host_in_its_places();
    shows_why_an_action_failed();
    asks_what_an_action_still_wants();
    asks_before_an_action_reaches_more();
    asks_an_action_s_own_question_each_time();
    a_yes_is_for_one_run_alone();
    starts_nothing_on_a_page_opened_by_name();
    stops_a_hung_action_and_all_it_started();
    stops_an_action_that_has_not_started_yet();
    leaving_an_action_s_page_stops_its_run();
    closing_waits_for_every_run_it_stops();
    closing_waits_for_a_run_that_has_not_started_yet();
    refuses_an_argument_out_of_shape();
    return check_summary("pages_test");
}
