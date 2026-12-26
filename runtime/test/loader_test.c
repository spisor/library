#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "catalog_call.h"
#include "spisor/allocation.h"
#include "check.h"
#include "loader.h"
#include "loader_call.h"
#include "service_scratch.h"

static const char *VALID_STANDARD =
    "{\"application\": {\"id\": \"claude-code\", \"label\": \"Claude Code\", \"binary\": \"claude\","
    " \"home\": {\"envOverride\": \"CLAUDE_CONFIG_DIR\", \"candidates\": [\"~/.claude\"]},"
    " \"packages\": {\"npm\": \"@anthropic-ai/claude-code\", \"winget\": {\"name\": \"Anthropic.ClaudeCode\","
    " \"source\": \"winget\"}}},"
    " \"pathCommands\": {\"requested\": [\"claude\"], \"minimum\": 0}, \"background\": [],"
    " \"plugins\": [\"proxy\"]}";

static cJSON *valid_standard(void) {
    return parsed(VALID_STANDARD);
}

static cJSON *member_at(cJSON *standard, const char *first, const char *second) {
    cJSON *found = cJSON_GetObjectItemCaseSensitive(standard, first);
    return second == NULL ? found : cJSON_GetObjectItemCaseSensitive(found, second);
}

static cJSON *application_of(cJSON *standard) {
    return member_at(standard, "application", NULL);
}

static cJSON *home_of(cJSON *standard) {
    return member_at(standard, "application", "home");
}

static cJSON *packages_of(cJSON *standard) {
    return member_at(standard, "application", "packages");
}

/** The issues loader.check answers for standard, which it frees. */
static cJSON *issues_of(cJSON *standard) {
    cJSON *request = cJSON_CreateObject();
    cJSON_AddItemToObject(request, "standard", standard);
    catalog_answer answer = loader_call(LOADER_CHECK, request);
    CHECK(answer.status == SPISOR_OK);
    cJSON *issues = cJSON_DetachItemFromObject(answer.tree, "issues");
    cJSON_Delete(answer.tree);
    CHECK(cJSON_IsArray(issues));
    return issues;
}

/** Whether the issues' paths, joined by commas, read expected; reported when not. */
static void check_paths(cJSON *standard, const char *expected, const char *label) {
    cJSON *issues = issues_of(standard);
    char paths[2048] = "";
    const cJSON *issue;
    cJSON_ArrayForEach(issue, issues) {
        if (paths[0] != '\0') {
            strncat(paths, ",", sizeof paths - strlen(paths) - 1);
        }
        const char *path = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(issue, "path"));
        strncat(paths, path == NULL ? "(none)" : path, sizeof paths - strlen(paths) - 1);
        CHECK(cJSON_IsString(cJSON_GetObjectItemCaseSensitive(issue, "detail")));
        CHECK(cJSON_IsString(cJSON_GetObjectItemCaseSensitive(issue, "fix")));
    }
    check_text(paths, expected, label);
    cJSON_Delete(issues);
}

static void accepts_a_complete_standard(void) {
    check_paths(valid_standard(), "", "a complete standard");
}

static void refuses_an_application_with_no_binary_naming_the_member(void) {
    cJSON *standard = valid_standard();
    cJSON_DeleteItemFromObject(application_of(standard), "binary");
    check_paths(standard, "/application/binary", "no binary");
}

static void refuses_a_candidate_neither_home_rooted_nor_absolute_naming_its_index(void) {
    cJSON *standard = valid_standard();
    cJSON_ReplaceItemInObject(home_of(standard), "candidates", parsed("[\"~/.claude\", \"relative/dir\"]"));
    cJSON *issues = issues_of(standard);
    CHECK(cJSON_GetArraySize(issues) >= 1);
    const cJSON *first = cJSON_GetArrayItem(issues, 0);
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(first, "path")),
               "/application/home/candidates/1", "the candidate's path");
    const char *fix = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(first, "fix"));
    CHECK(fix != NULL && strstr(fix, "~/") != NULL);
    cJSON_Delete(issues);
}

static void accepts_an_absolute_candidate(void) {
    cJSON *standard = valid_standard();
    cJSON_ReplaceItemInObject(home_of(standard), "candidates", parsed("[\"C:/Users/someone/.claude\", \"/opt/claude\"]"));
    check_paths(standard, "", "absolute candidates");
}

static void accepts_an_xdg_subdir_that_is_one_portable_name(void) {
    cJSON *standard = valid_standard();
    cJSON_AddStringToObject(home_of(standard), "xdgSubdir", "opencode");
    check_paths(standard, "", "a portable xdgSubdir");
}

static void refuses_each_xdg_subdir_that_is_no_portable_name(void) {
    const char *values[] = {"\"\"", "\"../x\"", "\"a/b\"", "7"};
    for (size_t index = 0; index < sizeof values / sizeof values[0]; index++) {
        cJSON *standard = valid_standard();
        cJSON_AddItemToObject(home_of(standard), "xdgSubdir", parsed(values[index]));
        check_paths(standard, "/application/home/xdgSubdir", values[index]);
    }
}

static void refuses_a_package_neither_a_name_nor_an_object_with_one_naming_its_method(void) {
    cJSON *standard = valid_standard();
    cJSON_AddNumberToObject(packages_of(standard), "brew", 7);
    cJSON_AddItemToObject(packages_of(standard), "scoop", parsed("{\"source\": \"x\"}"));
    check_paths(standard, "/application/packages/brew,/application/packages/scoop", "bad packages");
}

static void refuses_a_minimum_outside_zero_and_one_and_a_background_that_is_no_empty_list(void) {
    cJSON *standard = valid_standard();
    cJSON_ReplaceItemInObject(standard, "pathCommands", parsed("{\"requested\": [\"claude\"], \"minimum\": 2}"));
    cJSON_ReplaceItemInObject(standard, "background", cJSON_CreateString("spisor-host"));
    check_paths(standard, "/pathCommands/minimum,/background", "minimum and background");
    standard = valid_standard();
    cJSON_ReplaceItemInObject(standard, "background", parsed("[\"kept-host\"]"));
    check_paths(standard, "/background", "a host kept running");
}

static void refuses_a_value_that_is_not_an_object(void) {
    const char *values[] = {"null", "[]", "\"standard\""};
    for (size_t index = 0; index < sizeof values / sizeof values[0]; index++) {
        cJSON *issues = issues_of(parsed(values[index]));
        CHECK(cJSON_GetArraySize(issues) == 1);
        check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(issues, 0), "path")), "",
                   values[index]);
        cJSON_Delete(issues);
    }
}

static void accepts_a_package_object_with_options_and_with_extra_members(void) {
    cJSON *standard = valid_standard();
    cJSON_AddItemToObject(packages_of(standard), "brew", parsed("{\"name\": \"claude\", \"options\": {\"tap\": \"x\"}}"));
    cJSON_AddItemToObject(packages_of(standard), "scoop", parsed("{\"name\": \"claude\", \"bucket\": \"extras\"}"));
    check_paths(standard, "", "package objects");
}

static void refuses_package_options_that_are_not_an_object_naming_the_method(void) {
    cJSON *standard = valid_standard();
    cJSON_AddItemToObject(packages_of(standard), "brew", parsed("{\"name\": \"claude\", \"options\": \"x\"}"));
    check_paths(standard, "/application/packages/brew", "options that are no object");
}

static void refuses_a_method_id_that_is_not_portable(void) {
    cJSON *standard = valid_standard();
    cJSON_AddStringToObject(packages_of(standard), "", "x");
    cJSON_AddStringToObject(packages_of(standard), "a b", "y");
    check_paths(standard, "/application/packages/,/application/packages/a b", "method ids");
}

static void refuses_each_binary_that_is_no_portable_name(void) {
    const char *binaries[] = {"../x", "a/b", "", "-x", "a b"};
    for (size_t index = 0; index < sizeof binaries / sizeof binaries[0]; index++) {
        cJSON *standard = valid_standard();
        cJSON_ReplaceItemInObject(application_of(standard), "binary", cJSON_CreateString(binaries[index]));
        check_paths(standard, "/application/binary", binaries[index]);
    }
}

static void refuses_each_requested_list_that_is_no_list_of_unique_portable_names(void) {
    const char *lists[] = {"[\"../x\"]", "[\"a/b\"]", "[\"claude\", \"claude\"]", "[\"\"]"};
    for (size_t index = 0; index < sizeof lists / sizeof lists[0]; index++) {
        cJSON *standard = valid_standard();
        cJSON_ReplaceItemInObject(member_at(standard, "pathCommands", NULL), "requested", parsed(lists[index]));
        check_paths(standard, "/pathCommands/requested", lists[index]);
    }
}

static void refuses_a_standard_with_no_plugins_member_naming_it(void) {
    cJSON *standard = valid_standard();
    cJSON_DeleteItemFromObject(standard, "plugins");
    check_paths(standard, "/plugins", "no plugins");
}

static void accepts_an_empty_plugins_list(void) {
    cJSON *standard = valid_standard();
    cJSON_ReplaceItemInObject(standard, "plugins", parsed("[]"));
    check_paths(standard, "", "an empty plugins list");
}

static void refuses_each_plugins_value_that_is_no_list_of_unique_portable_ids(void) {
    const char *values[] = {"\"proxy\"", "[\"../x\"]", "[\"proxy\", \"proxy\"]", "[7]", "[\"\"]"};
    for (size_t index = 0; index < sizeof values / sizeof values[0]; index++) {
        cJSON *standard = valid_standard();
        cJSON_ReplaceItemInObject(standard, "plugins", parsed(values[index]));
        check_paths(standard, "/plugins", values[index]);
    }
}

static void names_a_binary_in_its_detail_as_json_writes_it(void) {
    cJSON *standard = valid_standard();
    cJSON_ReplaceItemInObject(application_of(standard), "binary", cJSON_CreateString("a/b"));
    cJSON *issues = issues_of(standard);
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(issues, 0), "detail")),
               "the binary \"a/b\" is not a portable file name", "the binary's detail");
    cJSON_Delete(issues);
}

typedef struct home_scratch {
    char base[1024];
    char *user;
} home_scratch;

static void fresh_home(home_scratch *place, const char *label) {
    scratch_in(place->base, sizeof place->base, "loader", label);
    place->user = joined_path(place->base, "user");
    CHECK(spisor_make_directories(place->user) == SPISOR_OK);
}

static cJSON *user_environment(const home_scratch *place) {
    cJSON *environment = cJSON_CreateObject();
    cJSON_AddStringToObject(environment, "HOME", place->user);
    cJSON_AddStringToObject(environment, "USERPROFILE", place->user);
    return environment;
}

static const char *CLAUDE_HOME =
    "{\"envOverride\": \"HUB_CLAUDE_DIR\", \"nativeEnv\": \"CLAUDE_CONFIG_DIR\", \"candidates\": [\"~/.claude\", "
    "\"~/.config/claude\"]}";
static const char *OPENCODE_HOME =
    "{\"envOverride\": \"HUB_OPENCODE_DIR\", \"nativeEnv\": \"OPENCODE_CONFIG_DIR\", \"xdgSubdir\": \"opencode\","
    " \"candidates\": [\"~/.config/opencode\", \"~/.opencode\"]}";

static catalog_answer home_answer(const char *home, cJSON *environment) {
    cJSON *request = cJSON_CreateObject();
    cJSON_AddItemToObject(request, "home", parsed(home));
    cJSON_AddItemToObject(request, "environment", environment);
    return loader_call(LOADER_HOME, request);
}

static void check_home(const char *home, cJSON *environment, const char *expected, const char *source) {
    catalog_answer answer = home_answer(home, environment);
    CHECK(answer.status == SPISOR_OK);
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(answer.tree, "home")), expected, source);
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(answer.tree, "source")), source, "the source");
    cJSON_Delete(answer.tree);
}

static void check_home_refused(const char *home, cJSON *environment, const char *named, const char *label) {
    catalog_answer answer = home_answer(home, environment);
    const char *message = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(answer.tree, "message"));
    const char *fix = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(answer.tree, "fix"));
    if (answer.status != SPISOR_REFUSED || message == NULL || strstr(message, named) == NULL || fix == NULL ||
        fix[0] == '\0') {
        fprintf(stderr, "%s: expected a refusal naming %s, got status %d %s\n", label, named, (int)answer.status,
                message == NULL ? "(no message)" : message);
        check_failures++;
    }
    cJSON_Delete(answer.tree);
}

static cJSON *with_variable(cJSON *environment, const char *name, const char *value) {
    cJSON_AddStringToObject(environment, name, value);
    return environment;
}

static void takes_the_override_variable_first(void) {
    home_scratch place;
    fresh_home(&place, "override");
    char *override = joined_path(place.base, "override");
    char *native = joined_path(place.base, "native");
    cJSON *environment = with_variable(with_variable(user_environment(&place), "HUB_CLAUDE_DIR", override),
                                       "CLAUDE_CONFIG_DIR", native);
    check_home(CLAUDE_HOME, environment, override, "override");
    spisor_memory_release(override);
    spisor_memory_release(native);
    spisor_memory_release(place.user);
}

static void takes_the_native_variable_when_there_is_no_override(void) {
    home_scratch place;
    fresh_home(&place, "native");
    char *native = joined_path(place.base, "native");
    check_home(CLAUDE_HOME, with_variable(user_environment(&place), "CLAUDE_CONFIG_DIR", native), native, "native");
    spisor_memory_release(native);
    spisor_memory_release(place.user);
}

static void treats_an_empty_variable_as_unset(void) {
    home_scratch place;
    fresh_home(&place, "empty");
    char *native = joined_path(place.base, "native");
    cJSON *environment =
        with_variable(with_variable(user_environment(&place), "HUB_CLAUDE_DIR", ""), "CLAUDE_CONFIG_DIR", native);
    check_home(CLAUDE_HOME, environment, native, "native");
    spisor_memory_release(native);
    spisor_memory_release(place.user);
}

static void takes_the_first_candidate_that_exists_with_the_user_home_expanded(void) {
    home_scratch place;
    fresh_home(&place, "candidate");
    char *config = joined_path(place.user, ".config/claude");
    CHECK(spisor_make_directories(config) == SPISOR_OK);
    check_home(CLAUDE_HOME, user_environment(&place), config, "candidate");
    spisor_memory_release(config);
    spisor_memory_release(place.user);
}

static void falls_back_to_the_first_candidate_when_none_exists_yet(void) {
    home_scratch place;
    fresh_home(&place, "default");
    char *claude = joined_path(place.user, ".claude");
    check_home(CLAUDE_HOME, user_environment(&place), claude, "default");
    spisor_memory_release(claude);
    spisor_memory_release(place.user);
}

static void does_not_take_a_candidate_that_is_a_file(void) {
    home_scratch place;
    fresh_home(&place, "file");
    spisor_memory_release(touch_file(place.user, ".claude", "", 0644));
    char *config = joined_path(place.user, ".config/claude");
    CHECK(spisor_make_directories(config) == SPISOR_OK);
    check_home(CLAUDE_HOME, user_environment(&place), config, "candidate");
    spisor_memory_release(config);
    spisor_memory_release(place.user);
}

static void refuses_a_relative_override_naming_the_variable_and_its_value(void) {
    home_scratch place;
    fresh_home(&place, "relative");
    check_home_refused(CLAUDE_HOME, with_variable(user_environment(&place), "HUB_CLAUDE_DIR", "relative/dir"),
                       "HUB_CLAUDE_DIR", "the variable");
    check_home_refused(CLAUDE_HOME, with_variable(user_environment(&place), "HUB_CLAUDE_DIR", "relative/dir"),
                       "relative/dir", "its value");
    spisor_memory_release(place.user);
}

static void takes_the_xdg_subdirectory_after_the_native_variable_and_before_the_candidates(void) {
    home_scratch place;
    fresh_home(&place, "xdg");
    char *xdg = joined_path(place.base, "xdg");
    char *opencode = joined_path(place.user, ".opencode");
    CHECK(spisor_make_directories(opencode) == SPISOR_OK);
    char *expected = joined_path(xdg, "opencode");
    check_home(OPENCODE_HOME, with_variable(user_environment(&place), "XDG_CONFIG_HOME", xdg), expected, "xdg");
    spisor_memory_release(expected);
    spisor_memory_release(opencode);
    spisor_memory_release(xdg);
    spisor_memory_release(place.user);
}

static void lets_the_native_variable_win_over_xdg_config_home(void) {
    home_scratch place;
    fresh_home(&place, "xdgnative");
    char *xdg = joined_path(place.base, "xdg");
    char *native = joined_path(place.base, "native");
    cJSON *environment =
        with_variable(with_variable(user_environment(&place), "XDG_CONFIG_HOME", xdg), "OPENCODE_CONFIG_DIR", native);
    check_home(OPENCODE_HOME, environment, native, "native");
    spisor_memory_release(xdg);
    spisor_memory_release(native);
    spisor_memory_release(place.user);
}

static void ignores_a_relative_or_empty_xdg_config_home(void) {
    home_scratch place;
    fresh_home(&place, "xdgrelative");
    char *expected = joined_path(place.user, ".config/opencode");
    check_home(OPENCODE_HOME, with_variable(user_environment(&place), "XDG_CONFIG_HOME", "relative"), expected,
               "default");
    check_home(OPENCODE_HOME, with_variable(user_environment(&place), "XDG_CONFIG_HOME", ""), expected, "default");
    spisor_memory_release(expected);
    spisor_memory_release(place.user);
}

static void ignores_xdg_config_home_for_a_home_with_no_xdg_subdir(void) {
    home_scratch place;
    fresh_home(&place, "noxdg");
    char *xdg = joined_path(place.base, "xdg");
    char *expected = joined_path(place.user, ".claude");
    check_home(CLAUDE_HOME, with_variable(user_environment(&place), "XDG_CONFIG_HOME", xdg), expected, "default");
    spisor_memory_release(expected);
    spisor_memory_release(xdg);
    spisor_memory_release(place.user);
}

static void refuses_a_relative_native_variable(void) {
    home_scratch place;
    fresh_home(&place, "relativenative");
    check_home_refused(CLAUDE_HOME, with_variable(user_environment(&place), "CLAUDE_CONFIG_DIR", "x"),
                       "CLAUDE_CONFIG_DIR", "a relative native variable");
    spisor_memory_release(place.user);
}

static void refuses_a_home_candidate_with_no_user_home_to_expand_against(void) {
    check_home_refused(CLAUDE_HOME, cJSON_CreateObject(), "HOME", "no user home");
}

static void refuses_a_home_that_is_no_standard_home(void) {
    catalog_answer answer = home_answer("{\"candidates\": []}", cJSON_CreateObject());
    CHECK(answer.status == SPISOR_MALFORMED);
    cJSON_Delete(answer.tree);
}

static catalog_answer installed_answer(const char *cache, const char *id, const char *version) {
    cJSON *request = cJSON_CreateObject();
    cJSON_AddStringToObject(cJSON_AddObjectToObject(request, "places"), "cache", cache);
    cJSON_AddStringToObject(request, "id", id);
    cJSON_AddStringToObject(request, "version", version);
    return loader_call(LOADER_INSTALLED, request);
}

static void write_manifest(const char *cache, const char *text) {
    char *bundle = joined_path(cache, "bundles/claude-loader/1.0.0");
    CHECK(spisor_make_directories(bundle) == SPISOR_OK);
    spisor_memory_release(touch_file(bundle, "host.json", text, 0644));
    spisor_memory_release(bundle);
}

static void reads_the_standard_an_installed_bundle_carries(void) {
    char cache[1024];
    scratch_in(cache, sizeof cache, "loader", "installed");
    write_manifest(cache, VALID_STANDARD);
    catalog_answer answer = installed_answer(cache, "claude-loader", "1.0.0");
    CHECK(answer.status == SPISOR_OK);
    const cJSON *standard = cJSON_GetObjectItemCaseSensitive(answer.tree, "standard");
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(
                   cJSON_GetObjectItemCaseSensitive(standard, "application"), "binary")),
               "claude", "the installed standard's binary");
    cJSON_Delete(answer.tree);
}

static void refuses_an_installed_bundle_that_carries_no_standard(void) {
    char cache[1024];
    scratch_in(cache, sizeof cache, "loader", "uninstalled");
    catalog_answer answer = installed_answer(cache, "claude-loader", "1.0.0");
    const char *message = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(answer.tree, "message"));
    CHECK(answer.status == SPISOR_REFUSED && message != NULL && strstr(message, "host.json") != NULL &&
          strstr(message, "could not be read") != NULL);
    cJSON_Delete(answer.tree);
    write_manifest(cache, "{\"application\": {}}");
    answer = installed_answer(cache, "claude-loader", "1.0.0");
    message = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(answer.tree, "message"));
    CHECK(answer.status == SPISOR_REFUSED && message != NULL &&
          strstr(message, "is not a loader standard: /application/id") != NULL);
    cJSON_Delete(answer.tree);
    answer = installed_answer(cache, "../claude-loader", "1.0.0");
    CHECK(answer.status == SPISOR_MALFORMED);
    cJSON_Delete(answer.tree);
}

static const char *VALID_FACTS =
    "{\"proxy\": {\"baseUrlVariable\": \"ACME_URL\", \"placeholder\": {\"variable\": \"ACME_TOKEN\", \"authorizationPrefix\": \"Bearer \"},"
    " \"ownLogin\": {\"variables\": [\"ACME_KEY\"], \"stateFile\": {\"directoryVariable\": \"ACME_DIR\","
    " \"name\": \".acme.json\", \"member\": \"account\"}},"
    " \"modelVariables\": {\"tierModel\": \"ACME_{{TIER}}_MODEL\", \"tierModelName\": \"ACME_{{TIER}}_NAME\","
    " \"model\": \"ACME_MODEL\"}},"
    " \"entry\": {\"runsInProcess\": false, \"directories\": [\"{{entryRoot}}\", \"{{home}}\"],"
    " \"files\": [{\"path\": \"{{entryRoot}}/a.json\", \"json\": {\"command\": \"{{boot}}\"}},"
    " {\"path\": \"{{home}}/b.js\", \"text\": \"const a = {{json:hint}}; `${a}`\"}],"
    " \"settings\": [{\"file\": \"{{home}}/settings.json\", \"key\": [\"known\", \"{{loaderId}}\"], \"value\": true}]}}";

/** A standard whose application declares the proxy and entry above. */
static cJSON *standard_with_facts(void) {
    cJSON *standard = valid_standard();
    cJSON *facts = parsed(VALID_FACTS);
    cJSON *application = application_of(standard);
    cJSON_AddItemToObject(application, "proxy", cJSON_DetachItemFromObject(facts, "proxy"));
    cJSON_AddItemToObject(application, "entry", cJSON_DetachItemFromObject(facts, "entry"));
    cJSON_Delete(facts);
    return standard;
}

static cJSON *entry_of(cJSON *standard) {
    return cJSON_GetObjectItemCaseSensitive(application_of(standard), "entry");
}

static cJSON *proxy_of(cJSON *standard) {
    return cJSON_GetObjectItemCaseSensitive(application_of(standard), "proxy");
}

static cJSON *first_file(cJSON *standard) {
    return cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(entry_of(standard), "files"), 0);
}

static cJSON *first_setting(cJSON *standard) {
    return cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(entry_of(standard), "settings"), 0);
}

static void check_file_path(const char *path, const char *label) {
    cJSON *standard = standard_with_facts();
    cJSON_ReplaceItemInObject(first_file(standard), "path", cJSON_CreateString(path));
    check_paths(standard, "/application/entry/files/0/path", label);
}

static void accepts_declared_proxy_and_entry_facts(void) {
    check_paths(standard_with_facts(), "", "a declared proxy and entry");
}

static void accepts_an_application_declaring_neither_proxy_nor_entry(void) {
    check_paths(valid_standard(), "", "no proxy and no entry");
}

static void refuses_a_file_path_outside_what_removal_reverses(void) {
    check_file_path("/etc/passwd", "an absolute file path");
    check_file_path("{{boot}}/x", "a path starting at another placeholder");
    check_file_path("{{homework}}/x", "a path starting at a longer name");
    check_file_path("{{home}}/../x", "a path climbing out of its root");
    check_file_path("{{home}}/a/../../x", "a path climbing out half way");
    check_file_path("{{home}}\\x", "a path with a backslash");
}

static void accepts_a_file_at_the_root_itself_and_a_dotted_name(void) {
    cJSON *standard = standard_with_facts();
    cJSON_ReplaceItemInObject(first_file(standard), "path", cJSON_CreateString("{{entryRoot}}/.hidden/..name"));
    check_paths(standard, "", "a segment that only starts with dots");
}

static void refuses_a_settings_file_outside_what_removal_reverses(void) {
    cJSON *standard = standard_with_facts();
    cJSON_ReplaceItemInObject(first_setting(standard), "file", cJSON_CreateString("~/settings.json"));
    check_paths(standard, "/application/entry/settings/0/file", "a settings file outside the roots");
}

static void refuses_an_unknown_placeholder_where_it_is_written(void) {
    cJSON *standard = standard_with_facts();
    cJSON *file = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(entry_of(standard), "files"), 1);
    cJSON_ReplaceItemInObject(file, "text", cJSON_CreateString("{{nonsense}}"));
    check_paths(standard, "/application/entry/files/1/text", "an unknown placeholder in a text");
}

static void refuses_an_unknown_placeholder_inside_a_json_value(void) {
    cJSON *standard = standard_with_facts();
    cJSON_ReplaceItemInObject(cJSON_GetObjectItemCaseSensitive(first_file(standard), "json"), "command",
                              cJSON_CreateString("{{json:nonsense}}"));
    check_paths(standard, "/application/entry/files/0/json", "an unknown placeholder in a json value");
}

static void refuses_a_file_with_both_contents_or_neither(void) {
    cJSON *both = standard_with_facts();
    cJSON_AddStringToObject(first_file(both), "text", "x");
    check_paths(both, "/application/entry/files/0", "a file with json and text");
    cJSON *neither = standard_with_facts();
    cJSON_DeleteItemFromObject(first_file(neither), "json");
    check_paths(neither, "/application/entry/files/0", "a file with no content");
}

static void refuses_a_setting_with_no_key_or_value(void) {
    cJSON *no_key = standard_with_facts();
    cJSON_ReplaceItemInObject(first_setting(no_key), "key", cJSON_CreateArray());
    check_paths(no_key, "/application/entry/settings/0/key", "a setting with an empty key");
    cJSON *no_value = standard_with_facts();
    cJSON_DeleteItemFromObject(first_setting(no_value), "value");
    check_paths(no_value, "/application/entry/settings/0/value", "a setting with no value");
}

static void refuses_earlier_files_outside_the_roots_or_said_without_words(void) {
    cJSON *outside = standard_with_facts();
    cJSON_AddItemToObject(entry_of(outside), "earlier",
                          cJSON_Parse("{\"paths\": [\"/etc/x\"], \"message\": \"m\", \"fix\": \"f\"}"));
    check_paths(outside, "/application/entry/earlier/paths/0", "an earlier file outside the roots");
    cJSON *wordless = standard_with_facts();
    cJSON_AddItemToObject(entry_of(wordless), "earlier", cJSON_Parse("{\"paths\": [], \"message\": \"m\"}"));
    check_paths(wordless, "/application/entry/earlier", "earlier files with no fix");
}

static void refuses_an_entry_with_no_runs_in_process_answer(void) {
    cJSON *standard = standard_with_facts();
    cJSON_DeleteItemFromObject(entry_of(standard), "runsInProcess");
    check_paths(standard, "/application/entry/runsInProcess", "no runsInProcess");
}

static void refuses_blank_proxy_names_naming_each(void) {
    cJSON *base_url = standard_with_facts();
    cJSON_ReplaceItemInObject(proxy_of(base_url), "baseUrlVariable", cJSON_CreateString(""));
    check_paths(base_url, "/application/proxy/baseUrlVariable", "a blank base url variable");
    cJSON *placeholder = standard_with_facts();
    cJSON_ReplaceItemInObject(cJSON_GetObjectItemCaseSensitive(proxy_of(placeholder), "placeholder"), "variable",
                              cJSON_CreateString(""));
    check_paths(placeholder, "/application/proxy/placeholder/variable", "a blank placeholder variable");
    cJSON *prefix = standard_with_facts();
    cJSON_ReplaceItemInObject(cJSON_GetObjectItemCaseSensitive(proxy_of(prefix), "placeholder"), "authorizationPrefix",
                              cJSON_CreateNumber(7));
    check_paths(prefix, "/application/proxy/placeholder/authorizationPrefix", "an authorization prefix that is no text");
    cJSON *empty_prefix = standard_with_facts();
    cJSON_ReplaceItemInObject(cJSON_GetObjectItemCaseSensitive(proxy_of(empty_prefix), "placeholder"),
                              "authorizationPrefix", cJSON_CreateString(""));
    check_paths(empty_prefix, "", "an application that writes the token as the whole authorization");
    cJSON *variables = standard_with_facts();
    cJSON_ReplaceItemInObject(cJSON_GetObjectItemCaseSensitive(proxy_of(variables), "ownLogin"), "variables",
                              cJSON_CreateString("ACME_KEY"));
    check_paths(variables, "/application/proxy/ownLogin/variables", "own login variables that are no list");
    cJSON *state_file = standard_with_facts();
    cJSON_DeleteItemFromObject(
        cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(proxy_of(state_file), "ownLogin"), "stateFile"),
        "member");
    check_paths(state_file, "/application/proxy/ownLogin/stateFile/member", "a state file with no member");
}

/** The own login of the standard with `member` of its token file set to `value`, or left out for NULL. */
static cJSON *standard_with_token_file(const char *member, cJSON *value) {
    cJSON *standard = standard_with_facts();
    cJSON *file = cJSON_Parse("{\"directoryVariables\": [\"ACME_DIR\"], \"directory\": \".acme\", \"name\": \"tokens.json\", "
                              "\"member\": \"own\", \"tokens\": [\"access\"], \"notOn\": [\"darwin\"]}");
    if (member != NULL) {
        cJSON_DeleteItemFromObject(file, member);
    }
    if (value != NULL) {
        cJSON_AddItemToObject(file, member, value);
    }
    cJSON_AddItemToObject(cJSON_GetObjectItemCaseSensitive(proxy_of(standard), "ownLogin"), "tokenFile", file);
    return standard;
}

static void checks_the_token_file_of_an_own_login(void) {
    const char *path = "/application/proxy/ownLogin/tokenFile";
    char at[120];
    check_paths(standard_with_token_file(NULL, NULL), "", "a token file");
    check_paths(standard_with_token_file("directoryVariables", NULL), "", "a token file in the home alone");
    check_paths(standard_with_token_file("notOn", NULL), "", "a token file read on every system");
    snprintf(at, sizeof at, "%s/directory", path);
    check_paths(standard_with_token_file("directory", NULL), at, "a token file in no directory");
    snprintf(at, sizeof at, "%s/member", path);
    check_paths(standard_with_token_file("member", cJSON_CreateString("")), at, "a token file with a blank member");
    snprintf(at, sizeof at, "%s/tokens", path);
    check_paths(standard_with_token_file("tokens", cJSON_CreateArray()), at, "a token file with no token");
    snprintf(at, sizeof at, "%s/notOn", path);
    check_paths(standard_with_token_file("notOn", cJSON_CreateString("darwin")), at, "systems that are no list");
}

static void refuses_an_own_login_called_nothing(void) {
    cJSON *standard = standard_with_facts();
    cJSON_AddStringToObject(cJSON_GetObjectItemCaseSensitive(proxy_of(standard), "ownLogin"), "label", "");
    check_paths(standard, "/application/proxy/ownLogin/label", "an own login with an empty label");
}

static void accepts_own_login_with_no_state_file(void) {
    cJSON *standard = standard_with_facts();
    cJSON_DeleteItemFromObject(cJSON_GetObjectItemCaseSensitive(proxy_of(standard), "ownLogin"), "stateFile");
    check_paths(standard, "", "an own login with no state file");
}

static void accepts_declared_model_variables(void) {
    cJSON *standard = standard_with_facts();
    cJSON *variables = cJSON_GetObjectItemCaseSensitive(proxy_of(standard), "modelVariables");
    CHECK(cJSON_IsObject(variables));
    check_paths(standard, "", "declared model variables");
}

static void accepts_a_proxy_declaring_no_model_variables(void) {
    cJSON *standard = standard_with_facts();
    cJSON_DeleteItemFromObject(proxy_of(standard), "modelVariables");
    check_paths(standard, "", "a proxy with no model variables");
    cJSON *partial = standard_with_facts();
    cJSON *variables = cJSON_GetObjectItemCaseSensitive(proxy_of(partial), "modelVariables");
    cJSON_DeleteItemFromObject(variables, "tierModel");
    cJSON_DeleteItemFromObject(variables, "tierModelName");
    check_paths(partial, "", "a proxy declaring only the default model variable");
}

static void refuses_a_tier_model_variable_without_the_tier_placeholder(void) {
    const char *members[] = {"tierModel", "tierModelName"};
    for (size_t index = 0; index < 2; index++) {
        cJSON *standard = standard_with_facts();
        cJSON_ReplaceItemInObject(cJSON_GetObjectItemCaseSensitive(proxy_of(standard), "modelVariables"), members[index],
                                  cJSON_CreateString("ACME_FIXED"));
        char expected[96];
        snprintf(expected, sizeof expected, "/application/proxy/modelVariables/%s", members[index]);
        cJSON *issues = issues_of(standard);
        const cJSON *issue = cJSON_GetArrayItem(issues, 0);
        const char *path = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(issue, "path"));
        const char *fix = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(issue, "fix"));
        CHECK(cJSON_GetArraySize(issues) == 1 && path != NULL && strcmp(path, expected) == 0);
        CHECK(fix != NULL && strstr(fix, "{{TIER}}") != NULL);
        cJSON_Delete(issues);
    }
}

static void refuses_a_blank_model_variable(void) {
    const char *members[] = {"tierModel", "tierModelName", "model"};
    for (size_t index = 0; index < 3; index++) {
        cJSON *standard = standard_with_facts();
        cJSON_ReplaceItemInObject(cJSON_GetObjectItemCaseSensitive(proxy_of(standard), "modelVariables"), members[index],
                                  cJSON_CreateString(""));
        char expected[96];
        snprintf(expected, sizeof expected, "/application/proxy/modelVariables/%s", members[index]);
        check_paths(standard, expected, "a blank model variable");
    }
}

#define MODEL_PATH "/application/proxy/modelVariables"
#define SESSION_FACTS                                                                                               \
    "{\"beside\": {\"ACME_START\": \"big\"}, \"window\": {\"variable\": \"ACME_WINDOW\", "  \
    "\"member\": \"size\", \"assumed\": 50, \"stateAs\": \"there\", \"usableFrom\": 9, \"output\": {\"variable\": \"ACME_REPLY\", \"member\": \"reply\", "        \
    "\"below\": 100, \"share\": 0.25, \"most\": 20}, \"compaction\": {\"variable\": \"ACME_SHORTEN\", \"least\": 9, "        \
    "\"kept\": 3, \"unneededFrom\": 40, \"percentVariable\": \"ACME_PERCENT\", \"percentKept\": 2}}, "                       \
    "\"sessionVariables\": {\"default\": true, \"variables\": {\"ACME_QUIET\": \"1\"}}}"

/** A standard declaring what a launch adds to a session as SESSION_FACTS does, a provider known by acme.provider. */
static cJSON *standard_with_session_facts(void) {
    cJSON *standard = standard_with_facts();
    cJSON *facts = parsed(SESSION_FACTS);
    cJSON *variables = cJSON_GetObjectItemCaseSensitive(proxy_of(standard), "modelVariables");
    cJSON_AddItemToObject(variables, "beside", cJSON_DetachItemFromObject(facts, "beside"));
    cJSON_AddItemToObject(variables, "window", cJSON_DetachItemFromObject(facts, "window"));
    cJSON_AddItemToObject(variables, "tiers", parsed("[\"big\", \"small_2\"]"));
    cJSON_AddStringToObject(variables, "ownModels", "acme-");
    cJSON_AddStringToObject(variables, "listing", "/v1/models");
    cJSON_AddItemToObject(proxy_of(standard), "sessionVariables", cJSON_DetachItemFromObject(facts, "sessionVariables"));
    cJSON_AddStringToObject(proxy_of(standard), "providerCapability", "acme.provider");
    cJSON_Delete(facts);
    return standard;
}

/** The issues of that standard once `member` of its proxy, or of the proxy's `owner`, is what json says, NULL for none. */
static void check_session_fact(const char *owner, const char *member, const char *json, const char *expected) {
    cJSON *standard = standard_with_session_facts();
    cJSON *holder = owner == NULL ? proxy_of(standard) : cJSON_GetObjectItemCaseSensitive(proxy_of(standard), owner);
    cJSON_DeleteItemFromObject(holder, member);
    if (json != NULL) {
        cJSON_AddItemToObject(holder, member, parsed(json));
    }
    check_paths(standard, expected, expected);
}

static void accepts_the_variables_a_launch_adds_to_a_session(void) {
    check_paths(standard_with_session_facts(), "", "declared session variables");
}

static void refuses_session_variables_no_launch_could_set(void) {
    check_session_fact(NULL, "providerCapability", NULL, "/application/proxy/providerCapability");
    check_session_fact(NULL, "sessionVariables", "true", "/application/proxy/sessionVariables");
    check_session_fact("sessionVariables", "default", "\"yes\"", "/application/proxy/sessionVariables/default");
    check_session_fact("sessionVariables", "variables", "{\"ACME_QUIET\": 1}", "/application/proxy/sessionVariables/variables");
    check_session_fact("sessionVariables", "onlyWithPlaceholder", "[\"ACME_QUIET\"]", "");
    check_session_fact("sessionVariables", "onlyWithPlaceholder", "[\"ACME_OTHER\"]", "/application/proxy/sessionVariables/onlyWithPlaceholder");
    check_session_fact("sessionVariables", "onlyWithPlaceholder", "\"ACME_QUIET\"", "/application/proxy/sessionVariables/onlyWithPlaceholder");
    check_session_fact("modelVariables", "beside", "{\"\": \"big\"}", "/application/proxy/modelVariables/beside");
    check_session_fact("modelVariables", "window", "{\"variable\": \"\"}",
                       "/application/proxy/modelVariables/window/variable,/application/proxy/modelVariables/window/member,"
                       "/application/proxy/modelVariables/window/stateAs,/application/proxy/modelVariables/window/assumed");
    check_session_fact("modelVariables", "window", "{\"variable\": \"W\", \"member\": \"size\", "
                       "\"assumed\": 50, \"stateAs\": \"there\", \"usableFrom\": \"9\", \"output\": {\"variable\": \"\", \"below\": 0}}",
                       "/application/proxy/modelVariables/window/usableFrom,"
                       "/application/proxy/modelVariables/window/output/variable,"
                       "/application/proxy/modelVariables/window/output/member,"
                       "/application/proxy/modelVariables/window/output/below,"
                       "/application/proxy/modelVariables/window/output/share,"
                       "/application/proxy/modelVariables/window/output/most");
    check_session_fact("modelVariables", "window", "{\"variable\": \"W\", \"member\": \"size\", \"assumed\": 50, "
                       "\"stateAs\": \"there\", \"compaction\": {\"least\": 0, \"kept\": 1.5}}",
                       "/application/proxy/modelVariables/window/compaction/variable,"
                       "/application/proxy/modelVariables/window/compaction/percentVariable,"
                       "/application/proxy/modelVariables/window/compaction/least,"
                       "/application/proxy/modelVariables/window/compaction/kept,"
                       "/application/proxy/modelVariables/window/compaction/unneededFrom,"
                       "/application/proxy/modelVariables/window/compaction/percentKept");
}

#define WINDOW_WITH(assumed, share)                                                                                 \
    "{\"variable\": \"W\", \"member\": \"size\", \"assumed\": " assumed ", \"stateAs\": \"there\", \"output\": "         \
    "{\"variable\": \"R\", \"member\": \"reply\", \"below\": 100, \"share\": " share ", \"most\": 20}}"

/** What the variables could not carry, what a request could not name, and what would replace another part's variable. */
static void refuses_an_odd_declaration_where_it_stands(void) {
    const char *assumed = MODEL_PATH "/window/assumed";
    const char *names[] = {"PATH", "Path", "ACME_URL", "ACME_TOKEN", "ACME_MODEL", "ACME_WINDOW", "ACME_REPLY", "ACME_SHORTEN", "acme_percent", "A=B", "1A"};
    const char *paths[] = {"\"models\"", "\"/v1\\n/models\"", "\"/v1/ models\"", "\"/v1?models\"", "\"/v1#models\""};
    check_session_fact("modelVariables", "window", WINDOW_WITH("50", "5"), MODEL_PATH "/window/output/share");
    check_session_fact("modelVariables", "window", WINDOW_WITH("50", "1"), MODEL_PATH "/window/output/share");
    check_session_fact("modelVariables", "window", WINDOW_WITH("0.5", "0.5"), assumed);
    check_session_fact("modelVariables", "window", WINDOW_WITH("1.5", "0.5"), assumed);
    check_session_fact("modelVariables", "window", WINDOW_WITH("1e300", "0.5"), assumed);
    check_session_fact("modelVariables", "windw", "{}", MODEL_PATH "/windw");
    check_session_fact("modelVariables", "model", "\"A=B\"", MODEL_PATH "/model");
    check_session_fact("modelVariables", "tiers", "[\"a/b\"]", MODEL_PATH "/tiers");
    check_session_fact("sessionVariables", "defualt", "true", "/application/proxy/sessionVariables/defualt");
    for (size_t index = 0; index < sizeof paths / sizeof paths[0]; index++) {
        check_session_fact("modelVariables", "listing", paths[index], MODEL_PATH "/listing");
    }
    for (size_t index = 0; index < sizeof names / sizeof names[0]; index++) {
        char variables[64];
        snprintf(variables, sizeof variables, "{\"%s\": \"1\"}", names[index]);
        check_session_fact("modelVariables", "beside", variables, MODEL_PATH "/beside");
        check_session_fact("sessionVariables", "variables", variables, "/application/proxy/sessionVariables/variables");
    }
}

int main(void) {
    accepts_the_variables_a_launch_adds_to_a_session();
    refuses_session_variables_no_launch_could_set();
    refuses_an_odd_declaration_where_it_stands();
    accepts_declared_proxy_and_entry_facts();
    accepts_an_application_declaring_neither_proxy_nor_entry();
    refuses_a_file_path_outside_what_removal_reverses();
    accepts_a_file_at_the_root_itself_and_a_dotted_name();
    refuses_a_settings_file_outside_what_removal_reverses();
    refuses_an_unknown_placeholder_where_it_is_written();
    refuses_an_unknown_placeholder_inside_a_json_value();
    refuses_a_file_with_both_contents_or_neither();
    refuses_a_setting_with_no_key_or_value();
    refuses_earlier_files_outside_the_roots_or_said_without_words();
    refuses_an_entry_with_no_runs_in_process_answer();
    refuses_blank_proxy_names_naming_each();
    checks_the_token_file_of_an_own_login();
    refuses_an_own_login_called_nothing();
    accepts_own_login_with_no_state_file();
    accepts_declared_model_variables();
    accepts_a_proxy_declaring_no_model_variables();
    refuses_a_tier_model_variable_without_the_tier_placeholder();
    refuses_a_blank_model_variable();
    accepts_a_complete_standard();
    refuses_an_application_with_no_binary_naming_the_member();
    refuses_a_candidate_neither_home_rooted_nor_absolute_naming_its_index();
    accepts_an_absolute_candidate();
    accepts_an_xdg_subdir_that_is_one_portable_name();
    refuses_each_xdg_subdir_that_is_no_portable_name();
    refuses_a_package_neither_a_name_nor_an_object_with_one_naming_its_method();
    refuses_a_minimum_outside_zero_and_one_and_a_background_that_is_no_empty_list();
    refuses_a_value_that_is_not_an_object();
    accepts_a_package_object_with_options_and_with_extra_members();
    refuses_package_options_that_are_not_an_object_naming_the_method();
    refuses_a_method_id_that_is_not_portable();
    refuses_each_binary_that_is_no_portable_name();
    refuses_each_requested_list_that_is_no_list_of_unique_portable_names();
    refuses_a_standard_with_no_plugins_member_naming_it();
    accepts_an_empty_plugins_list();
    refuses_each_plugins_value_that_is_no_list_of_unique_portable_ids();
    names_a_binary_in_its_detail_as_json_writes_it();
    takes_the_override_variable_first();
    takes_the_native_variable_when_there_is_no_override();
    treats_an_empty_variable_as_unset();
    takes_the_first_candidate_that_exists_with_the_user_home_expanded();
    falls_back_to_the_first_candidate_when_none_exists_yet();
    does_not_take_a_candidate_that_is_a_file();
    refuses_a_relative_override_naming_the_variable_and_its_value();
    takes_the_xdg_subdirectory_after_the_native_variable_and_before_the_candidates();
    lets_the_native_variable_win_over_xdg_config_home();
    ignores_a_relative_or_empty_xdg_config_home();
    ignores_xdg_config_home_for_a_home_with_no_xdg_subdir();
    refuses_a_relative_native_variable();
    refuses_a_home_candidate_with_no_user_home_to_expand_against();
    refuses_a_home_that_is_no_standard_home();
    reads_the_standard_an_installed_bundle_carries();
    refuses_an_installed_bundle_that_carries_no_standard();
    return check_summary("loader_test");
}
