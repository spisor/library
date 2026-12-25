#include "install_fixture.h"
#include "spisor/allocation.h"
#include "install_call.h"

#include "boot_stub.h"
#include "hosts.h"
#include "hosts_call.h"
#include "links.h"
#include "install_entries.h"
#include "tree_snapshot.h"
#include "wide_path.h"

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

#define LOADER_ID "entry-loader"
#define ENTRY_TREE                                                                                              \
    "[\".sample-plugin\",\".sample-plugin/marketplace.json\",\".sample-plugin/plugin.json\",\"hooks\"," \
    "\"hooks/hooks.json\"]"

static const char *const MARKETPLACE_ENTRY =
    "{\"runsInProcess\": false,"
    " \"directories\": [\"{{entryRoot}}\", \"{{entryRoot}}/.sample-plugin\", \"{{entryRoot}}/hooks\", \"{{home}}\"],"
    " \"files\": ["
    "{\"path\": \"{{entryRoot}}/.sample-plugin/marketplace.json\", \"json\": {\"name\": \"spisor\", \"owner\": {\"name\": \"spisor\"},"
    " \"description\": \"Starts the spisor host\", \"plugins\": [{\"name\": \"spisor\", \"source\": \".\", \"description\": \"Registers the spisor host each time a session starts\"}]}},"
    "{\"path\": \"{{entryRoot}}/.sample-plugin/plugin.json\", \"json\": {\"name\": \"spisor\", \"description\": \"Registers the spisor host each time a session starts\"}},"
    "{\"path\": \"{{entryRoot}}/hooks/hooks.json\", \"json\": {\"hooks\": {\"SessionStart\": [{\"hooks\": [{\"type\": \"command\","
    " \"command\": \"{{boot}}\", \"args\": [\"{{bootedHost}}\", \"hook\", \"{{loaderId}}\", \"session-start\"], \"timeout\": 30}]}]}}}],"
    " \"settings\": ["
    "{\"file\": \"{{home}}/settings.json\", \"key\": [\"enabledPlugins\", \"spisor@spisor\"], \"value\": true},"
    "{\"file\": \"{{home}}/settings.json\", \"key\": [\"extraKnownMarketplaces\", \"spisor\"],"
    " \"value\": {\"source\": {\"source\": \"directory\", \"path\": \"{{entryRoot}}\"}}}]}";

static const char *const IN_PROCESS_ENTRY =
    "{\"runsInProcess\": true, \"directories\": [\"{{home}}\", \"{{home}}/plugins\"],"
    " \"files\": [{\"path\": \"{{home}}/plugins/spisor-{{loaderId}}.js\","
    " \"text\": \"const HINT = {{json:hint}};\\nconst LOADER_ID = {{json:loaderId}};\\nexport const SpisorHost = `${HINT}`;\\n\"}],"
    " \"settings\": []}";

/** The in-process entry, saying which files a version before it may have left beside it. */
static cJSON *entry_with_earlier_files(void) {
    cJSON *entry = parsed(IN_PROCESS_ENTRY);
    cJSON_AddItemToObject(entry, "earlier",
                          parsed("{\"paths\": [\"{{home}}/plugin/old.js\", \"{{home}}/plugin/gone.js\", "
                                 "\"{{home}}/door\"], \"message\": \"the one before still lies there\", "
                                 "\"fix\": \"move it away\"}"));
    return entry;
}

/** MARKETPLACE_ENTRY as a version before declared it, with a command in a folder of its own and a hook for it. */
static cJSON *entry_with_a_command(void) {
    cJSON *entry = parsed(MARKETPLACE_ENTRY);
    cJSON_AddItemToArray(cJSON_GetObjectItemCaseSensitive(entry, "directories"),
                         cJSON_CreateString("{{entryRoot}}/commands"));
    cJSON *files = cJSON_GetObjectItemCaseSensitive(entry, "files");
    cJSON *hooks = cJSON_GetObjectItemCaseSensitive(
        cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(files, 2), "json"), "hooks");
    cJSON_AddItemToObject(hooks, "CommandTyped", parsed("[{\"matcher\": \"spisor:show\"}]"));
    cJSON_AddItemToArray(files, parsed("{\"path\": \"{{entryRoot}}/commands/show.md\", \"text\": \"Show it\\n\"}"));
    return entry;
}

/** The entry an application in these tests declares, or NULL for one that declares none. */
static cJSON *declared_entry(const char *application) {
    if (strcmp(application, "with-command") == 0) {
        return entry_with_a_command();
    }
    if (strcmp(application, "earlier") == 0) {
        return entry_with_earlier_files();
    }
    if (strcmp(application, "sample") == 0) {
        return parsed(MARKETPLACE_ENTRY);
    }
    return strcmp(application, "inprocess") == 0 ? parsed(IN_PROCESS_ENTRY) : NULL;
}

static const char *const HAND_WRITTEN_SETTINGS =
    "{\n"
    "    \"model\":\"opus\",  \"ratio\": 1.50,\n"
    "    \"hooks\": {\"SessionStart\": [ {\"hooks\": [{\"type\": \"command\", \"command\": \"echo \\u00e9\"}]} ]},\n"
    "    \"enabledPlugins\": {\n"
    "        \"other@market\": true\n"
    "    }\n"
    "}\n";

/** Every name under directory relative to it, joined with /, depth first in name order, as one JSON array. */
static void add_names(cJSON *names, const char *directory, const char *relative) {
    runtime_directory_listing listing;
    if (runtime_list_directory(directory, &listing) != SPISOR_OK) {
        return;
    }
    for (size_t index = 0; index < listing.count; index++) {
        char name[1024];
        snprintf(name, sizeof name, "%s%s%s", relative, relative[0] == 0 ? "" : "/", listing.entries[index].name);
        cJSON_AddItemToArray(names, cJSON_CreateString(name));
        if (listing.entries[index].is_directory) {
            char *child = runtime_joined(directory, listing.entries[index].name);
            add_names(names, child, name);
            spisor_memory_release(child);
        }
    }
    runtime_free_directory_listing(&listing);
}

static void expect_tree(const char *directory, const char *expected_json, const char *label) {
    cJSON *names = cJSON_CreateArray();
    add_names(names, directory, "");
    expect_json(names, expected_json, label);
    cJSON_Delete(names);
}

static char *home_of(const install_base *base, const char *application) {
    char rest[256];
    snprintf(rest, sizeof rest, "homes/%s", application);
    return runtime_joined(base->user, rest);
}

/** Registers the loader of application with home, as install does before writing its entry. */
static void register_loader(const install_base *base, const char *application, const char *home) {
    cJSON *argument = cJSON_CreateObject();
    cJSON_AddItemToObject(argument, "places", places_of(base));
    cJSON *identity = cJSON_AddObjectToObject(argument, "identity");
    cJSON_AddStringToObject(identity, "id", LOADER_ID);
    cJSON_AddStringToObject(identity, "version", "1.0.0");
    cJSON_AddStringToObject(identity, "home", home);
    cJSON_AddStringToObject(cJSON_AddObjectToObject(identity, "application"), "id", application);
    cJSON_AddFalseToObject(identity, "requiresCommand");
    cJSON_AddArrayToObject(identity, "commands");
    cJSON *provenance = cJSON_AddObjectToObject(argument, "provenance");
    cJSON_AddStringToObject(provenance, "method", "catalog");
    cJSON_AddStringToObject(provenance, "version", "1.0.0");
    cJSON_AddStringToObject(provenance, "location", base->cache);
    cJSON_AddStringToObject(provenance, "os", "linux");
    cJSON_AddStringToObject(provenance, "architecture", "x64");
    cJSON_AddStringToObject(provenance, "installedAt", "2026-11-03T00:00:00.000Z");
    cJSON_AddItemToObject(argument, "environment", environment_of(base));
    catalog_answer answer = hosts_call(HOSTS_REGISTER, argument);
    CHECK(answer.status == SPISOR_OK);
    cJSON_Delete(answer.tree);
}

/** install.entry of `application` for the loader at `home`, its front door in `language`, NULL for none. */
static catalog_answer write_entry_in(const install_base *base, const char *application, const char *home,
                                     const char *language) {
    cJSON *argument = cJSON_CreateObject();
    cJSON_AddItemToObject(argument, "places", places_of(base));
    cJSON *loader = cJSON_AddObjectToObject(argument, "loader");
    cJSON_AddStringToObject(loader, "id", LOADER_ID);
    cJSON *described = cJSON_AddObjectToObject(loader, "application");
    cJSON_AddStringToObject(described, "id", application);
    cJSON_AddStringToObject(described, "label", application);
    cJSON *entry = declared_entry(application);
    if (entry != NULL) {
        cJSON_AddItemToObject(described, "entry", entry);
    }
    cJSON_AddStringToObject(loader, "home", home);
    if (language != NULL) {
        cJSON_AddStringToObject(loader, "language", language);
    }
    return install_call(INSTALL_ENTRY, argument);
}

static catalog_answer write_entry(const install_base *base, const char *application, const char *home) {
    return write_entry_in(base, application, home, "typescript");
}

static cJSON *removed(const install_base *base) {
    cJSON *argument = cJSON_CreateObject();
    cJSON_AddItemToObject(argument, "places", places_of(base));
    cJSON_AddStringToObject(argument, "id", LOADER_ID);
    catalog_answer answer = hosts_call(HOSTS_REMOVE, argument);
    CHECK(answer.status == SPISOR_OK);
    return answer.tree;
}

static void expect_clean_remove(const install_base *base, const char *label) {
    cJSON *answer = removed(base);
    expect_json(cJSON_GetObjectItemCaseSensitive(answer, "drifted"), "[]", label);
    cJSON_Delete(answer);
}

static char *entry_root(const install_base *base) {
    char rest[256];
    snprintf(rest, sizeof rest, "entries/%s", LOADER_ID);
    return runtime_joined(base->state, rest);
}

/** "spisor": the marketplace source, as the json-key change writes it into a file indented by four. */
static char *marketplace_member(const char *root) {
    cJSON *path = cJSON_CreateString(root);
    char *quoted = cJSON_PrintUnformatted(path);
    cJSON_Delete(path);
    char *member = spisor_memory_allocate(strlen(quoted) + 256);
    sprintf(member,
            "        \"spisor\": {\n"
            "            \"source\": {\n"
            "                \"source\": \"directory\",\n"
            "                \"path\": %s\n"
            "            }\n"
            "        }\n",
            quoted);
    cJSON_free(quoted);
    return member;
}

static void adds_only_its_two_members_to_a_hand_written_settings_json_and_gives_the_whole_file_back(void) {
    install_base base;
    start_install_base(&base, "entries", "hand-written");
    char *home = home_of(&base, "sample");
    register_loader(&base, "sample", home);
    write_in(home, "settings.json", HAND_WRITTEN_SETTINGS);
    char *before = tree_snapshot(base.user, NULL);
    catalog_answer answer = write_entry(&base, "sample", home);
    CHECK(answer.status == SPISOR_OK && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(answer.tree, "written")));
    cJSON_Delete(answer.tree);
    char *root = entry_root(&base);
    char *member = marketplace_member(root);
    char expected[4096];
    snprintf(expected, sizeof expected,
             "{\n"
             "    \"model\":\"opus\",  \"ratio\": 1.50,\n"
             "    \"hooks\": {\"SessionStart\": [ {\"hooks\": [{\"type\": \"command\", \"command\": \"echo \\u00e9\"}]} ]},\n"
             "    \"enabledPlugins\": {\n"
             "        \"other@market\": true,\n"
             "        \"spisor@spisor\": true\n"
             "    },\n"
             "    \"extraKnownMarketplaces\":{\n"
             "%s"
             "    }\n"
             "}\n",
             member);
    char *written = text_in(home, "settings.json");
    check_text(written, expected, "settings with the entry");
    spisor_memory_release(written);
    expect_clean_remove(&base, "hand-written remove");
    char *after = tree_snapshot(base.user, NULL);
    check_text(after, before, "the user's home byte-identical after remove");
    CHECK(!exists_in(base.state, "entries"));
    spisor_memory_release(after);
    spisor_memory_release(before);
    spisor_memory_release(member);
    spisor_memory_release(root);
    spisor_memory_release(home);
    finish_install_base(&base);
}

static void writes_the_declared_files_with_every_placeholder_filled(void) {
    install_base base;
    start_install_base(&base, "entries", "marketplace");
    char *home = home_of(&base, "sample");
    register_loader(&base, "sample", home);
    CHECK(spisor_make_directories(home) == SPISOR_OK);
    catalog_answer answer = write_entry(&base, "sample", home);
    cJSON_Delete(answer.tree);
    char *root = entry_root(&base);
    expect_tree(root,
                ENTRY_TREE, "marketplace tree");
    cJSON *marketplace = json_in(root, ".sample-plugin/marketplace.json");
    expect_json(cJSON_GetObjectItemCaseSensitive(marketplace, "plugins"),
                "[{\"name\":\"spisor\",\"source\":\".\",\"description\":\"Registers the spisor host each time a session starts\"}]",
                "marketplace plugins");
    CHECK(strcmp(text_at(marketplace, "name"), "spisor") == 0);
    cJSON_Delete(marketplace);
    cJSON *plugin = json_in(root, ".sample-plugin/plugin.json");
    CHECK(plugin != NULL && strcmp(text_at(plugin, "name"), "spisor") == 0);
    cJSON_Delete(plugin);
    char *boot = runtime_boot_stub_path(base.cache);
    cJSON *quoted = cJSON_CreateString(boot);
    char *boot_json = cJSON_PrintUnformatted(quoted);
    char expected[2048];
    snprintf(expected, sizeof expected,
             "{\"hooks\":{\"SessionStart\":[{\"hooks\":[{\"type\":\"command\",\"command\":%s,\"args\":[\"spisor-host\","
             "\"hook\",\"" LOADER_ID "\",\"session-start\"],\"timeout\":30}]}]}}",
             boot_json);
    cJSON *hooks = json_in(root, "hooks/hooks.json");
    expect_json(hooks, expected, "hooks");
    char *hooks_text = text_in(root, "hooks/hooks.json");
    CHECK(hooks_text != NULL && strncmp(hooks_text, "{\n  \"hooks\": {\n", 15) == 0 &&
          hooks_text[strlen(hooks_text) - 1] == '\n');
    spisor_memory_release(hooks_text);
    cJSON_Delete(hooks);
    cJSON_free(boot_json);
    cJSON_Delete(quoted);
    spisor_memory_release(boot);
    spisor_memory_release(root);
    spisor_memory_release(home);
    finish_install_base(&base);
}

static void creates_a_settings_json_that_does_not_exist_and_deletes_it_again(void) {
    install_base base;
    start_install_base(&base, "entries", "creates-settings");
    char *home = home_of(&base, "sample");
    register_loader(&base, "sample", home);
    CHECK(spisor_make_directories(home) == SPISOR_OK);
    catalog_answer answer = write_entry(&base, "sample", home);
    cJSON_Delete(answer.tree);
    char *root = entry_root(&base);
    cJSON *quoted = cJSON_CreateString(root);
    char *root_json = cJSON_PrintUnformatted(quoted);
    char expected[2048];
    snprintf(expected, sizeof expected,
             "{\"enabledPlugins\":{\"spisor@spisor\":true},\"extraKnownMarketplaces\":{\"spisor\":{\"source\":{\"source\":"
             "\"directory\",\"path\":%s}}}}",
             root_json);
    cJSON *settings = json_in(home, "settings.json");
    expect_json(settings, expected, "created settings");
    cJSON_Delete(settings);
    expect_clean_remove(&base, "created remove");
    expect_tree(home, "[]", "home emptied");
    CHECK(spisor_probe_file(home) == SPISOR_FILE_PRESENT);
    cJSON_free(root_json);
    cJSON_Delete(quoted);
    spisor_memory_release(root);
    spisor_memory_release(home);
    finish_install_base(&base);
}

static void creates_an_application_home_that_does_not_exist_and_removes_it_again(void) {
    install_base base;
    start_install_base(&base, "entries", "creates-home");
    char *home = home_of(&base, "sample");
    register_loader(&base, "sample", home);
    char *homes = runtime_joined(base.user, "homes");
    CHECK(spisor_make_directories(homes) == SPISOR_OK);
    catalog_answer answer = write_entry(&base, "sample", home);
    cJSON_Delete(answer.tree);
    CHECK(exists_in(home, "settings.json"));
    expect_clean_remove(&base, "home remove");
    CHECK(spisor_probe_file(home) != SPISOR_FILE_PRESENT);
    spisor_memory_release(homes);
    spisor_memory_release(home);
    finish_install_base(&base);
}

static void records_nothing_more_when_written_twice_and_still_gives_the_file_back(void) {
    install_base base;
    start_install_base(&base, "entries", "twice");
    char *home = home_of(&base, "sample");
    register_loader(&base, "sample", home);
    write_in(home, "settings.json", HAND_WRITTEN_SETTINGS);
    catalog_answer first = write_entry(&base, "sample", home);
    catalog_answer second = write_entry(&base, "sample", home);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(first.tree, "written")) &&
          cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(first.tree, "sequences")) > 0);
    expect_json(second.tree, "{\"written\":true,\"sequences\":[]}", "second write");
    cJSON_Delete(first.tree);
    cJSON_Delete(second.tree);
    cJSON_Delete(removed(&base));
    char *text = text_in(home, "settings.json");
    check_text(text, HAND_WRITTEN_SETTINGS, "file back after two writes");
    spisor_memory_release(text);
    spisor_memory_release(home);
    finish_install_base(&base);
}

static void writes_one_declared_text_file_gone_with_the_directory_it_created(void) {
    install_base base;
    start_install_base(&base, "entries", "inprocess");
    char *home = home_of(&base, "inprocess");
    register_loader(&base, "inprocess", home);
    write_in(home, "sample.json", "{}\n");
    catalog_answer answer = write_entry(&base, "inprocess", home);
    CHECK(answer.status == SPISOR_OK);
    cJSON_Delete(answer.tree);
    expect_tree(home, "[\"plugins\",\"plugins/spisor-" LOADER_ID ".js\",\"sample.json\"]", "inprocess tree");
    char *source = text_in(home, "plugins/spisor-" LOADER_ID ".js");
    char *hint = runtime_joined(base.cache, "hosts/spisor-host.json");
    cJSON *quoted = cJSON_CreateString(hint);
    char *hint_json = cJSON_PrintUnformatted(quoted);
    char line[2048];
    snprintf(line, sizeof line, "const HINT = %s;\n", hint_json);
    CHECK(source != NULL && strstr(source, line) != NULL);
    CHECK(source != NULL && strstr(source, "export const SpisorHost") != NULL);
    CHECK(source != NULL && strstr(source, "const LOADER_ID = \"" LOADER_ID "\";") != NULL);
    expect_clean_remove(&base, "inprocess remove");
    expect_tree(home, "[\"sample.json\"]", "inprocess after remove");
    cJSON_free(hint_json);
    cJSON_Delete(quoted);
    spisor_memory_release(hint);
    spisor_memory_release(source);
    spisor_memory_release(home);
    finish_install_base(&base);
}

/** The in-process entry's {{hint}} stands for the hint of the front door's language host, whichever language it is. */
static void names_the_hint_of_the_front_doors_language_host(void) {
    install_base base;
    start_install_base(&base, "entries", "front-door-hint");
    char *home = home_of(&base, "inprocess");
    register_loader(&base, "inprocess", home);
    write_in(home, "sample.json", "{}\n");
    catalog_answer answer = write_entry_in(&base, "inprocess", home, "fixture-one");
    if (answer.status != SPISOR_OK) {
        fprintf(stderr, "the entry was refused: %s%c", text_at(answer.tree, "message"), 10);
        check_failures++;
    }
    cJSON_Delete(answer.tree);
    char *source = text_in(home, "plugins/spisor-" LOADER_ID ".js");
    char *hint = runtime_joined(base.cache, "hosts/spisor-host.json");
    cJSON *quoted = cJSON_CreateString(hint);
    char *hint_json = cJSON_PrintUnformatted(quoted);
    char line[2048];
    snprintf(line, sizeof line, "const HINT = %s;\n", hint_json);
    CHECK(source != NULL && strstr(source, line) != NULL);
    expect_clean_remove(&base, "front door hint remove");
    cJSON_free(hint_json);
    cJSON_Delete(quoted);
    spisor_memory_release(hint);
    spisor_memory_release(source);
    spisor_memory_release(home);
    finish_install_base(&base);
}

/** An entry that runs in process stands for the front door's host, so a loader holding none writes nothing. */
static void refuses_an_in_process_entry_for_a_loader_naming_no_language_writing_nothing(void) {
    install_base base;
    start_install_base(&base, "entries", "doorless");
    char *home = home_of(&base, "inprocess");
    register_loader(&base, "inprocess", home);
    write_in(home, "sample.json", "{}\n");
    catalog_answer answer = write_entry_in(&base, "inprocess", home, NULL);
    CHECK(answer.status == SPISOR_REFUSED);
    const char *message = text_at(answer.tree, "message");
    CHECK(message != NULL && strstr(message, "names no front door language") != NULL);
    check_text(text_at(answer.tree, "fix"),
               "require the plugin that holds the loader's front door in its standard, then install it again",
               "the doorless fix");
    cJSON_Delete(answer.tree);
    expect_tree(home, "[\"sample.json\"]", "nothing written");
    spisor_memory_release(home);
    finish_install_base(&base);
}

static void keeps_a_plugin_directory_the_user_already_had(void) {
    install_base base;
    start_install_base(&base, "entries", "inprocess-own");
    char *home = home_of(&base, "inprocess");
    register_loader(&base, "inprocess", home);
    write_in(home, "plugins/mine.js", "export const Mine = async () => ({});\n");
    catalog_answer answer = write_entry(&base, "inprocess", home);
    cJSON_Delete(answer.tree);
    cJSON_Delete(removed(&base));
    expect_tree(home, "[\"plugins\",\"plugins/mine.js\"]", "user's plugin kept");
    spisor_memory_release(home);
    finish_install_base(&base);
}

static void expect_bytes(const char *directory, const char *rest, const char *expected) {
    char *path = runtime_joined(directory, rest);
    char held[64] = "";
    FILE *file = path == NULL ? NULL : fopen(path, "rb");
    size_t length = file == NULL ? 0 : fread(held, 1, sizeof held - 1, file);
    held[length] = 0;
    check_text(held, expected, rest);
    if (file != NULL) {
        fclose(file);
    }
    spisor_memory_release(path);
}

static void names_the_earlier_files_that_lie_there_and_touches_none(void) {
    install_base base;
    start_install_base(&base, "entries", "earlier");
    char *home = home_of(&base, "earlier");
    register_loader(&base, "earlier", home);
    write_in(home, "opencode.json", "{}");
    catalog_answer without = write_entry(&base, "earlier", home);
    CHECK(cJSON_IsTrue(value_at(without.tree, "written")) && text_at(without.tree, "message") == NULL);
    write_in(home, "plugin/old.js", "old");
    write_in(home, "door/app.mjs", "older");
    catalog_answer answer = write_entry(&base, "earlier", home);
    const char *message = text_at(answer.tree, "message");
    CHECK(cJSON_IsTrue(value_at(answer.tree, "written")));
    CHECK(message != NULL && strstr(message, "the one before still lies there: ") == message);
    CHECK(message != NULL && strstr(message, "old.js, ") != NULL && strstr(message, "gone.js") == NULL);
    CHECK(message != NULL && strstr(message, "door") != NULL);
    check_text(text_at(answer.tree, "fix"), "move it away", "the declared fix");
    expect_bytes(home, "plugin/old.js", "old");
    expect_bytes(home, "door/app.mjs", "older");
    cJSON_Delete(answer.tree);
    cJSON_Delete(without.tree);
    spisor_memory_release(home);
    finish_install_base(&base);
}

/** A loader at `home` whose entry, with a command, was written by the version before; its entry root, freed. */
static char *start_with_a_command(install_base *base, const char *label, char **home) {
    start_install_base(base, "entries", label);
    *home = home_of(base, "sample");
    register_loader(base, "sample", *home);
    CHECK(spisor_make_directories(*home) == SPISOR_OK);
    catalog_answer before = write_entry(base, "with-command", *home);
    CHECK(cJSON_IsTrue(value_at(before.tree, "written")));
    cJSON_Delete(before.tree);
    CHECK(exists_in(base->state, "entries/" LOADER_ID "/commands/show.md"));
    return entry_root(base);
}

static void takes_back_what_the_version_before_declared_and_this_one_does_not(void) {
    install_base base;
    char *home;
    char *root = start_with_a_command(&base, "undeclared", &home);
    catalog_answer answer = write_entry(&base, "sample", home);
    CHECK(cJSON_IsTrue(value_at(answer.tree, "written")) && text_at(answer.tree, "message") == NULL);
    cJSON_Delete(answer.tree);
    expect_tree(root, ENTRY_TREE, "neither the command nor its folder");
    char *hooks = text_in(root, "hooks/hooks.json");
    CHECK(hooks != NULL && strstr(hooks, "session-start") != NULL && strstr(hooks, "CommandTyped") == NULL);
    spisor_memory_release(hooks);
    catalog_answer again = write_entry(&base, "with-command", home);
    CHECK(exists_in(base.state, "entries/" LOADER_ID "/commands/show.md"));
    cJSON_Delete(again.tree);
    expect_clean_remove(&base, "undeclared remove");
    CHECK(!exists_in(base.state, "entries"));
    spisor_memory_release(root);
    spisor_memory_release(home);
    finish_install_base(&base);
}

static void leaves_what_somebody_else_put_into_a_folder_it_no_longer_declares(void) {
    install_base base;
    char *home;
    char *root = start_with_a_command(&base, "undeclared-shared", &home);
    write_in(root, "commands/mine.md", "mine");
    catalog_answer answer = write_entry(&base, "sample", home);
    CHECK(cJSON_IsTrue(value_at(answer.tree, "written")));
    cJSON_Delete(answer.tree);
    expect_bytes(root, "commands/mine.md", "mine");
    CHECK(!exists_in(root, "commands/show.md"));
    spisor_memory_release(root);
    spisor_memory_release(home);
    finish_install_base(&base);
}

/** What stands in the entry's folder without a record is never the host's, however it got there. */
static void touches_no_file_its_record_does_not_name(void) {
    install_base base;
    char *home;
    char *root = start_with_a_command(&base, "undeclared-found", &home);
    write_in(root, "hooks/found.json", "found");
    write_in(root, "commands/show.md.bak", "found");
    catalog_answer answer = write_entry(&base, "sample", home);
    const char *message = text_at(answer.tree, "message");
    CHECK(cJSON_IsTrue(value_at(answer.tree, "written")));
    CHECK(message != NULL && strstr(message, "commands") != NULL && strstr(message, "hooks") == NULL);
    cJSON_Delete(answer.tree);
    expect_bytes(root, "hooks/found.json", "found");
    expect_bytes(root, "commands/show.md.bak", "found");
    CHECK(!exists_in(root, "commands/show.md"));
    spisor_memory_release(root);
    spisor_memory_release(home);
    finish_install_base(&base);
}

static void leaves_and_names_a_file_the_user_changed_until_it_is_gone(void) {
    install_base base;
    char *home;
    char *root = start_with_a_command(&base, "undeclared-changed", &home);
    write_in(root, "commands/show.md", "my own words");
    for (int run = 0; run < 2; run++) {
        catalog_answer answer = write_entry(&base, "sample", home);
        const char *message = text_at(answer.tree, "message");
        CHECK(cJSON_IsTrue(value_at(answer.tree, "written")));
        CHECK(message != NULL && strstr(message, "changed") != NULL && strstr(message, "show.md") != NULL);
        CHECK(text_at(answer.tree, "fix") != NULL);
        cJSON_Delete(answer.tree);
        expect_bytes(root, "commands/show.md", "my own words");
    }
    catalog_answer older = write_entry(&base, "with-command", home);
    CHECK(cJSON_IsTrue(value_at(older.tree, "written")));
    cJSON_Delete(older.tree);
    char *command = runtime_joined(root, "commands/show.md");
    CHECK(remove(command) == 0);
    spisor_memory_release(command);
    catalog_answer next = write_entry(&base, "sample", home);
    CHECK(cJSON_IsTrue(value_at(next.tree, "written")) && text_at(next.tree, "message") == NULL);
    cJSON_Delete(next.tree);
    expect_tree(root, ENTRY_TREE, "its folder goes once the user took the file away");
    spisor_memory_release(root);
    spisor_memory_release(home);
    finish_install_base(&base);
}

/** Moves the folder at path away and puts a link to it in its place; 0 on a system that makes none. */
static int turn_into_a_link(const char *path, const char *elsewhere) {
    CHECK(rename(path, elsewhere) == 0);
    if (create_folder_link_or_skip(path, elsewhere)) {
        return 1;
    }
    CHECK(rename(elsewhere, path) == 0);
    return 0;
}

static void takes_nothing_from_behind_a_link(void) {
    static const char *const parts[] = {"entries", "entries/" LOADER_ID, "entries/" LOADER_ID "/commands"};
    static const char *const files[] = {LOADER_ID "/commands/show.md", "commands/show.md", "show.md"};
    for (size_t part = 0; part < sizeof parts / sizeof *parts; part++) {
        install_base base;
        char *home;
        char *root = start_with_a_command(&base, "undeclared-link", &home);
        char *folder = runtime_joined(base.state, parts[part]);
        char *elsewhere = runtime_joined(base.user, "elsewhere");
        if (turn_into_a_link(folder, elsewhere)) {
            catalog_answer answer = write_entry(&base, "sample", home);
            const char *message = text_at(answer.tree, "message");
            CHECK(message != NULL && strstr(message, "show.md") != NULL);
            cJSON_Delete(answer.tree);
            CHECK(exists_in(elsewhere, files[part]));
            CHECK(is_link(folder));
        }
        spisor_memory_release(elsewhere);
        spisor_memory_release(folder);
        spisor_memory_release(root);
        spisor_memory_release(home);
        finish_install_base(&base);
    }
}

/** Has the system refuse to delete the file at path until let_go. */
#if defined(_WIN32)
static HANDLE held_file;

static int hold_file(const char *path) {
    wchar_t *wide = spisor_wide_path(path);
    held_file = CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    spisor_memory_release(wide);
    return held_file != INVALID_HANDLE_VALUE;
}

static void let_go(const char *folder) {
    (void)folder;
    CloseHandle(held_file);
}
#else
static int hold_file(const char *path) {
    char folder[2048];
    snprintf(folder, sizeof folder, "%s", path);
    *strrchr(folder, '/') = 0;
    return geteuid() != 0 && chmod(folder, 0500) == 0;
}

static void let_go(const char *folder) {
    CHECK(chmod(folder, 0700) == 0);
}
#endif

static void says_what_it_cannot_take_back_and_takes_it_back_the_next_time(void) {
    install_base base;
    char *home;
    char *root = start_with_a_command(&base, "undeclared-held", &home);
    char *command = runtime_joined(root, "commands/show.md");
    char *folder = runtime_joined(root, "commands");
    if (hold_file(command)) {
        catalog_answer answer = write_entry(&base, "sample", home);
        CHECK(cJSON_IsTrue(value_at(answer.tree, "written")));
        const char *message = text_at(answer.tree, "message");
        CHECK(message != NULL && strstr(message, "show.md") != NULL);
        CHECK(text_at(answer.tree, "fix") != NULL);
        cJSON_Delete(answer.tree);
        let_go(folder);
    } else {
        fprintf(stderr, "SKIPPED: this user may delete anything, so no file could be held\n");
    }
    catalog_answer next = write_entry(&base, "sample", home);
    CHECK(cJSON_IsTrue(value_at(next.tree, "written")) && text_at(next.tree, "message") == NULL);
    cJSON_Delete(next.tree);
    expect_tree(root, ENTRY_TREE, "taken back the next time");
    spisor_memory_release(folder);
    spisor_memory_release(command);
    spisor_memory_release(root);
    spisor_memory_release(home);
    finish_install_base(&base);
}

static void answers_not_written_for_an_application_declaring_no_entry(void) {
    install_base base;
    start_install_base(&base, "entries", "elsewhere");
    char *home = home_of(&base, "elsewhere");
    register_loader(&base, "elsewhere", home);
    catalog_answer answer = write_entry(&base, "elsewhere", home);
    CHECK(answer.status == SPISOR_OK);
    CHECK(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(answer.tree, "written")));
    CHECK(strstr(text_at(answer.tree, "message"), "elsewhere") != NULL && strstr(text_at(answer.tree, "fix"), "command") != NULL);
    cJSON_Delete(answer.tree);
    CHECK(spisor_probe_file(home) != SPISOR_FILE_PRESENT);
    cJSON *remove_answer = removed(&base);
    CHECK(cJSON_GetObjectItemCaseSensitive(remove_answer, "reversed")->valuedouble == 0);
    cJSON_Delete(remove_answer);
    spisor_memory_release(home);
    finish_install_base(&base);
}

static void refuses_an_entry_whose_application_facts_were_never_checked(void) {
    install_base base;
    start_install_base(&base, "entries", "unchecked");
    char *home = home_of(&base, "unchecked");
    register_loader(&base, "unchecked", home);
    cJSON *argument = cJSON_CreateObject();
    cJSON_AddItemToObject(argument, "places", places_of(&base));
    cJSON *loader = cJSON_AddObjectToObject(argument, "loader");
    cJSON_AddStringToObject(loader, "id", LOADER_ID);
    cJSON *described = cJSON_AddObjectToObject(loader, "application");
    cJSON_AddStringToObject(described, "id", "unchecked");
    cJSON_AddStringToObject(described, "label", "unchecked");
    cJSON_AddItemToObject(described, "entry", declared_entry("sample"));
    cJSON *proxy = cJSON_AddObjectToObject(described, "proxy");
    cJSON_AddNumberToObject(proxy, "placeholder", 5);
    cJSON_AddStringToObject(loader, "home", home);
    catalog_answer answer = install_call(INSTALL_ENTRY, argument);
    CHECK(answer.status == SPISOR_REFUSED);
    CHECK(text_at(answer.tree, "message") != NULL && strstr(text_at(answer.tree, "message"), "/application/proxy/placeholder") != NULL);
    cJSON_Delete(answer.tree);
    CHECK(spisor_probe_file(home) != SPISOR_FILE_PRESENT);
    spisor_memory_release(home);
    finish_install_base(&base);
}

static void takes_back_what_it_wrote_when_a_later_change_is_refused(void) {
    install_base base;
    start_install_base(&base, "entries", "refused-later");
    char *home = home_of(&base, "sample");
    register_loader(&base, "sample", home);
    CHECK(spisor_make_directories(home) == SPISOR_OK);
    char *root = entry_root(&base);
    char blocked[2048];
    snprintf(blocked, sizeof blocked, "%s/hooks/hooks.json", root);
    CHECK(spisor_make_directories(blocked) == SPISOR_OK);
    catalog_answer answer = write_entry(&base, "sample", home);
    CHECK(answer.status == SPISOR_REFUSED);
    cJSON_Delete(answer.tree);
    expect_tree(root, "[\"hooks\",\"hooks/hooks.json\"]", "only what was there before");
    spisor_memory_release(root);
    spisor_memory_release(home);
    finish_install_base(&base);
}

int main(void) {
    names_the_hint_of_the_front_doors_language_host();
    refuses_an_in_process_entry_for_a_loader_naming_no_language_writing_nothing();
    user_path_guard guard;
    guard_user_path(&guard);
    adds_only_its_two_members_to_a_hand_written_settings_json_and_gives_the_whole_file_back();
    writes_the_declared_files_with_every_placeholder_filled();
    creates_a_settings_json_that_does_not_exist_and_deletes_it_again();
    creates_an_application_home_that_does_not_exist_and_removes_it_again();
    records_nothing_more_when_written_twice_and_still_gives_the_file_back();
    writes_one_declared_text_file_gone_with_the_directory_it_created();
    keeps_a_plugin_directory_the_user_already_had();
    names_the_earlier_files_that_lie_there_and_touches_none();
    takes_back_what_the_version_before_declared_and_this_one_does_not();
    leaves_what_somebody_else_put_into_a_folder_it_no_longer_declares();
    touches_no_file_its_record_does_not_name();
    leaves_and_names_a_file_the_user_changed_until_it_is_gone();
    takes_nothing_from_behind_a_link();
    says_what_it_cannot_take_back_and_takes_it_back_the_next_time();
    answers_not_written_for_an_application_declaring_no_entry();
    refuses_an_entry_whose_application_facts_were_never_checked();
    expect_user_path_unchanged(&guard);
    takes_back_what_it_wrote_when_a_later_change_is_refused();
    return summary_with_links("install_entries_test");
}
