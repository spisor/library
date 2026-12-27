#include "native_host_fixture.h"
#include "old_starter.h"

#include "active_set.h"
#include "recorded_hints.h"

/**
 * @file
 * An install stores a native host with the plugins, the libraries and the pages its host.json names, and the set in
 * use says which version of each library its program loads. Only a host the user chose, or one in use, is taken.
 */

#define ANSWERED 5
#define SET_FILE "hosts/spisor-host.json"

static void start_quill_world(host_world *world, const char *label) {
    start_world_at(world, "native-host", label);
    expect_scratch_places(world);
    list_native_world(&world->base);
    list_quill(&world->base, "1.0.0");
    write_catalog(&world->base);
}

/** Runs install over the catalog with the NULL-ended extra arguments; its exit code. */
static int run_install(host_world *world, program *run, const char *const *extra) {
    char *index = index_path_of(&world->base);
    const char *arguments[16] = {"install", "--catalog", index};
    for (size_t count = 3; *extra != NULL && count < 15; extra++) {
        arguments[count++] = *extra;
    }
    int code = world_run(world, run, arguments, NULL);
    spisor_memory_release(index);
    return code;
}

static void expect_install(host_world *world, int code, const char *const *extra, const char *said, const char *label) {
    program run;
    int answered = run_install(world, &run, extra);
    if (answered != code) {
        fprintf(stderr, "%s: install answered %d: %s\n%s\n", label, answered, run.out, run.err);
        check_failures++;
    }
    if (said != NULL) {
        expect_contains(run.err, said, label);
    }
    program_free(&run);
}

static void install_quill(host_world *world) {
    const char *chosen[] = {"--host", QUILL_ID, NULL};
    expect_install(world, 0, chosen, NULL, "with the host chosen");
}

static void install_nothing_chosen(host_world *world) {
    const char *nothing[] = {NULL};
    expect_install(world, 0, nothing, NULL, "with no host chosen");
}

static void expect_in_use(const host_world *world, const char *id, const char *version) {
    cJSON *set = recorded_set(world->base.cache);
    check_text(runtime_active_version(set, id), version, id);
    cJSON_Delete(set);
}

static void expect_not_in_use(const host_world *world, const char *id) {
    cJSON *set = recorded_set(world->base.cache);
    if (runtime_active_version(set, id) != NULL) {
        fprintf(stderr, "%s is in use at %s\n", id, runtime_active_version(set, id));
        check_failures++;
    }
    cJSON_Delete(set);
}

/** Expects the record to name for Quill's host each of the libraries, and the folder it is loaded from, and no more. */
static void expect_libraries(const host_world *world, const char *const *libraries, const char *label) {
    cJSON *hint = recorded_hint(world->base.cache, QUILL_ID);
    const cJSON *recorded = cJSON_GetObjectItemCaseSensitive(hint, "libraries");
    int count = 0;
    for (; libraries[count] != NULL; count++) {
        const cJSON *library = cJSON_GetObjectItemCaseSensitive(recorded, libraries[count]);
        const char *directory = text_at(library, "directory");
        char *folder = directory == NULL ? NULL : runtime_joined(directory, ".");
        CHECK(folder != NULL && runtime_probe_entry(folder) == RUNTIME_ENTRY_DIRECTORY);
        expect_contains(directory, libraries[count], label);
        spisor_memory_release(folder);
    }
    if (cJSON_GetArraySize(recorded) != count) {
        fprintf(stderr, "%s: %d libraries recorded, not %d\n", label, cJSON_GetArraySize(recorded), count);
        check_failures++;
    }
    cJSON_Delete(hint);
}

static void expect_quill_starts(host_world *world, const char *tag) {
    program run;
    const char *arguments[] = {QUILL_ID, tag, "5", NULL};
    release_application(world, tag);
    int code = run_starter(world, &run, arguments);
    if (code != ANSWERED) {
        fprintf(stderr, "%s: the host answered %d: %s\n", tag, code, run.err);
        check_failures++;
    }
    program_free(&run);
}

static void stores_what_a_chosen_host_names_and_records_its_libraries(void) {
    static const char *const LIBRARIES[] = {"runtime", QUILL_LIBRARY, QUILL_PAGES, NULL};
    host_world world;
    start_quill_world(&world, "chosen");
    install_quill(&world);
    expect_in_use(&world, QUILL_ID, "1.0.0");
    expect_in_use(&world, QUILL_FRONT_DOOR, "1.0.0");
    expect_in_use(&world, QUILL_PLUGIN, "1.0.0");
    expect_in_use(&world, QUILL_LIBRARY, "1.0.0");
    expect_in_use(&world, QUILL_PAGES, "1.0.0");
    expect_in_use(&world, "fixture-one-host", "1.0.0");
    expect_libraries(&world, LIBRARIES, "Quill's libraries");
    program status;
    const char *asked[] = {"status", NULL};
    CHECK(world_run(&world, &status, asked, NULL) == 0);
    expect_contains(status.out, QUILL_LABEL, "status names what the host says it is called");
    program_free(&status);
    expect_quill_starts(&world, "started");
    finish_world(&world);
}

static void leaves_out_a_host_nobody_chose_and_names_the_flag_for_it(void) {
    const char *nothing[] = {NULL};
    host_world world;
    start_quill_world(&world, "left-out");
    program run;
    CHECK(run_install(&world, &run, nothing) == 0);
    expect_contains(run.err, "Quill is not installed", "what was left out");
    expect_contains(run.err, "--host " QUILL_ID, "how it is installed");
    cJSON *report = parsed(run.out);
    expect_json(value_at(report, "offeredHosts"), "[{\"id\": \"" QUILL_ID "\", \"label\": \"Quill\"}]", "the report");
    cJSON_Delete(report);
    expect_in_use(&world, "spisor-host", "1.0.0");
    expect_not_in_use(&world, QUILL_ID);
    expect_not_in_use(&world, QUILL_FRONT_DOOR);
    expect_not_in_use(&world, QUILL_LIBRARY);
    CHECK(!exists_in(world.base.cache, "bundles/" QUILL_ID "/1.0.0/host.json"));
    program_free(&run);
    finish_world(&world);
}

static void build_quill_elsewhere(host_world *world, const char *version) {
    cJSON *platforms = cJSON_GetObjectItemCaseSensitive(listed_version(&world->base, QUILL_ID, version), "platforms");
    cJSON *files = cJSON_DetachItemFromObjectCaseSensitive(platforms, runtime_platform_key());
    cJSON_AddItemToObject(platforms, "aix-ppc64", files);
    write_catalog(&world->base);
}

static void offers_no_host_that_has_no_build_for_this_platform(void) {
    const char *nothing[] = {NULL};
    host_world world;
    start_quill_world(&world, "elsewhere");
    build_quill_elsewhere(&world, "1.0.0");
    program run;
    CHECK(run_install(&world, &run, nothing) == 0);
    check_text(run.err, "", "nothing offered");
    program_free(&run);
    finish_world(&world);
}

static void takes_a_host_in_use_along_without_the_flag(void) {
    const char *nothing[] = {NULL};
    host_world world;
    start_quill_world(&world, "in-use");
    install_quill(&world);
    list_quill(&world.base, "1.1.0");
    write_catalog(&world.base);
    program run;
    CHECK(run_install(&world, &run, nothing) == 0);
    CHECK(strstr(run.err, "Quill is not installed") == NULL);
    expect_in_use(&world, QUILL_ID, "1.1.0");
    expect_quill_starts(&world, "newer");
    cJSON *registration = registration_in(&world, QUILL_ID);
    CHECK(registration == NULL);
    cJSON_Delete(registration);
    program_free(&run);
    list_quill(&world.base, "1.2.0");
    write_catalog(&world.base);
    const char *update[] = {"update", NULL};
    CHECK(world_run(&world, &run, update, NULL) == 0);
    expect_in_use(&world, QUILL_ID, "1.2.0");
    program_free(&run);
    finish_world(&world);
}

static void update_names_no_host_that_was_left_out(void) {
    host_world world;
    start_quill_world(&world, "update");
    install_nothing_chosen(&world);
    program run;
    const char *update[] = {"update", NULL};
    CHECK(world_run(&world, &run, update, NULL) == 0);
    CHECK(strstr(run.err, "Quill") == NULL && strstr(run.out, "Quill") == NULL);
    expect_not_in_use(&world, QUILL_ID);
    program_free(&run);
    finish_world(&world);
}

/** Expects install with Quill's host chosen to end with 1, saying said in its report, and to leave the set as it is. */
static void expect_set_kept(host_world *world, const char *said, const char *label) {
    const char *chosen[] = {"--host", QUILL_ID, NULL};
    char *before = text_in(world->base.cache, SET_FILE);
    program run;
    CHECK(run_install(world, &run, chosen) == 1);
    expect_contains(run.out, said, label);
    char *after = text_in(world->base.cache, SET_FILE);
    check_text(after, before, label);
    spisor_memory_release(after);
    spisor_memory_release(before);
    program_free(&run);
}

static void a_plugin_no_catalog_lists_refuses_the_host_and_keeps_the_set(void) {
    host_world world;
    start_quill_world(&world, "unlisted-plugin");
    install_nothing_chosen(&world);
    cJSON_DeleteItemFromObjectCaseSensitive(world.base.items, QUILL_PLUGIN);
    write_catalog(&world.base);
    expect_set_kept(&world, "cannot run without the plugin " QUILL_PLUGIN ", which no catalog lists", "the plugin");
    finish_world(&world);
}

static void a_library_no_catalog_lists_refuses_the_host_and_keeps_the_set(void) {
    host_world world;
    start_quill_world(&world, "unlisted-library");
    install_nothing_chosen(&world);
    cJSON_DeleteItemFromObjectCaseSensitive(world.base.items, QUILL_LIBRARY);
    write_catalog(&world.base);
    expect_set_kept(&world, "no catalog source lists a library " QUILL_LIBRARY, "the library");
    finish_world(&world);
}

static void a_library_of_another_form_is_never_put_beside_the_host(void) {
    host_world world;
    start_quill_world(&world, "form");
    install_nothing_chosen(&world);
    state_library_form(cJSON_GetObjectItemCaseSensitive(world.base.items, QUILL_LIBRARY),
                       listed_version(&world.base, QUILL_LIBRARY, "1.0.0"), RUNTIME_LIBRARY_FORM + 1);
    write_catalog(&world.base);
    expect_set_kept(&world, QUILL_ID " 1.0.0 cannot load " QUILL_LIBRARY " 1.0.0", "the library");
    finish_world(&world);
}

static void a_host_with_a_wrong_manifest_is_refused_and_keeps_the_set(void) {
    host_world world;
    start_quill_world(&world, "manifest");
    install_nothing_chosen(&world);
    list_native_host(&world.base, QUILL_ID, "1.0.1", QUILL_LABEL, "\"colour\": \"blue\"");
    write_catalog(&world.base);
    expect_set_kept(&world, "names colour, which no native host has", "the member");
    finish_world(&world);
}

/** Expects the first install of all to refuse Quill's host, saying said, and one without it to end well after that. */
static void expect_first_install_without_the_host(host_world *world, const char *said, const char *label) {
    const char *chosen[] = {"--host", QUILL_ID, NULL};
    write_catalog(&world->base);
    program run;
    CHECK(run_install(world, &run, chosen) == 1);
    expect_contains(run.out, said, label);
    expect_in_use(world, "spisor-host", "1.0.0");
    expect_not_in_use(world, QUILL_ID);
    CHECK(!has_hint(world->base.cache, QUILL_ID));
    install_nothing_chosen(world);
    expect_not_in_use(world, QUILL_ID);
    program_free(&run);
    finish_world(world);
}

static void a_host_refused_by_the_first_install_never_comes_into_use(void) {
    host_world world;
    start_quill_world(&world, "first-plugin");
    cJSON_DeleteItemFromObjectCaseSensitive(world.base.items, QUILL_PLUGIN);
    expect_first_install_without_the_host(&world, "cannot run without the plugin " QUILL_PLUGIN, "the plugin");
    start_quill_world(&world, "first-manifest");
    list_native_host(&world.base, QUILL_ID, "1.0.1", QUILL_LABEL, "\"colour\": \"blue\"");
    expect_first_install_without_the_host(&world, "names colour, which no native host has", "the manifest");
    start_quill_world(&world, "first-library");
    cJSON_DeleteItemFromObjectCaseSensitive(world.base.items, QUILL_LIBRARY);
    expect_first_install_without_the_host(&world, "no catalog source lists a library " QUILL_LIBRARY, "the library");
}

static void refuses_a_host_no_catalog_lists_before_anything_is_in_use(void) {
    const char *unknown[] = {"--host", "other-loader", NULL};
    const char *no_choice[] = {"--host", "spisor-host", NULL};
    host_world world;
    start_quill_world(&world, "unknown-host");
    expect_install(&world, 2, unknown, "the host other-loader", "an id no catalog lists");
    expect_install(&world, 2, unknown, QUILL_ID, "the hosts there are");
    expect_install(&world, 2, no_choice, "the host spisor-host", "a host nobody chooses");
    CHECK(!exists_in(world.base.cache, SET_FILE));
    finish_world(&world);
}

static void refuses_to_take_a_command_no_host_has_before_anything_is_in_use(void) {
    const char *unknown[] = {"--host", QUILL_ID, "--take-command", "feather", NULL};
    const char *known[] = {"--host", QUILL_ID, "--take-command", "quill", NULL};
    host_world world;
    start_quill_world(&world, "take-command");
    expect_install(&world, 2, unknown, "feather, which nothing in the catalog asks for; the commands are quill",
                   "an unknown name");
    CHECK(!exists_in(world.base.cache, SET_FILE));
    expect_install(&world, 0, known, NULL, "a name the host has");
    expect_in_use(&world, QUILL_ID, "1.0.0");
    finish_world(&world);
}

static void offers_a_host_by_the_build_of_the_version_it_is_pinned_to(void) {
    const char *nothing[] = {NULL};
    host_world world;
    start_quill_world(&world, "pinned");
    list_quill(&world.base, "1.1.0");
    build_quill_elsewhere(&world, "1.1.0");
    set_portable(&world.base, "plugins." QUILL_ID ".pin", cJSON_CreateString("1.0.0"));
    expect_install(&world, 0, nothing, "Quill is not installed", "the pinned version has a build");
    finish_world(&world);
}

static void a_command_is_known_by_the_version_the_host_is_pinned_to(void) {
    const char *pinned[] = {"--host", QUILL_ID, "--take-command", "quill", NULL};
    const char *newest[] = {"--host", QUILL_ID, "--take-command", "feather", NULL};
    host_world world;
    start_quill_world(&world, "pinned-command");
    list_native_host(&world.base, QUILL_ID, "1.1.0", QUILL_LABEL,
                     "\"commands\": [\"feather\"], \"frontDoor\": \"" QUILL_FRONT_DOOR "\"");
    set_portable(&world.base, "plugins." QUILL_ID ".pin", cJSON_CreateString("1.0.0"));
    write_catalog(&world.base);
    expect_install(&world, 2, newest, "feather, which nothing in the catalog asks for", "a name the newest alone has");
    expect_install(&world, 0, pinned, NULL, "a name the pinned one has");
    expect_in_use(&world, QUILL_ID, "1.0.0");
    list_native_host(&world.base, QUILL_ID, "1.2.0", QUILL_LABEL, "\"commands\": [\"feather\"]");
    cJSON *versions = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(world.base.items, QUILL_ID),
                                                       "versions");
    cJSON_DeleteItemFromObjectCaseSensitive(versions, "1.0.0");
    write_catalog(&world.base);
    expect_install(&world, 2, newest, "feather, which nothing in the catalog asks for", "pinned to one listed no more");
    expect_install(&world, 0, pinned, NULL, "a name the one on disk has");
    finish_world(&world);
}

static void a_host_nobody_chose_hides_no_unknown_command(void) {
    const char *unknown[] = {"--take-command", "feather", NULL};
    host_world world;
    start_quill_world(&world, "hidden-build");
    build_quill_elsewhere(&world, "1.0.0");
    expect_install(&world, 2, unknown, "the command feather, which nothing in the catalog asks for", "without a build");
    list_native_host(&world.base, QUILL_ID, "1.0.1", QUILL_LABEL, "\"colour\": \"blue\"");
    write_catalog(&world.base);
    expect_install(&world, 2, unknown, "the command feather, which nothing in the catalog asks for", "a wrong one");
    finish_world(&world);
}

static void choose_interface(const host_world *world, const char *chosen) {
    set_portable(&world->base, "interface", cJSON_CreateString(chosen));
}

static void stores_no_pages_when_the_setting_says_none(void) {
    static const char *const LIBRARIES[] = {"runtime", QUILL_LIBRARY, NULL};
    host_world world;
    start_quill_world(&world, "no-pages");
    choose_interface(&world, "none");
    install_quill(&world);
    expect_in_use(&world, QUILL_ID, "1.0.0");
    expect_not_in_use(&world, QUILL_PAGES);
    expect_libraries(&world, LIBRARIES, "without pages");
    expect_quill_starts(&world, "headless");
    finish_world(&world);
}

static void stores_the_pages_the_setting_names_in_place_of_the_hosts(void) {
    static const char *const LIBRARIES[] = {"runtime", QUILL_LIBRARY, "other-pages", NULL};
    host_world world;
    start_quill_world(&world, "other-pages");
    list_library(&world.base, "other-pages", "1.0.0");
    list_interface(&world.base, "fixture-interface");
    write_catalog(&world.base);
    choose_interface(&world, "other-pages");
    install_quill(&world);
    expect_not_in_use(&world, QUILL_PAGES);
    expect_libraries(&world, LIBRARIES, "with other pages");
    CHECK(!has_hint(world.base.cache, "other-pages"));
    expect_in_use(&world, "fixture-interface", "1.0.0");
    finish_world(&world);
}

static void keeps_the_pages_of_a_host_beside_an_interface_program(void) {
    static const char *const LIBRARIES[] = {"runtime", QUILL_LIBRARY, QUILL_PAGES, NULL};
    host_world world;
    start_quill_world(&world, "program");
    list_interface(&world.base, "fixture-interface");
    write_catalog(&world.base);
    choose_interface(&world, "fixture-interface");
    install_quill(&world);
    expect_in_use(&world, "fixture-interface", "1.0.0");
    expect_libraries(&world, LIBRARIES, "beside the program");
    finish_world(&world);
}

static void a_host_that_names_nothing_is_installed_alone(void) {
    static const char *const LIBRARIES[] = {NULL};
    const char *chosen[] = {"--host", QUILL_ID, NULL};
    host_world world;
    start_world_at(&world, "native-host", "alone");
    expect_scratch_places(&world);
    list_native_world(&world.base);
    list_native_host(&world.base, QUILL_ID, "1.0.0", QUILL_LABEL, "");
    write_catalog(&world.base);
    expect_install(&world, 0, chosen, NULL, "alone");
    expect_libraries(&world, LIBRARIES, "no library");
    expect_quill_starts(&world, "alone");
    finish_world(&world);
}

int main(void) {
    user_path_guard guard;
    guard_user_path(&guard);
    stores_what_a_chosen_host_names_and_records_its_libraries();
    leaves_out_a_host_nobody_chose_and_names_the_flag_for_it();
    offers_no_host_that_has_no_build_for_this_platform();
    takes_a_host_in_use_along_without_the_flag();
    update_names_no_host_that_was_left_out();
    a_plugin_no_catalog_lists_refuses_the_host_and_keeps_the_set();
    a_library_no_catalog_lists_refuses_the_host_and_keeps_the_set();
    a_library_of_another_form_is_never_put_beside_the_host();
    a_host_with_a_wrong_manifest_is_refused_and_keeps_the_set();
    a_host_refused_by_the_first_install_never_comes_into_use();
    refuses_a_host_no_catalog_lists_before_anything_is_in_use();
    refuses_to_take_a_command_no_host_has_before_anything_is_in_use();
    offers_a_host_by_the_build_of_the_version_it_is_pinned_to();
    a_command_is_known_by_the_version_the_host_is_pinned_to();
    a_host_nobody_chose_hides_no_unknown_command();
    stores_no_pages_when_the_setting_says_none();
    stores_the_pages_the_setting_names_in_place_of_the_hosts();
    keeps_the_pages_of_a_host_beside_an_interface_program();
    a_host_that_names_nothing_is_installed_alone();
    expect_user_path_unchanged(&guard);
    return check_summary("native_host_install_test");
}
