#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "program/environment.h"

#include <stdlib.h>

#include "allocation_failure.h"
#include "check.h"
#include "directory_tree.h"
#include "program/cache_files.h"
#include "spisor/allocation.h"
#include "spisor/file.h"
#include "spisor/json_allocation.h"
#include "spisor/path.h"

#if defined(_WIN32)
#define IS_WINDOWS 1
#define ROOT "C:\\"
#define USER_VARIABLE "USERPROFILE"
#define STARTER "boot/spisor-boot.exe"
#else
#define IS_WINDOWS 0
#define ROOT "/"
#define USER_VARIABLE "HOME"
#define STARTER "boot/spisor-boot"
#endif

#define USER ROOT "users/maria"

#define OWN_VARIABLE "SPISOR_ENVIRONMENT_TEST"
/** Above every allocation of one call, of which reading the environment of a build machine takes hundreds. */
#define MOST_ATTEMPTS 10000

static void set_own_variable(const char *value) {
#if defined(_WIN32)
    CHECK(_putenv_s(OWN_VARIABLE, value) == 0);
#else
    CHECK(setenv(OWN_VARIABLE, value, 1) == 0);
#endif
}

/** The environment of pairs, a name and its value in turn, ended by NULL. */
static cJSON *environment_of(const char *const *pairs) {
    cJSON *environment = cJSON_CreateObject();
    for (size_t index = 0; pairs[index] != NULL; index += 2) {
        CHECK(cJSON_AddStringToObject(environment, pairs[index], pairs[index + 1]) != NULL);
    }
    return environment;
}

static char *below(const char *folder, const char *rest) {
    const char *segments[2] = {folder, rest};
    return spisor_path_join(IS_WINDOWS, segments, 2);
}

static const spisor_program_home_place QUILL[] = {
    {"QUILL_FOR_SPISOR", NULL, 0}, {"QUILL_HOME", NULL, 0}, {"XDG_CONFIG_HOME", "quill", 1},
    {NULL, ".quill", 0},           {NULL, ".config/quill", 0}};
#define QUILL_PLACES (sizeof QUILL / sizeof *QUILL)

static void expect_home(const char *const *pairs, const char *folder, const char *rest, const char *label) {
    cJSON *environment = environment_of(pairs);
    cJSON *refusal = NULL;
    char *home = spisor_program_home(environment, QUILL, QUILL_PLACES, &refusal);
    char *expected = below(folder, rest);
    check_text(home, expected, label);
    CHECK(refusal == NULL);
    spisor_memory_release(expected);
    spisor_memory_release(home);
    cJSON_Delete(refusal);
    cJSON_Delete(environment);
}

static void expect_no_home(const char *const *pairs, size_t count, const char *message, const char *fix) {
    cJSON *environment = environment_of(pairs);
    cJSON *refusal = NULL;
    char *home = spisor_program_home(environment, QUILL, count, &refusal);
    CHECK(home == NULL);
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(refusal, "message")), message, "the message");
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(refusal, "fix")), fix, "the fix");
    spisor_memory_release(home);
    cJSON_Delete(refusal);
    cJSON_Delete(environment);
}

static void the_first_variable_that_is_set_names_the_home(void) {
    const char *all[] = {"QUILL_HOME", ROOT "own",     "QUILL_FOR_SPISOR", ROOT "ours", "XDG_CONFIG_HOME",
                         ROOT "xdg",   USER_VARIABLE, USER,               NULL};
    const char *beside_empty[] = {"QUILL_FOR_SPISOR", "", "QUILL_HOME", ROOT "own", USER_VARIABLE, USER, NULL};
    const char *xdg[] = {"XDG_CONFIG_HOME", ROOT "xdg", USER_VARIABLE, USER, NULL};
    const char *relative_xdg[] = {"XDG_CONFIG_HOME", "xdg", USER_VARIABLE, USER, NULL};
    const char *without_a_user[] = {"QUILL_HOME", ROOT "own", NULL};
    expect_home(all, ROOT "ours", ".", "the order of the places, not of the environment");
    expect_home(beside_empty, ROOT "own", ".", "an empty one is not set");
    expect_home(xdg, ROOT "xdg", "quill", "a folder in the one the variable names");
    expect_home(relative_xdg, USER, ".quill", "a relative one that is passed over");
    expect_home(without_a_user, ROOT "own", ".", "nobody's folder is needed");
}

static void in_the_users_folder_it_is_the_one_that_is_there(void) {
    char *user = below(SCRATCH_PATH, "environment-user");
    char *second = below(user, ".config/quill");
    char *first = below(user, ".quill");
    const char *pairs[] = {USER_VARIABLE, user, NULL};
    CHECK(runtime_remove_tree(user) == SPISOR_OK);
    CHECK(spisor_make_directories(second) == SPISOR_OK);
    expect_home(pairs, user, ".config/quill", "the second alone");
    CHECK(spisor_replace_file(first, (const uint8_t *)"", 0) == SPISOR_OK);
    expect_home(pairs, user, ".config/quill", "a file is no folder");
    CHECK(remove(first) == 0 && spisor_make_directories(first) == SPISOR_OK);
    expect_home(pairs, user, ".quill", "both");
    spisor_memory_release(first);
    spisor_memory_release(second);
    spisor_memory_release(user);
}

static void what_names_no_folder_is_refused(void) {
    const char *relative[] = {"QUILL_HOME", "./quill", USER_VARIABLE, USER, NULL};
    const char *relative_user[] = {USER_VARIABLE, "maria", NULL};
    const char *nothing[] = {"PATH", ROOT "bin", NULL};
    expect_no_home(relative, QUILL_PLACES, "QUILL_HOME is \"./quill\", which is a relative path",
                   "set QUILL_HOME to an absolute path, or unset it");
    expect_no_home(relative_user, QUILL_PLACES, USER_VARIABLE " is \"maria\", which is a relative path",
                   "set " USER_VARIABLE " to an absolute path");
    expect_no_home(nothing, QUILL_PLACES, "the folder of your user is not known, since " USER_VARIABLE " names none",
                   "set " USER_VARIABLE " to it");
    expect_no_home(nothing, 2, "QUILL_FOR_SPISOR names no folder", "set QUILL_FOR_SPISOR to an absolute path");
}

static void a_variable_is_found_and_replaced_as_the_system_does(void) {
    const char *pairs[] = {"Path", "one", "EMPTY", "", "OTHER", "kept", NULL};
    cJSON *environment = environment_of(pairs);
    check_text(spisor_program_variable(environment, "EMPTY"), "", "an empty one");
    CHECK(spisor_program_variable(environment, "NOTHING") == NULL);
    CHECK((spisor_program_variable(environment, "PATH") != NULL) == IS_WINDOWS);
    CHECK(spisor_program_set_variable(environment, "PATH", "two"));
    check_text(spisor_program_variable(environment, "PATH"), "two", "the new value");
    CHECK(cJSON_GetArraySize(environment) == (IS_WINDOWS ? 3 : 4));
    CHECK(spisor_program_set_variable(environment, "PATH", spisor_program_variable(environment, "PATH")));
    check_text(spisor_program_variable(environment, "PATH"), "two", "its own value again");
    check_text(spisor_program_variable(environment, "OTHER"), "kept", "another");
    cJSON_Delete(environment);
}

static void a_service_takes_every_variable(void) {
    const char *pairs[] = {"ONE", "1", "EMPTY", "", NULL};
    cJSON *environment = environment_of(pairs);
    size_t count = 0;
    runtime_variable *variables = spisor_program_variables(environment, &count);
    CHECK(variables != NULL && count == 2);
    if (variables != NULL && count == 2) {
        check_text(variables[0].name, "ONE", "the first name");
        check_text(variables[0].value, "1", "the first value");
        check_text(variables[1].value, "", "an empty value");
    }
    spisor_memory_release(variables);
    cJSON_Delete(environment);
}

static void expect_in_cache(char *path, const char *cache, const char *rest) {
    char *expected = below(cache, rest);
    check_text(path, expected, rest);
    spisor_memory_release(expected);
    spisor_memory_release(path);
}

static void an_entry_is_told_what_lies_in_the_cache(void) {
    char *cache = below(SCRATCH_PATH, "environment-no-cache");
    expect_in_cache(spisor_program_starter(cache), cache, STARTER);
    expect_in_cache(spisor_program_set_file(cache), cache, "hosts/spisor-host.json");
    char *fix = spisor_program_mend_fix(cache);
    check_text(fix, "run the install script of the release again", "where no spisor-host is left");
    spisor_memory_release(fix);
    spisor_memory_release(cache);
}

/** One call under a failing allocator: 1 when it answered, 0 when it said that memory ran out. */
typedef int (*failing_call)(void);

static cJSON *failing_environment;

static int home_answers(void) {
    cJSON *refusal = NULL;
    char *home = spisor_program_home(failing_environment, QUILL, QUILL_PLACES, &refusal);
    CHECK(refusal == NULL);
    spisor_memory_release(home);
    return home != NULL;
}

static int refusal_answers(void) {
    static const spisor_program_home_place RELATIVE = {"RELATIVE", NULL, 0};
    cJSON *refusal = NULL;
    CHECK(spisor_program_home(failing_environment, &RELATIVE, 1, &refusal) == NULL);
    int is_answered = refusal != NULL;
    cJSON_Delete(refusal);
    return is_answered;
}

static void a_program_reads_its_own_environment_as_a_copy(void) {
    set_own_variable("first");
    cJSON *environment = spisor_program_own_environment();
    check_text(spisor_program_variable(environment, OWN_VARIABLE), "first", "what the process has");
    CHECK(spisor_program_set_variable(environment, OWN_VARIABLE, "changed"));
    cJSON *again = spisor_program_own_environment();
    check_text(spisor_program_variable(again, OWN_VARIABLE), "first", "the process after its copy was changed");
    set_own_variable("second");
    cJSON *later = spisor_program_own_environment();
    check_text(spisor_program_variable(later, OWN_VARIABLE), "second", "what the process has by then");
    cJSON_Delete(later);
    cJSON_Delete(again);
    cJSON_Delete(environment);
}

static int own_environment_answers(void) {
    cJSON *environment = spisor_program_own_environment();
    int is_read = environment != NULL;
    cJSON_Delete(environment);
    return is_read;
}

static int setting_answers(void) {
    int is_set = spisor_program_set_variable(failing_environment, "CHANGED", "new");
    check_text(spisor_program_variable(failing_environment, "CHANGED"), is_set ? "new" : "old", "all or nothing");
    CHECK(cJSON_GetArraySize(failing_environment) == 3);
    return is_set;
}

static void fail_each_allocation(allocation_failure_mode mode) {
    static const failing_call CALLS[] = {home_answers, refusal_answers, setting_answers, own_environment_answers};
    for (size_t index = 0; index < sizeof CALLS / sizeof *CALLS; index++) {
        const char *pairs[] = {"CHANGED", "old", "RELATIVE", "here", USER_VARIABLE, USER, NULL};
        uint64_t attempt = 1;
        failing_environment = environment_of(pairs);
        for (int is_done = 0; !is_done && attempt < MOST_ATTEMPTS; attempt++) {
            fail_allocation(mode, attempt);
            is_done = CALLS[index]();
            fail_allocation(mode, 0);
        }
        if (attempt <= 2 || attempt >= MOST_ATTEMPTS) {
            fprintf(stderr, "call %d%s: %d attempts\n", (int)index, allocation_failure_mode_name(mode), (int)attempt);
            check_failures++;
        }
        cJSON_Delete(failing_environment);
    }
}

int main(void) {
    spisor_json_use_library_allocator();
    the_first_variable_that_is_set_names_the_home();
    in_the_users_folder_it_is_the_one_that_is_there();
    what_names_no_folder_is_refused();
    a_variable_is_found_and_replaced_as_the_system_does();
    a_service_takes_every_variable();
    an_entry_is_told_what_lies_in_the_cache();
    a_program_reads_its_own_environment_as_a_copy();
    in_every_failure_mode(fail_each_allocation);
    return check_summary("environment_test");
}
