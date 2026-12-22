#include <stdio.h>
#include <string.h>

#include "entry_template.h"
#include "loader_issues.h"
#include "json_members.h"

#define PATH_LIMIT 128
#define ROOTS_FIX "start it at {{home}} or {{entryRoot}}, with / between segments and no .. segment, so removal can reverse it"
#define KNOWN_FIX "use only home, entryRoot, loaderId, boot, bootedHost, hint and bundles, each as {{name}} or {{json:name}}"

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

static void check_own_login(issue_list *list, const cJSON *own_login) {
    if (!cJSON_IsObject(own_login)) {
        runtime_loader_add_issue(list, "/application/proxy/ownLogin", "ownLogin is not an object", "declare {variables} and optionally stateFile");
        return;
    }
    if (!is_text_list(member(own_login, "variables"))) {
        runtime_loader_add_issue(list, "/application/proxy/ownLogin/variables", "variables is not a list of variable names", "list the variables that carry a login of the application's own, or an empty list");
    }
    check_state_file(list, member(own_login, "stateFile"));
}

#define TIER_PLACEHOLDER "{{TIER}}"

static void check_model_variable(issue_list *list, const cJSON *variables, const char *name, int names_a_tier) {
    const cJSON *declared = member(variables, name);
    if (declared == NULL) {
        return;
    }
    char path[PATH_LIMIT];
    snprintf(path, sizeof path, "/application/proxy/modelVariables/%s", name);
    if (!runtime_json_is_nonempty_text(declared)) {
        runtime_loader_add_issue(list, path, "the variable name is not a non-empty string", "declare the variable name, or leave the member out");
    } else if (names_a_tier && strstr(declared->valuestring, TIER_PLACEHOLDER) == NULL) {
        runtime_loader_add_issue(list, path, "the variable name does not stand for a tier", "include " TIER_PLACEHOLDER " where the tier key in upper case goes");
    }
}

static void check_fixed_variables(issue_list *list, const cJSON *variables, const char *path) {
    int valid = cJSON_IsObject(variables);
    const cJSON *named = valid ? variables : NULL;
    const cJSON *variable;
    cJSON_ArrayForEach(variable, named) {
        valid = valid && variable->string[0] != '\0' && cJSON_IsString(variable);
    }
    if (!valid) {
        runtime_loader_add_issue(list, path, "this is not an object of variable names to texts", "give each variable the text it is set to");
    }
}

static void check_positive_number(issue_list *list, const cJSON *owner, const char *name, const char *owner_path) {
    const cJSON *value = member(owner, name);
    char path[PATH_LIMIT];
    char detail[PATH_LIMIT];
    if (cJSON_IsNumber(value) && value->valuedouble > 0) {
        return;
    }
    snprintf(path, sizeof path, "%s/%s", owner_path, name);
    snprintf(detail, sizeof detail, "%s is not a number above 0", name);
    runtime_loader_add_issue(list, path, detail, "declare it as a number above 0");
}

static void check_output(issue_list *list, const cJSON *output) {
    const char *path = "/application/proxy/modelVariables/window/output";
    require_text(list, output, "variable", path);
    require_text(list, output, "member", path);
    check_positive_number(list, output, "below", path);
    check_positive_number(list, output, "share", path);
    check_positive_number(list, output, "most", path);
}

static void check_window(issue_list *list, const cJSON *window) {
    const char *path = "/application/proxy/modelVariables/window";
    const char *listing = cJSON_GetStringValue(member(window, "listing"));
    require_text(list, window, "variable", path);
    require_text(list, window, "member", path);
    require_text(list, window, "stateAs", path);
    check_positive_number(list, window, "assumed", path);
    if (listing == NULL || listing[0] != '/') {
        runtime_loader_add_issue(list, "/application/proxy/modelVariables/window/listing", "listing is not a path", "name the path the front door lists its models at, starting with /");
    }
    if (member(window, "usableFrom") != NULL) {
        check_positive_number(list, window, "usableFrom", path);
    }
    if (member(window, "output") != NULL) {
        check_output(list, member(window, "output"));
    }
}

static void check_model_variables(issue_list *list, const cJSON *variables) {
    if (variables == NULL) {
        return;
    }
    if (!cJSON_IsObject(variables)) {
        runtime_loader_add_issue(list, "/application/proxy/modelVariables", "modelVariables is not an object", "declare tierModel, tierModelName and model as needed, or leave modelVariables out");
        return;
    }
    check_model_variable(list, variables, "tierModel", 1);
    check_model_variable(list, variables, "tierModelName", 1);
    check_model_variable(list, variables, "model", 0);
    if (member(variables, "beside") != NULL) {
        check_fixed_variables(list, member(variables, "beside"), "/application/proxy/modelVariables/beside");
    }
    if (member(variables, "window") != NULL) {
        check_window(list, member(variables, "window"));
    }
}

/** What asks whether a provider serves the session needs the capability a provider is known by. */
static void check_provider_capability(issue_list *list, const cJSON *proxy) {
    int is_needed = member(proxy, "sessionVariables") != NULL || member(member(proxy, "modelVariables"), "window") != NULL;
    if (is_needed || member(proxy, "providerCapability") != NULL) {
        require_text(list, proxy, "providerCapability", "/application/proxy");
    }
}

static void check_session_variables(issue_list *list, const cJSON *declared) {
    const char *path = "/application/proxy/sessionVariables";
    if (declared == NULL) {
        return;
    }
    if (!cJSON_IsObject(declared)) {
        runtime_loader_add_issue(list, path, "sessionVariables is not an object", "declare {default, variables}, or leave sessionVariables out");
        return;
    }
    if (!cJSON_IsBool(member(declared, "default"))) {
        runtime_loader_add_issue(list, "/application/proxy/sessionVariables/default", "default is not a boolean", "say whether the variables are set for a user who chose nothing");
    }
    check_fixed_variables(list, member(declared, "variables"), "/application/proxy/sessionVariables/variables");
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
    check_model_variables(list, member(proxy, "modelVariables"));
    check_provider_capability(list, proxy);
    check_session_variables(list, member(proxy, "sessionVariables"));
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
}

void runtime_loader_check_application_facts(issue_list *list, const cJSON *application) {
    check_proxy(list, member(application, "proxy"));
    check_entry(list, member(application, "entry"));
}
