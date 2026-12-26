#include <string.h>

#include "check.h"
#include "paths.h"
#include "program/layer_json.h"

/**
 * @file
 * The host turns a layer's or a session's variables into the environment it starts a child with, and keeps the first of
 * a name given twice: twice as the OS compares names, so off Windows http_proxy beside HTTP_PROXY is two variables.
 */

static const char *value_of(const cJSON *environment, const char *name) {
    return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, name));
}

static void it_keeps_names_that_differ_only_in_case_off_windows(void) {
    static const runtime_variable variables[2] = {{"HTTP_PROXY", "http://upper"}, {"http_proxy", "http://lower"}};
    cJSON *environment = program_variables_json(variables, 2);
    CHECK(environment != NULL);
    CHECK(value_of(environment, "HTTP_PROXY") != NULL && strcmp(value_of(environment, "HTTP_PROXY"), "http://upper") == 0);
    if (RUNTIME_HOST_IS_WINDOWS) {
        CHECK(cJSON_GetArraySize(environment) == 1);
    } else {
        CHECK(value_of(environment, "http_proxy") != NULL &&
              strcmp(value_of(environment, "http_proxy"), "http://lower") == 0);
    }
    cJSON_Delete(environment);
}

/** On Windows a name given twice in a case only CompareStringOrdinal folds, beyond ASCII, is still one variable. */
static void it_keeps_one_of_a_name_given_twice_beyond_ascii_on_windows(void) {
    static const runtime_variable variables[2] = {{"\xC3\xA9T\xC3\x89", "first"}, {"\xC3\x89T\xC3\xA9", "second"}};
    cJSON *environment = program_variables_json(variables, 2);
    CHECK(environment != NULL);
    CHECK(cJSON_GetArraySize(environment) == (RUNTIME_HOST_IS_WINDOWS ? 1 : 2));
    cJSON_Delete(environment);
}

int main(void) {
    it_keeps_names_that_differ_only_in_case_off_windows();
    it_keeps_one_of_a_name_given_twice_beyond_ascii_on_windows();
    return check_summary("variables_json_test");
}
