#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "entry_template.h"
#include "loader_issues.h"
#include "json_members.h"

#define PATH_LIMIT 128
#define ROOTS_FIX "start it at {{home}} or {{entryRoot}}, with / between segments and no .. segment, so removal can reverse it"
#define KNOWN_FIX "use only home, entryRoot, loaderId, boot, bootedHost, hint, languageHost and bundles, each as {{name}} or {{json:name}}"

static const char *const ROOTS[] = {"{{home}}", "{{entryRoot}}"};

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static void require_text(issue_list *list, const cJSON *owner, const char *name, const char *owner_path) {
    if (runtime_json_is_nonempty_text(member(owner, name))) {
        return;
    }
    char path[PATH_LIMIT];
    char detail[PATH_LIMIT];
    snprintf(path, sizeof path, "%s/%s", owner_path, name);
    snprintf(detail, sizeof detail, "%s is not a non-empty string", name);
    runtime_loader_add_issue(list, path, detail, "declare it as a non-empty string");
}

static void check_state_file(issue_list *list, const cJSON *state_file) {
    if (state_file == NULL) {
        return;
    }
    const char *path = "/application/proxy/ownLogin/stateFile";
    if (!cJSON_IsObject(state_file)) {
        runtime_loader_add_issue(list, path, "stateFile is not an object", "declare {name, member} and optionally directoryVariable, or leave it out");
        return;
    }
    require_text(list, state_file, "name", path);
    require_text(list, state_file, "member", path);
    if (member(state_file, "directoryVariable") != NULL) {
        require_text(list, state_file, "directoryVariable", path);
    }
    if (member(state_file, "keyMember") != NULL) {
        require_text(list, state_file, "keyMember", path);
    }
}

static int is_text_list(const cJSON *value) {
    if (!cJSON_IsArray(value)) {
        return 0;
    }
    const cJSON *item;
    cJSON_ArrayForEach(item, value) {
        if (!runtime_json_is_nonempty_text(item)) {
            return 0;
        }
    }
    return 1;
}

static void check_text_list(issue_list *list, const cJSON *owner, const char *name, const char *fix, const char *owner_path) {
    char path[PATH_LIMIT];
    char detail[PATH_LIMIT];
    if (is_text_list(member(owner, name))) {
        return;
    }
    snprintf(path, sizeof path, "%s/%s", owner_path, name);
    snprintf(detail, sizeof detail, "%s is not a list of names", name);
    runtime_loader_add_issue(list, path, detail, fix);
}

static void check_token_file(issue_list *list, const cJSON *token_file) {
    const char *path = "/application/proxy/ownLogin/tokenFile";
    if (token_file == NULL) {
        return;
    }
    if (!cJSON_IsObject(token_file)) {
        runtime_loader_add_issue(list, path, "tokenFile is not an object", "declare {directory, name, member, tokens} and optionally directoryVariables and notOn, or leave it out");
        return;
    }
    require_text(list, token_file, "directory", path);
    require_text(list, token_file, "name", path);
    require_text(list, token_file, "member", path);
    if (member(token_file, "tokens") == NULL || cJSON_GetArraySize(member(token_file, "tokens")) == 0) {
        runtime_loader_add_issue(list, "/application/proxy/ownLogin/tokenFile/tokens", "tokens names no token", "list the members that hold a token");
    } else {
        check_text_list(list, token_file, "tokens", "list the members that hold a token", path);
    }
    if (member(token_file, "directoryVariables") != NULL) {
        check_text_list(list, token_file, "directoryVariables", "list the variables that name the file's directory, or leave it out", path);
    }
    if (member(token_file, "notOn") != NULL) {
        check_text_list(list, token_file, "notOn", "list the systems the file is not read on, or leave it out", path);
    }
}

static void check_own_login(issue_list *list, const cJSON *own_login) {
    if (!cJSON_IsObject(own_login)) {
        runtime_loader_add_issue(list, "/application/proxy/ownLogin", "ownLogin is not an object", "declare {variables} and optionally label, stateFile and tokenFile");
        return;
    }
    if (!is_text_list(member(own_login, "variables"))) {
        runtime_loader_add_issue(list, "/application/proxy/ownLogin/variables", "variables is not a list of variable names", "list the variables that carry a login of the application's own, or an empty list");
    }
    if (member(own_login, "label") != NULL) {
        require_text(list, own_login, "label", "/application/proxy/ownLogin");
    }
    check_state_file(list, member(own_login, "stateFile"));
    check_token_file(list, member(own_login, "tokenFile"));
}

#define TIER_PLACEHOLDER "{{TIER}}"
#define MODEL_VARIABLES "/application/proxy/modelVariables"
#define SESSION_VARIABLES "/application/proxy/sessionVariables"
#define VARIABLE_FIX "name it with letters, digits and _ alone, the first no digit"
#define LARGEST_COUNT 1e15

static int is_letter(char character) {
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') || character == '_';
}

static int is_digit(char character) {
    return character >= '0' && character <= '9';
}

/** Whether name is a word of letters, digits and _, one that names a tier holding placeholders beside them. */
static int is_word(const char *name, int may_name_a_tier) {
    const char *at = name;
    if (is_digit(*at) || *at == '\0') {
        return 0;
    }
    while (*at != '\0') {
        int is_placeholder = may_name_a_tier && strncmp(at, TIER_PLACEHOLDER, strlen(TIER_PLACEHOLDER)) == 0;
        if (!is_placeholder && !is_letter(*at) && !is_digit(*at)) {
            return 0;
        }
        at += is_placeholder ? strlen(TIER_PLACEHOLDER) : 1;
    }
    return 1;
}

static void add_member_issue(issue_list *list, const char *owner_path, const char *name, const char *problem,
                             const char *fix) {
    char path[PATH_LIMIT * 2];
    char detail[PATH_LIMIT * 2];
    snprintf(path, sizeof path, "%s/%.100s", owner_path, name);
    snprintf(detail, sizeof detail, "%.100s %s", name, problem);
    runtime_loader_add_issue(list, path, detail, fix);
}

/** Refuses each member of owner that `known`, ended by NULL, does not name, so a misspelt one is never passed over. */
static void check_known_members(issue_list *list, const cJSON *owner, const char *const *known, const char *owner_path) {
    const cJSON *held;
    cJSON_ArrayForEach(held, owner) {
        int is_known = 0;
        for (size_t index = 0; known[index] != NULL; index++) {
            is_known |= strcmp(known[index], held->string) == 0;
        }
        if (!is_known) {
            add_member_issue(list, owner_path, held->string, "is no member read here", "correct its spelling, or leave it out");
        }
    }
}

static void check_variable_name(issue_list *list, const cJSON *owner, const char *name, const char *owner_path) {
    const char *variable = cJSON_GetStringValue(member(owner, name));
    if (variable == NULL || !is_word(variable, 0)) {
        add_member_issue(list, owner_path, name, "names no variable", VARIABLE_FIX);
    }
}

static void check_model_variable(issue_list *list, const cJSON *variables, const char *name, int names_a_tier) {
    const cJSON *declared = member(variables, name);
    const char *variable = cJSON_GetStringValue(declared);
    if (declared == NULL) {
        return;
    }
    if (variable == NULL || !is_word(variable, names_a_tier)) {
        add_member_issue(list, MODEL_VARIABLES, name, "names no variable", VARIABLE_FIX);
    } else if (names_a_tier && strstr(variable, TIER_PLACEHOLDER) == NULL) {
        add_member_issue(list, MODEL_VARIABLES, name, "does not stand for a tier", "include " TIER_PLACEHOLDER " where the tier key in upper case goes");
    }
}

static int equals_ignoring_case(const char *left, const char *right) {
    for (; *left != '\0' && *right != '\0'; left++, right++) {
        if (tolower((unsigned char)*left) != tolower((unsigned char)*right)) {
            return 0;
        }
    }
    return *left == *right;
}

/** Whether name is a variable a launch hands in another way, or one a program is found by. */
static int is_reserved_variable(const cJSON *proxy, const char *name) {
    const cJSON *variables = member(proxy, "modelVariables");
    const cJSON *window = member(variables, "window");
    const cJSON *compaction = member(window, "compaction");
    const char *reserved[8] = {"PATH", cJSON_GetStringValue(member(proxy, "baseUrlVariable")),
                               cJSON_GetStringValue(member(member(proxy, "placeholder"), "variable")),
                               cJSON_GetStringValue(member(variables, "model")),
                               cJSON_GetStringValue(member(window, "variable")),
                               cJSON_GetStringValue(member(member(window, "output"), "variable")),
                               cJSON_GetStringValue(member(compaction, "variable")),
                               cJSON_GetStringValue(member(compaction, "percentVariable"))};
    for (size_t index = 0; index < sizeof reserved / sizeof reserved[0]; index++) {
        if (reserved[index] != NULL && equals_ignoring_case(reserved[index], name)) {
            return 1;
        }
    }
    return 0;
}

static void check_fixed_variables(issue_list *list, const cJSON *proxy, const cJSON *variables, const char *path) {
    int valid = cJSON_IsObject(variables);
    const cJSON *named = valid ? variables : NULL;
    const cJSON *variable;
    cJSON_ArrayForEach(variable, named) {
        valid = valid && is_word(variable->string, 0) && !is_reserved_variable(proxy, variable->string) &&
                cJSON_IsString(variable);
    }
    if (!valid) {
        runtime_loader_add_issue(list, path, "this is not an object of variable names to texts",
                                 "give each variable the text it is set to, and leave out PATH and those declared elsewhere in the proxy");
    }
}

static void check_count(issue_list *list, const cJSON *owner, const char *name, const char *owner_path) {
    const cJSON *value = member(owner, name);
    if (!cJSON_IsNumber(value) || value->valuedouble < 1 || value->valuedouble > LARGEST_COUNT ||
        floor(value->valuedouble) != value->valuedouble) {
        add_member_issue(list, owner_path, name, "is no whole number of tokens", "declare it as a whole number from 1 up");
    }
}

static void check_share(issue_list *list, const cJSON *output, const char *owner_path) {
    const cJSON *share = member(output, "share");
    if (!cJSON_IsNumber(share) || !(share->valuedouble > 0 && share->valuedouble < 1)) {
        add_member_issue(list, owner_path, "share", "is no part of a window", "declare it as a number between 0 and 1");
    }
}

static void check_output(issue_list *list, const cJSON *output) {
    static const char *const known[] = {"variable", "member", "below", "share", "most", NULL};
    const char *path = MODEL_VARIABLES "/window/output";
    check_known_members(list, output, known, path);
    check_variable_name(list, output, "variable", path);
    require_text(list, output, "member", path);
    check_count(list, output, "below", path);
    check_share(list, output, path);
    check_count(list, output, "most", path);
}

static void check_compaction(issue_list *list, const cJSON *compaction) {
    static const char *const known[] = {"variable", "least", "kept", "unneededFrom", "percentVariable", "percentKept", NULL};
    const char *path = MODEL_VARIABLES "/window/compaction";
    check_known_members(list, compaction, known, path);
    check_variable_name(list, compaction, "variable", path);
    check_variable_name(list, compaction, "percentVariable", path);
    check_count(list, compaction, "least", path);
    check_count(list, compaction, "kept", path);
    check_count(list, compaction, "unneededFrom", path);
    check_count(list, compaction, "percentKept", path);
}

static void check_window(issue_list *list, const cJSON *window) {
    static const char *const known[] = {"variable", "member", "stateAs", "assumed", "usableFrom", "output", "compaction", NULL};
    const char *path = MODEL_VARIABLES "/window";
    check_known_members(list, window, known, path);
    check_variable_name(list, window, "variable", path);
    require_text(list, window, "member", path);
    require_text(list, window, "stateAs", path);
    check_count(list, window, "assumed", path);
    if (member(window, "usableFrom") != NULL) {
        check_count(list, window, "usableFrom", path);
    }
    if (member(window, "output") != NULL) {
        check_output(list, member(window, "output"));
    }
    if (member(window, "compaction") != NULL) {
        check_compaction(list, member(window, "compaction"));
    }
}

/** Whether text is a path as a url takes it: from / on, visible ASCII alone, and no query or fragment. */
static int is_url_path(const char *text) {
    if (text == NULL || text[0] != '/') {
        return 0;
    }
    for (const char *at = text; *at != '\0'; at++) {
        if (*at <= ' ' || *at >= 0x7f || *at == '?' || *at == '#') {
            return 0;
        }
    }
    return 1;
}

/** What is asked of the front door's listing needs its path. */
static void check_listing(issue_list *list, const cJSON *variables) {
    const cJSON *listing = member(variables, "listing");
    int is_needed = member(variables, "tiers") != NULL || member(variables, "window") != NULL;
    if ((is_needed || listing != NULL) && !is_url_path(cJSON_GetStringValue(listing))) {
        add_member_issue(list, MODEL_VARIABLES, "listing", "is not a path",
                         "name the path the front door lists its models at, starting with /, in visible ASCII");
    }
}

static void check_tiers(issue_list *list, const cJSON *variables) {
    const cJSON *tiers = member(variables, "tiers");
    const cJSON *tier;
    int valid = tiers == NULL || (cJSON_IsArray(tiers) && member(variables, "tierModel") != NULL);
    cJSON_ArrayForEach(tier, tiers) {
        valid = valid && cJSON_IsString(tier) && is_word(tier->valuestring, 0);
    }
    if (!valid) {
        add_member_issue(list, MODEL_VARIABLES, "tiers", "is not a list of tiers beside a tierModel",
                         "list the application's tiers, each " VARIABLE_FIX ", and declare tierModel");
    }
}

static void check_model_variables(issue_list *list, const cJSON *proxy) {
    static const char *const known[] = {"tierModel", "tierModelName", "model", "tiers", "ownModels",
                                        "listing", "beside", "window", NULL};
    const cJSON *variables = member(proxy, "modelVariables");
    if (variables == NULL) {
        return;
    }
    if (!cJSON_IsObject(variables)) {
        runtime_loader_add_issue(list, MODEL_VARIABLES, "modelVariables is not an object", "declare tierModel, tierModelName and model as needed, or leave modelVariables out");
        return;
    }
    check_known_members(list, variables, known, MODEL_VARIABLES);
    check_model_variable(list, variables, "tierModel", 1);
    check_model_variable(list, variables, "tierModelName", 1);
    check_model_variable(list, variables, "model", 0);
    check_tiers(list, variables);
    check_listing(list, variables);
    if (member(variables, "ownModels") != NULL) {
        require_text(list, variables, "ownModels", MODEL_VARIABLES);
    }
    if (member(variables, "beside") != NULL) {
        check_fixed_variables(list, proxy, member(variables, "beside"), MODEL_VARIABLES "/beside");
    }
    if (member(variables, "window") != NULL) {
        check_window(list, member(variables, "window"));
    }
}

/** What asks whether a provider serves the session needs the capability a provider is known by. */
static void check_provider_capability(issue_list *list, const cJSON *proxy) {
    const cJSON *variables = member(proxy, "modelVariables");
    int is_needed = member(proxy, "sessionVariables") != NULL || member(variables, "window") != NULL ||
                    member(variables, "tiers") != NULL;
    if (is_needed || member(proxy, "providerCapability") != NULL) {
        require_text(list, proxy, "providerCapability", "/application/proxy");
    }
}

/** Whether names is an array of names of variables. */
static int are_names_of(const cJSON *names, const cJSON *variables) {
    int valid = cJSON_IsArray(names);
    const cJSON *name;
    cJSON_ArrayForEach(name, names) {
        valid = valid && cJSON_IsString(name) && member(variables, name->valuestring) != NULL;
    }
    return valid;
}

static void check_placeholder_names(issue_list *list, const cJSON *proxy, const cJSON *declared) {
    const cJSON *names = member(declared, "onlyWithPlaceholder");
    if (names == NULL) {
        return;
    }
    if (!are_names_of(names, member(declared, "variables"))) {
        runtime_loader_add_issue(list, SESSION_VARIABLES "/onlyWithPlaceholder", "this is not a list of names out of variables",
                                 "name the variables that are set by default only for an application handed the placeholder");
    } else if (member(proxy, "placeholder") == NULL) {
        runtime_loader_add_issue(list, SESSION_VARIABLES "/onlyWithPlaceholder", "the proxy declares no placeholder",
                                 "declare application.proxy.placeholder, or leave onlyWithPlaceholder out");
    }
}

static void check_session_variables(issue_list *list, const cJSON *proxy) {
    static const char *const known[] = {"default", "variables", "onlyWithPlaceholder", NULL};
    const cJSON *declared = member(proxy, "sessionVariables");
    if (declared == NULL) {
        return;
    }
    if (!cJSON_IsObject(declared)) {
        runtime_loader_add_issue(list, SESSION_VARIABLES, "sessionVariables is not an object", "declare {default, variables, onlyWithPlaceholder?}, or leave sessionVariables out");
        return;
    }
    check_known_members(list, declared, known, SESSION_VARIABLES);
    if (!cJSON_IsBool(member(declared, "default"))) {
        runtime_loader_add_issue(list, SESSION_VARIABLES "/default", "default is not a boolean", "say whether the variables are set for a user who chose nothing");
    }
    check_fixed_variables(list, proxy, member(declared, "variables"), SESSION_VARIABLES "/variables");
    check_placeholder_names(list, proxy, declared);
}

static void check_proxy(issue_list *list, const cJSON *proxy) {
    if (proxy == NULL) {
        return;
    }
    if (!cJSON_IsObject(proxy)) {
        runtime_loader_add_issue(list, "/application/proxy", "proxy is not an object", "declare baseUrlVariable, placeholder and ownLogin, or leave proxy out");
        return;
    }
    require_text(list, proxy, "baseUrlVariable", "/application/proxy");
    const cJSON *placeholder = member(proxy, "placeholder");
    if (cJSON_IsObject(placeholder)) {
        require_text(list, placeholder, "variable", "/application/proxy/placeholder");
        if (!cJSON_IsString(member(placeholder, "authorizationPrefix"))) {
            runtime_loader_add_issue(list, "/application/proxy/placeholder/authorizationPrefix",
                                     "authorizationPrefix is not a string",
                                     "declare the text the application writes before the variable's value in its "
                                     "authorization, such as \"Bearer \", or \"\" for none");
        }
    } else {
        runtime_loader_add_issue(list, "/application/proxy/placeholder", "placeholder is not an object", "declare {variable, authorizationPrefix}");
    }
    check_own_login(list, member(proxy, "ownLogin"));
    check_model_variables(list, proxy);
    check_provider_capability(list, proxy);
    check_session_variables(list, proxy);
}

static int starts_at_a_root(const char *text) {
    for (size_t index = 0; index < sizeof ROOTS / sizeof ROOTS[0]; index++) {
        size_t length = strlen(ROOTS[index]);
        if (strncmp(text, ROOTS[index], length) == 0 && (text[length] == '\0' || text[length] == '/')) {
            return 1;
        }
    }
    return 0;
}

static int has_a_climbing_segment(const char *text) {
    for (const char *segment = text; segment != NULL; segment = strchr(segment, '/')) {
        segment += *segment == '/';
        size_t length = strcspn(segment, "/");
        if (length == 2 && strncmp(segment, "..", 2) == 0) {
            return 1;
        }
    }
    return 0;
}

static int is_reversible_path(const cJSON *value) {
    return runtime_json_is_nonempty_text(value) && strchr(value->valuestring, '\\') == NULL &&
           starts_at_a_root(value->valuestring) && !has_a_climbing_segment(value->valuestring) &&
           runtime_entry_template_is_known(value->valuestring);
}

static void require_path(issue_list *list, const cJSON *value, const char *path) {
    if (!is_reversible_path(value)) {
        runtime_loader_add_issue(list, path, "this path is not one removal can reverse", ROOTS_FIX);
    }
}

/** Whether every string inside value is a known template; a member's name is written as it stands. */
static int templates_are_known(const cJSON *value) {
    if (cJSON_IsString(value)) {
        return runtime_entry_template_is_known(value->valuestring);
    }
    const cJSON *child;
    cJSON_ArrayForEach(child, value) {
        if (!templates_are_known(child)) {
            return 0;
        }
    }
    return 1;
}

static void require_known(issue_list *list, const cJSON *value, const char *path) {
    if (!templates_are_known(value)) {
        runtime_loader_add_issue(list, path, "this names a placeholder that does not exist", KNOWN_FIX);
    }
}

static void check_file_content(issue_list *list, const cJSON *file, const char *file_path) {
    const cJSON *json = member(file, "json");
    const cJSON *text = member(file, "text");
    char path[PATH_LIMIT + 8];
    if ((json == NULL) == (text == NULL)) {
        runtime_loader_add_issue(list, file_path, "a file declares exactly one of json and text", "give the file a json value or a text, not both");
    } else if (json != NULL) {
        snprintf(path, sizeof path, "%s/json", file_path);
        require_known(list, json, path);
    } else if (!cJSON_IsString(text)) {
        snprintf(path, sizeof path, "%s/text", file_path);
        runtime_loader_add_issue(list, path, "text is not a string", "give the file's content as a string");
    } else {
        snprintf(path, sizeof path, "%s/text", file_path);
        require_known(list, text, path);
    }
}

static void check_file(issue_list *list, const cJSON *file, int index) {
    char file_path[PATH_LIMIT];
    char path[PATH_LIMIT + 8];
    snprintf(file_path, sizeof file_path, "/application/entry/files/%d", index);
    snprintf(path, sizeof path, "%s/path", file_path);
    require_path(list, member(file, "path"), path);
    check_file_content(list, file, file_path);
}

static void check_setting(issue_list *list, const cJSON *setting, int index) {
    char setting_path[PATH_LIMIT];
    char path[PATH_LIMIT + 8];
    snprintf(setting_path, sizeof setting_path, "/application/entry/settings/%d", index);
    snprintf(path, sizeof path, "%s/file", setting_path);
    require_path(list, member(setting, "file"), path);
    snprintf(path, sizeof path, "%s/key", setting_path);
    const cJSON *key = member(setting, "key");
    if (!is_text_list(key) || key->child == NULL) {
        runtime_loader_add_issue(list, path, "key is not a list of member names", "name the path of the settings member as a non-empty list of strings");
    } else {
        require_known(list, key, path);
    }
    snprintf(path, sizeof path, "%s/value", setting_path);
    const cJSON *value = member(setting, "value");
    if (value == NULL) {
        runtime_loader_add_issue(list, path, "the setting has no value", "give the setting the value it writes");
    } else {
        require_known(list, value, path);
    }
}

typedef void (*item_check)(issue_list *list, const cJSON *item, int index);

static void check_list(issue_list *list, const cJSON *items, const char *name, item_check check) {
    char path[PATH_LIMIT];
    snprintf(path, sizeof path, "/application/entry/%s", name);
    if (!cJSON_IsArray(items)) {
        runtime_loader_add_issue(list, path, "this is not a list", "declare it as a list, empty when there is nothing to write");
        return;
    }
    int index = 0;
    const cJSON *item;
    cJSON_ArrayForEach(item, items) {
        check(list, item, index++);
    }
}

static void check_directory(issue_list *list, const cJSON *directory, int index) {
    char path[PATH_LIMIT];
    snprintf(path, sizeof path, "/application/entry/directories/%d", index);
    require_path(list, directory, path);
}

static void check_earlier_path(issue_list *list, const cJSON *earlier, int index) {
    char path[PATH_LIMIT];
    snprintf(path, sizeof path, "/application/entry/earlier/paths/%d", index);
    if (!is_reversible_path(earlier)) {
        runtime_loader_add_issue(list, path, "this path does not stay below a folder of the application", ROOTS_FIX);
    }
}

static void check_earlier(issue_list *list, const cJSON *earlier) {
    if (earlier == NULL) {
        return;
    }
    if (!cJSON_IsString(member(earlier, "message")) || !cJSON_IsString(member(earlier, "fix"))) {
        runtime_loader_add_issue(list, "/application/entry/earlier", "message or fix is not text",
                                 "say in message what the files are and in fix what the user can do about them");
    }
    check_list(list, member(earlier, "paths"), "earlier/paths", check_earlier_path);
}

static void check_entry(issue_list *list, const cJSON *entry) {
    if (entry == NULL) {
        return;
    }
    if (!cJSON_IsObject(entry)) {
        runtime_loader_add_issue(list, "/application/entry", "entry is not an object", "declare runsInProcess, directories, files and settings, or leave entry out");
        return;
    }
    if (!cJSON_IsBool(member(entry, "runsInProcess"))) {
        runtime_loader_add_issue(list, "/application/entry/runsInProcess", "runsInProcess is not a boolean", "say whether the entry runs the loader's host inside the application's own process");
    }
    check_list(list, member(entry, "directories"), "directories", check_directory);
    check_list(list, member(entry, "files"), "files", check_file);
    check_list(list, member(entry, "settings"), "settings", check_setting);
    check_earlier(list, member(entry, "earlier"));
}

void runtime_loader_check_application_facts(issue_list *list, const cJSON *application) {
    check_proxy(list, member(application, "proxy"));
    check_entry(list, member(application, "entry"));
}
