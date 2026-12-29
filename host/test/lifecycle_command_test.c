#include "host_fixture.h"
#include "failure_parts.h"
#include "recorded_hints.h"
#include "tree_snapshot.h"
#include "text_copy.h"

#include "cli/output.h"

static int run_command(host_world *world, program *run, const char *const *arguments) {
    return world_run(world, run, arguments, NULL);
}

static int lists_host(const cJSON *status, const char *id) {
    const cJSON *row;
    cJSON_ArrayForEach(row, cJSON_GetObjectItemCaseSensitive(status, "hosts")) {
        if (strcmp(text_at(cJSON_GetObjectItemCaseSensitive(row, "registration"), "id"), id) == 0) {
            return 1;
        }
    }
    return 0;
}

static void reports_every_registered_host_and_what_the_cache_holds(void) {
    host_world world;
    install_launch_world(&world, "lifecycle", "status", 0);
    program run;
    const char *arguments[] = {"status", NULL};
    CHECK(run_command(&world, &run, arguments) == 0);
    cJSON *status = parsed(run.out);
    CHECK(lists_host(status, "spisor-host") && lists_host(status, LOADER_ID) && lists_host(status, BACKGROUND_ID));
    expect_json(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(status, "installed"),
                                                                                   "bundles"),
                                                 LOADER_ID),
                "[\"1.0.0\"]", "installed loader");
    expect_json(cJSON_GetObjectItemCaseSensitive(status, "damaged"), "[]", "nothing damaged");
    program misused;
    const char *extra[] = {"status", "now", NULL};
    CHECK(run_command(&world, &misused, extra) == 2);
    cJSON_Delete(status);
    program_free(&misused);
    program_free(&run);
    finish_world(&world);
}

static void checks_every_host_for_updates_and_updates_an_application_through_its_recorded_method(void) {
    host_world world;
    start_world_at(&world, "lifecycle", "update");
    list_launch_catalog(&world, "[]", 0);
    const char *choice[] = {"--application", APPLICATION_ID "=fake", NULL};
    CHECK(world_install(&world, choice, NULL) == 0);
    list_loader(&world.base, LOADER_ID, "1.1.0", application_json(APPLICATION_ID, APPLICATION_ID, "{\"fake\": \"fixture-pkg\"}"),
                "[]", 0, "[\"" BACKGROUND_ID "\"]");
    write_catalog(&world.base);
    program run;
    const char *arguments[] = {"update", NULL};
    CHECK(run_command(&world, &run, arguments) == 0);
    cJSON *summary = parsed(run.out);
    const cJSON *checks = cJSON_GetObjectItemCaseSensitive(summary, "checks");
    CHECK(cJSON_HasObjectItem(checks, "spisor-host") && cJSON_HasObjectItem(checks, LOADER_ID) &&
          cJSON_HasObjectItem(checks, BACKGROUND_ID));
    CHECK(exists_in(world.base.cache, "bundles/" LOADER_ID "/1.1.0"));
    check_text(text_at(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(summary, "applications"), LOADER_ID),
                       "version"),
               "2.0.0", "the application updated through fake");
    expect_json(cJSON_GetObjectItemCaseSensitive(summary, "refused"), "[]", "nothing refused");
    cJSON *registration = registration_in(&world, LOADER_ID);
    check_text(text_at(registration, "version"), "1.1.0", "the loader registered at the newer version");
    cJSON_Delete(registration);
    cJSON *set = recorded_set(world.base.cache);
    check_text(cJSON_GetStringValue(value_at(set, "items/" LOADER_ID "/version")), "1.1.0", "and in use at it");
    cJSON_Delete(set);
    cJSON_Delete(summary);
    program_free(&run);
    finish_world(&world);
}

/** Whether one line of text holds each part, in their order. */
static int has_line_with(const char *text, const char *first, const char *second, const char *third) {
    const char *parts[3] = {first, second, third};
    for (const char *line = text; line != NULL && *line != 0; line = strchr(line, '\n')) {
        line += *line == '\n';
        const char *end = strchr(line, '\n');
        const char *at = line;
        int held = 0;
        while (held < 3 && at != NULL && (at = strstr(at, parts[held])) != NULL && (end == NULL || at < end)) {
            at += strlen(parts[held++]);
        }
        if (held == 3) {
            return 1;
        }
    }
    return 0;
}

/** Runs status, with one argument unless it is NULL, with standard output taken for a terminal that shows no colour. */
static int run_status_for_a_person(host_world *world, program *run, const char *argument) {
    const char *arguments[] = {"status", argument, NULL};
    world->terminal_attached = 1;
    world->terminal = "dumb";
    return run_command(world, run, arguments);
}

static void a_person_gets_tables_of_the_status_and_json_when_asked_for(void) {
    host_world world;
    install_launch_world(&world, "lifecycle", "status-person", 0);
    program run;
    CHECK(run_status_for_a_person(&world, &run, NULL) == 0);
    CHECK(has_line_with(run.out, "Host", "Version", "State"));
    CHECK(has_line_with(run.out, LOADER_ID, "1.0.0", "ok"));
    CHECK(has_line_with(run.out, "Installed", "Kind", "Version"));
    CHECK(has_line_with(run.out, "runtime", "library", "0.1.0"));
    CHECK(strchr(run.out, '{') == NULL);
    program asked;
    CHECK(run_status_for_a_person(&world, &asked, "--json") == 0);
    cJSON *status = parsed(asked.out);
    CHECK(lists_host(status, LOADER_ID));
    program piped;
    world.terminal_attached = 0;
    const char *arguments[] = {"status", NULL};
    CHECK(run_command(&world, &piped, arguments) == 0);
    check_text(piped.out, asked.out, "the same JSON without a terminal");
    cJSON_Delete(status);
    program_free(&piped);
    program_free(&asked);
    program_free(&run);
    finish_world(&world);
}

static void a_damaged_item_is_marked_and_refused_in_both_forms(void) {
    host_world world;
    install_launch_world(&world, "lifecycle", "status-damaged", 0);
    write_in(world.base.cache, "bundles/" LOADER_ID "/1.0.0/host.json", "damaged");
    program shown;
    CHECK(run_status_for_a_person(&world, &shown, NULL) == 1);
    CHECK(has_line_with(shown.out, LOADER_ID, "1.0.0", "damaged"));
    expect_contains(shown.err, "fix: ", "with the fix");
    program json;
    CHECK(run_status_for_a_person(&world, &json, "--json") == 1);
    check_text(json.err, shown.err, "the same refusal");
    program_free(&json);
    program_free(&shown);
    finish_world(&world);
}

#define ENTRY_APPLICATION "sample"

static cJSON *application_with_entry(void) {
    return application_with_hook_entry(ENTRY_APPLICATION, APPLICATION_ID, "{\"fake\": \"fixture-pkg\"}");
}

static void a_misspelt_command_prints_neither_itself_nor_the_secret_after_it(void) {
    host_world world;
    start_world_at(&world, "lifecycle", "misspelt");
    program run;
    const char *arguments[] = {"acton", LOADER_ID, "hush-hush", NULL};
    CHECK(run_command(&world, &run, arguments) == CLI_EXIT_MISUSED);
    expect_contains(run.err, "there is no such command", "says so");
    expect_contains(run.err, "usage: spisor-host", "and what there is");
    CHECK(strstr(run.err, "acton") == NULL && strstr(run.err, "hush") == NULL && run.out[0] == 0);
    program_free(&run);
    finish_world(&world);
}

/** The application of the loader's version before: its entry also has a command, and a hook on it. */
static cJSON *application_with_command(void) {
    cJSON *application = application_with_entry();
    cJSON *entry = cJSON_GetObjectItemCaseSensitive(application, "entry");
    cJSON *files = cJSON_GetObjectItemCaseSensitive(entry, "files");
    cJSON *hooks = cJSON_GetObjectItemCaseSensitive(
        cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(files, 0), "json"), "hooks");
    cJSON_AddItemToObject(hooks, "CommandTyped", parsed("[{\"matcher\": \"spisor:show\"}]"));
    cJSON_AddItemToArray(cJSON_GetObjectItemCaseSensitive(entry, "directories"),
                         cJSON_CreateString("{{entryRoot}}/commands"));
    cJSON_AddItemToArray(files, parsed("{\"path\": \"{{entryRoot}}/commands/show.md\", \"text\": \"Show it\"}"));
    return application;
}

static void list_loader_at(host_world *world, const char *version, cJSON *application) {
    list_loader(&world->base, LOADER_ID, version, application, "[]", 0, "[\"" BACKGROUND_ID "\"]");
    write_catalog(&world->base);
}

static void an_update_leaves_neither_the_command_nor_the_hook_the_loader_no_longer_has(void) {
    static const char command[] = "entries/" LOADER_ID "/commands/show.md";
    static const char hooks[] = "entries/" LOADER_ID "/hooks/hooks.json";
    host_world world;
    start_world_at(&world, "lifecycle", "shrunk-entry");
    list_launch_catalog(&world, "[]", 0);
    cJSON_DeleteItemFromObjectCaseSensitive(catalog_item(&world.base, LOADER_ID, "host", "native", "1.0.0"), "application");
    list_loader_at(&world, "1.0.0", application_with_command());
    char *homes = runtime_joined(world.base.user, "homes");
    CHECK(spisor_make_directories(homes) == SPISOR_OK);
    spisor_memory_release(homes);
    const char *choice[] = {"--application", ENTRY_APPLICATION "=fake", NULL};
    CHECK(world_install(&world, choice, NULL) == 0);
    char *before = text_in(world.base.state, hooks);
    CHECK(exists_in(world.base.state, command) && before != NULL && strstr(before, "CommandTyped") != NULL);
    spisor_memory_release(before);
    cJSON_DeleteItemFromObjectCaseSensitive(catalog_item(&world.base, LOADER_ID, "host", "native", "1.1.0"), "application");
    list_loader_at(&world, "1.1.0", application_with_entry());
    program run;
    const char *arguments[] = {"update", NULL};
    CHECK(run_command(&world, &run, arguments) == 0);
    CHECK(!exists_in(world.base.state, "entries/" LOADER_ID "/commands"));
    char *after = text_in(world.base.state, hooks);
    CHECK(after != NULL && strstr(after, "session-start") != NULL && strstr(after, "CommandTyped") == NULL);
    spisor_memory_release(after);
    program_free(&run);
    finish_world(&world);
}

static void removes_a_host_its_registration_and_its_references_and_sweeps_what_nothing_needs(void) {
    host_world world;
    install_launch_world(&world, "lifecycle", "remove", 0);
    program run;
    const char *arguments[] = {"remove", LOADER_ID, NULL};
    CHECK(run_command(&world, &run, arguments) == 0);
    cJSON *summary = parsed(run.out);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(summary, "removed"), "forgotten")));
    cJSON *registration = registration_in(&world, LOADER_ID);
    CHECK(registration == NULL);
    CHECK(!exists_in(world.base.state, "bundles/" LOADER_ID ".json"));
    CHECK(cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(summary, "swept"), "removed")));
    program misused;
    const char *none[] = {"remove", NULL};
    CHECK(run_command(&world, &misused, none) == 2);
    expect_contains(misused.err, "remove needs exactly one host id", "misused");
    program_free(&misused);
    cJSON_Delete(registration);
    cJSON_Delete(summary);
    program_free(&run);
    finish_world(&world);
}

static void strip_marker_sizes(const host_world *world, const char *rest) {
    cJSON *marker = json_in(world->base.cache, rest);
    CHECK(cJSON_HasObjectItem(marker, "sizes"));
    cJSON_DeleteItemFromObjectCaseSensitive(marker, "sizes");
    char *text = cJSON_PrintUnformatted(marker);
    write_in(world->base.cache, rest, text);
    cJSON_free(text);
    cJSON_Delete(marker);
}

/** A marker from before sizes were recorded: status reports it as damaged with its fix, and update installs it again. */
static void reports_a_marker_that_records_no_sizes_and_update_repairs_it(void) {
    host_world world;
    install_launch_world(&world, "lifecycle", "no-sizes", 0);
    strip_marker_sizes(&world, "bundles/" LOADER_ID "/1.0.0/.stored.json");
    program status;
    const char *status_arguments[] = {"status", NULL};
    CHECK(run_command(&world, &status, status_arguments) == 1);
    cJSON *answer = parsed(status.out);
    const cJSON *first = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(answer, "damaged"), 0);
    check_text(text_at(first, "id"), LOADER_ID, "the loader is damaged");
    expect_contains(status.err, "records no size for", "names what is missing");
    expect_contains(status.err, "fix: install the version again", "with the reinstall fix");
    program update;
    const char *update_arguments[] = {"update", NULL};
    CHECK(run_command(&world, &update, update_arguments) == 0);
    cJSON *marker = json_in(world.base.cache, "bundles/" LOADER_ID "/1.0.0/.stored.json");
    CHECK(cJSON_HasObjectItem(marker, "sizes"));
    program again;
    CHECK(run_command(&world, &again, status_arguments) == 0);
    cJSON_Delete(marker);
    cJSON_Delete(answer);
    program_free(&again);
    program_free(&update);
    program_free(&status);
    finish_world(&world);
}

/** Gives host id's registration a home settings.all refuses, so reading its settings is refused. */
static void break_home_of(const host_world *world, const char *id) {
    char rest[256];
    snprintf(rest, sizeof rest, "hosts/%s.json", id);
    cJSON *registration = json_in(world->base.state, rest);
    CHECK(registration != NULL);
    cJSON_ReplaceItemInObjectCaseSensitive(registration, "home", cJSON_CreateString("relative-home"));
    char *text = cJSON_PrintUnformatted(registration);
    write_in(world->base.state, rest, text);
    cJSON_free(text);
    cJSON_Delete(registration);
}

/** An update registers every host again, so it is what mends a registration or an install that was stopped. */
static void mends_a_registration_whose_home_is_none(void) {
    host_world world;
    install_launch_world(&world, "lifecycle", "broken-homes", 0);
    break_home_of(&world, LOADER_ID);
    break_home_of(&world, "spisor-host");
    program run;
    const char *arguments[] = {"update", NULL};
    CHECK(run_command(&world, &run, arguments) == 0);
    cJSON *summary = parsed(run.out);
    const cJSON *checks = cJSON_GetObjectItemCaseSensitive(summary, "checks");
    CHECK(cJSON_HasObjectItem(checks, "spisor-host") && cJSON_HasObjectItem(checks, LOADER_ID));
    expect_json(cJSON_GetObjectItemCaseSensitive(summary, "refused"), "[]", "nothing refused");
    cJSON *registration = registration_in(&world, LOADER_ID);
    CHECK(text_at(registration, "home") != NULL && strcmp(text_at(registration, "home"), "relative-home") != 0);
    cJSON_Delete(registration);
    cJSON_Delete(summary);
    program_free(&run);
    finish_world(&world);
}

static void delete_catalog_of(const host_world *world) {
    CHECK(runtime_remove_tree(world->base.catalog) == SPISOR_OK);
}

static void expect_loader_in_use(const host_world *world, const char *version) {
    cJSON *set = recorded_set(world->base.cache);
    check_text(cJSON_GetStringValue(value_at(set, "items/" LOADER_ID "/version")), version, "the loader in use");
    cJSON_Delete(set);
}

static void an_update_needs_no_folder_a_release_was_installed_from(void) {
    host_world world;
    install_launch_world(&world, "lifecycle", "gone-folder", 0);
    delete_catalog_of(&world);
    program run;
    const char *arguments[] = {"update", NULL};
    CHECK(run_command(&world, &run, arguments) == 0);
    expect_contains(run.err, "note: ", "says it as a note");
    expect_contains(run.err, "catalog.json is gone", "which folder is gone");
    expect_contains(run.err, "install --catalog", "how to name another one");
    expect_loader_in_use(&world, "1.0.0");
    program_free(&run);
    finish_world(&world);
}

/** Lists the launch ecosystem in a folder of its own, its loader at version. */
static void list_release_in(host_world *world, const char *folder, const char *version) {
    spisor_memory_release(world->base.catalog);
    world->base.catalog = runtime_joined(world->base.root, folder);
    cJSON_Delete(world->base.items);
    world->base.items = cJSON_CreateObject();
    list_launch_catalog(world, "[]", 0);
    list_loader_at(world, version, application_json(APPLICATION_ID, APPLICATION_ID, "{\"fake\": \"fixture-pkg\"}"));
}

static void an_update_does_not_go_back_to_an_older_release_whose_folder_still_stands(void) {
    host_world world;
    install_launch_world(&world, "lifecycle", "older-folder", 0);
    list_release_in(&world, "newer", "1.1.0");
    CHECK(world_install(&world, NULL, world.bin) == 0);
    expect_loader_in_use(&world, "1.1.0");
    delete_catalog_of(&world);
    program run;
    const char *arguments[] = {"update", NULL};
    CHECK(run_command(&world, &run, arguments) == 0);
    expect_loader_in_use(&world, "1.1.0");
    program_free(&run);
    finish_world(&world);
}

/** Installs the loader at 1.0.0 from one folder and at 1.1.0 from another, both recorded and both still there. */
static void install_two_releases(host_world *world, const char *label) {
    install_launch_world(world, "lifecycle", label, 0);
    list_release_in(world, "newer", "1.1.0");
    CHECK(world_install(world, NULL, world->bin) == 0);
    expect_loader_in_use(world, "1.1.0");
}

/** Runs an update that cannot read its catalog, which says so, exits 1 and leaves the loader at version; its words. */
static char *expect_update_stays_at(host_world *world, const char *version, const char *said) {
    program run;
    const char *arguments[] = {"update", NULL};
    CHECK(run_command(world, &run, arguments) == 1);
    char *told = spisor_memory_allocate(strlen(run.out) + strlen(run.err) + 1);
    strcat(strcpy(told, run.out), run.err);
    expect_contains(told, said, "what is wrong with the catalog");
    expect_loader_in_use(world, version);
    program_free(&run);
    return told;
}

static char *expect_update_stays(host_world *world, const char *said) {
    return expect_update_stays_at(world, "1.1.0", said);
}

/** Follows told to the settings file it names, which has to hold the source at index it says to take out. */
static void expect_named_in_settings(const char *told, const char *index) {
    static const char BEFORE[] = " out of catalog.sources in ";
    cJSON *source = cJSON_CreateObject();
    cJSON_AddStringToObject(source, "kind", "local");
    cJSON_AddStringToObject(source, "path", index);
    char *entry = cJSON_PrintUnformatted(source);
    expect_contains(told, entry, "what to take out");
    const char *named = strstr(told, BEFORE);
    const char *end = named == NULL ? NULL : strstr(named, ", then run ");
    CHECK(end != NULL);
    if (end != NULL) {
        char *file = spisor_copy_text(named + strlen(BEFORE));
        file[end - named - strlen(BEFORE)] = 0;
        cJSON *settings = read_json_file(file);
        const cJSON *listed;
        int is_listed = 0;
        cJSON_ArrayForEach(listed, value_at(settings, "catalog/sources")) {
            is_listed = is_listed || cJSON_Compare(listed, source, 1);
        }
        CHECK(is_listed);
        cJSON_Delete(settings);
        spisor_memory_release(file);
    }
    cJSON_free(entry);
    cJSON_Delete(source);
}

static void an_update_does_not_go_back_when_the_newest_index_is_cut(void) {
    host_world world;
    install_two_releases(&world, "newest-cut");
    char *index = index_path_of(&world.base);
    write_file(index, "{");
    char *told = expect_update_stays(&world, "served an index the host refuses");
    expect_contains(told, ", so what it listed last still stands", "what an update goes by instead");
    spisor_memory_release(told);
    spisor_memory_release(index);
    finish_world(&world);
}

static void an_update_does_not_go_back_when_the_newest_index_cannot_be_read(void) {
    host_world world;
    install_two_releases(&world, "newest-unreadable");
    char *index = index_path_of(&world.base);
    CHECK(runtime_remove_file_entry(index) == RUNTIME_ENTRY_DONE);
    write_in(index, "inside", "");
    spisor_memory_release(
        expect_update_stays(&world, "the file could not be read, so what it listed last still stands"));
    spisor_memory_release(index);
    finish_world(&world);
}

/** Deletes the folder world installed from last and every index kept, then expects an update to name what to take out. */
static void expect_way_out_named(host_world *world, const char *version, const char *said) {
    char *kept = runtime_joined(world->base.cache, "catalog");
    char *index = index_path_of(&world->base);
    CHECK(runtime_remove_tree(kept) == SPISOR_OK);
    delete_catalog_of(world);
    char *told = expect_update_stays_at(world, version, said);
    expect_named_in_settings(told, index);
    spisor_memory_release(told);
    spisor_memory_release(index);
    spisor_memory_release(kept);
}

static void an_update_switches_nothing_while_a_recorded_source_yields_nothing(void) {
    host_world world;
    install_two_releases(&world, "newest-never-kept");
    expect_way_out_named(&world, "1.1.0",
                         "a recorded catalog source yields no catalog, so nothing is switched: ");
    finish_world(&world);
}

static void an_update_names_the_way_out_when_the_only_recorded_source_yields_nothing(void) {
    host_world world;
    install_launch_world(&world, "lifecycle", "only-never-kept", 0);
    CHECK(world_install(&world, NULL, world.bin) == 0);
    expect_way_out_named(&world, "1.0.0", "no catalog source yields a catalog, so nothing can be installed: ");
    finish_world(&world);
}

static void an_update_still_fails_when_a_missing_item_cannot_be_fetched_from_the_gone_folder(void) {
    host_world world;
    install_launch_world(&world, "lifecycle", "gone-and-missing", 0);
    char *stored = runtime_joined(world.base.cache, "bundles/" LOADER_ID "/1.0.0");
    CHECK(runtime_remove_tree(stored) == SPISOR_OK);
    spisor_memory_release(stored);
    delete_catalog_of(&world);
    program run;
    const char *arguments[] = {"update", NULL};
    CHECK(run_command(&world, &run, arguments) == 1);
    expect_contains(run.out, "\"id\": \"" LOADER_ID "\"", "names the item");
    program_free(&run);
    finish_world(&world);
}

typedef struct written_tree {
    const char *root;
    char *bytes;
    size_t length;
} written_tree;

static written_tree written_under(const char *root) {
    written_tree tree = {root, NULL, 0};
    tree.bytes = tree_snapshot_sized(root, NULL, &tree.length);
    return tree;
}

static void expect_nothing_written_since(written_tree *before) {
    written_tree now = written_under(before->root);
    CHECK(now.length == before->length && memcmp(now.bytes, before->bytes, now.length) == 0);
    spisor_memory_release(now.bytes);
    spisor_memory_release(before->bytes);
}

static void an_install_from_a_folder_that_is_gone_writes_nothing(void) {
    host_world world;
    install_launch_world(&world, "lifecycle", "install-from-gone", 0);
    char *index = index_path_of(&world.base);
    delete_catalog_of(&world);
    list_release_in(&world, "newer", "1.1.0");
    CHECK(world_install(&world, NULL, world.bin) == 0);
    CHECK(exists_in(world.base.cache, "bundles/" LOADER_ID "/1.1.0"));
    written_tree cache = written_under(world.base.cache);
    written_tree state = written_under(world.base.state);
    written_tree portable = written_under(world.base.portable);
    program run;
    const char *arguments[] = {"install", "--catalog", index, NULL};
    CHECK(run_command(&world, &run, arguments) == 1);
    expect_contains(run.err, index, "names the index that is not there");
    check_text(run.out, "", "no report of an install");
    expect_nothing_written_since(&cache);
    expect_nothing_written_since(&state);
    expect_nothing_written_since(&portable);
    expect_loader_in_use(&world, "1.1.0");
    program_free(&run);
    spisor_memory_release(index);
    finish_world(&world);
}

int main(int count, char **arguments) {
    failure_part part = failure_part_named(&count, arguments, 4);
    user_path_guard guard;
    guard_user_path(&guard);
    if (runs_in_part(part, 1)) {
        a_misspelt_command_prints_neither_itself_nor_the_secret_after_it();
        reports_every_registered_host_and_what_the_cache_holds();
        a_person_gets_tables_of_the_status_and_json_when_asked_for();
        a_damaged_item_is_marked_and_refused_in_both_forms();
    }
    if (runs_in_part(part, 2)) {
        checks_every_host_for_updates_and_updates_an_application_through_its_recorded_method();
        an_update_leaves_neither_the_command_nor_the_hook_the_loader_no_longer_has();
        removes_a_host_its_registration_and_its_references_and_sweeps_what_nothing_needs();
        reports_a_marker_that_records_no_sizes_and_update_repairs_it();
        mends_a_registration_whose_home_is_none();
    }
    if (runs_in_part(part, 3)) {
        an_update_needs_no_folder_a_release_was_installed_from();
        an_update_still_fails_when_a_missing_item_cannot_be_fetched_from_the_gone_folder();
        an_install_from_a_folder_that_is_gone_writes_nothing();
        an_update_switches_nothing_while_a_recorded_source_yields_nothing();
        an_update_names_the_way_out_when_the_only_recorded_source_yields_nothing();
    }
    if (runs_in_part(part, 4)) {
        an_update_does_not_go_back_to_an_older_release_whose_folder_still_stands();
        an_update_does_not_go_back_when_the_newest_index_is_cut();
        an_update_does_not_go_back_when_the_newest_index_cannot_be_read();
    }
    expect_user_path_unchanged(&guard);
    return check_summary("lifecycle_command_test");
}
