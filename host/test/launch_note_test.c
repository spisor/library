#include <stdio.h>
#include <string.h>

#include "check.h"
#include "launch_note.h"
#include "told_note.h"
#include "spisor/allocation.h"

/**
 * @file
 * A program started inside an application inherits what its launch set, which is not what the user set: a launch inside a
 * launch starts from the user's own environment, and the application's start hook tells what the launch told.
 */

static void expect_users(const cJSON *inside, const char *expected_json, const char *label) {
    cJSON *users = runtime_users_environment(inside);
    cJSON *expected = cJSON_Parse(expected_json);
    if (!cJSON_Compare(users, expected, 1)) {
        char *printed = cJSON_PrintUnformatted(users);
        fprintf(stderr, "%s: expected %s, got %s\n", label, expected_json, printed);
        cJSON_free(printed);
        check_failures++;
    }
    cJSON_Delete(expected);
    cJSON_Delete(users);
}

/** The environment of an application whose launch set ACME_WINDOW and ACME_MODEL beside what the user had. */
static cJSON *inside_a_launch(void) {
    cJSON *before = cJSON_Parse("{\"HOME\": \"/me\", \"ACME_REPLY\": \"5\"}");
    cJSON *environment = cJSON_Parse("{\"HOME\": \"/me\", \"ACME_REPLY\": \"5\", \"ACME_WINDOW\": \"64000\", \"ACME_MODEL\": \"m\"}");
    cJSON *told = cJSON_Parse("[\"spisor: one\\n\", \"spisor: two\\n\"]");
    CHECK(runtime_add_launch_note(environment, before, NULL, "acme-loader") && host_add_told_lines(environment, told));
    cJSON_Delete(told);
    cJSON_Delete(before);
    return environment;
}

static void what_a_launch_set_is_not_the_users_own_inside_it(void) {
    cJSON *inside = inside_a_launch();
    expect_users(inside, "{\"HOME\": \"/me\", \"ACME_REPLY\": \"5\"}", "a launch inside a launch");
    cJSON_ReplaceItemInObject(inside, "ACME_WINDOW", cJSON_CreateString("32000"));
    expect_users(inside, "{\"HOME\": \"/me\", \"ACME_REPLY\": \"5\", \"ACME_WINDOW\": \"32000\"}",
                 "a value the user changed inside");
    cJSON_Delete(inside);
}

/** The note is readable for every program inside the application, so what a launch hid from it must not stand there. */
static void a_secret_is_noted_by_its_name_alone_and_stays_as_the_launch_left_it(void) {
    cJSON *before = cJSON_Parse("{\"HOME\": \"/me\", \"ACME_KEY\": \"users-key\", \"ACME_OLD\": \"users-old\"}");
    cJSON *inside = cJSON_Parse("{\"HOME\": \"/me\", \"ACME_KEY\": \"\", \"ACME_TOKEN\": \"session-token\"}");
    cJSON *secrets = cJSON_Parse("[\"ACME_KEY\", \"ACME_TOKEN\", \"ACME_OLD\", \"HOME\"]");
    CHECK(runtime_add_launch_note(inside, before, secrets, "acme-loader"));
    const char *note = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(inside, RUNTIME_LAUNCH_NOTE));
    check_text(note,
               "{\"changed\":{\"ACME_KEY\":{\"secret\":true},\"ACME_TOKEN\":{\"secret\":true},"
               "\"ACME_OLD\":{\"secret\":true}},"
               "\"loader\":\"acme-loader\"}",
               "the note");
    expect_users(inside, "{\"HOME\": \"/me\", \"ACME_KEY\": \"\", \"ACME_TOKEN\": \"session-token\", \"SPISOR_LAUNCH\": "
                         "\"{\\\"changed\\\":{\\\"ACME_KEY\\\":{\\\"secret\\\":true},\\\"ACME_TOKEN\\\":{\\\"secret\\\":true},"
                         "\\\"ACME_OLD\\\":{\\\"secret\\\":true}}}\"}",
                 "secrets inside a launch, whose names go along");
    cJSON *unrestored = runtime_unrestored_names(inside);
    cJSON *expected = cJSON_Parse("[\"ACME_KEY\", \"ACME_TOKEN\", \"ACME_OLD\"]");
    CHECK(cJSON_Compare(unrestored, expected, 1));
    cJSON_Delete(expected);
    cJSON_Delete(unrestored);
    cJSON_Delete(secrets);
    cJSON_Delete(inside);
    cJSON_Delete(before);
}

/** @implNote The second launch changes nothing of it, and the third would note what it replaces in clear. */
static void a_secret_of_a_launch_around_is_noted_by_its_name_however_deep(void) {
    cJSON *before = cJSON_Parse("{}");
    cJSON *secrets = cJSON_Parse("[\"ACME_KEY\"]");
    cJSON *environment = cJSON_Parse("{\"ACME_KEY\": \"outer-secret\"}");
    CHECK(runtime_add_launch_note(environment, before, secrets, "acme-loader"));
    for (int depth = 0; depth < 2; depth++) {
        cJSON *users = runtime_users_environment(environment);
        cJSON_Delete(environment);
        environment = cJSON_Duplicate(users, 1);
        if (depth == 1) {
            cJSON_ReplaceItemInObject(environment, "ACME_KEY", cJSON_CreateString("inner"));
        }
        CHECK(runtime_add_launch_note(environment, users, NULL, "acme-loader"));
        cJSON_Delete(users);
        check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, RUNTIME_LAUNCH_NOTE)),
                   "{\"changed\":{\"ACME_KEY\":{\"secret\":true}},\"loader\":\"acme-loader\"}", "a launch further in");
    }
    cJSON_Delete(environment);
    cJSON_Delete(secrets);
    cJSON_Delete(before);
}

/** Two variables, where names are told apart by their case, of which only one is the note. */
static void a_users_variable_named_like_the_note_but_for_its_case_stays(void) {
    cJSON *before = cJSON_Parse("{\"spisor_launch\": \"mine\"}");
    cJSON *environment = cJSON_Duplicate(before, 1);
    CHECK(runtime_add_launch_note(environment, before, NULL, "acme-loader"));
    CHECK(runtime_add_launch_note(environment, before, NULL, "acme-loader"));
#if defined(_WIN32)
    CHECK(cJSON_GetArraySize(environment) == 1);
#else
    CHECK(cJSON_GetArraySize(environment) == 2);
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, "spisor_launch")), "mine", "the user's own");
#endif
    CHECK(cJSON_GetObjectItemCaseSensitive(environment, RUNTIME_LAUNCH_NOTE) != NULL);
    cJSON_Delete(environment);
    cJSON_Delete(before);
}

/** Else a launch inside a launch passes over what the user set, as a proxy they need or headers of their own. */
static void what_a_launch_replaced_is_the_users_own_again_inside_it(void) {
    cJSON *before = cJSON_Parse("{\"NO_PROXY\": \"intra\", \"ACME_HEADERS\": \"mine\", \"ACME_KEY\": \"k\", "
                                "\"ACME_GONE\": \"g\", \"ACME_EMPTY\": \"\"}");
    cJSON *inside = cJSON_Parse("{\"NO_PROXY\": \"intra,local\", \"ACME_HEADERS\": \"ours\", \"ACME_KEY\": \"\", "
                                "\"ACME_EMPTY\": \"full\"}");
    CHECK(runtime_add_launch_note(inside, before, NULL, "acme-loader") && runtime_add_launch_note(inside, before, NULL, "acme-loader"));
    expect_users(inside, "{\"NO_PROXY\": \"intra\", \"ACME_HEADERS\": \"mine\", \"ACME_KEY\": \"k\", "
                         "\"ACME_GONE\": \"g\", \"ACME_EMPTY\": \"\"}",
                 "what the launch replaced, emptied and took out");
    cJSON_DeleteItemFromObject(inside, "ACME_KEY");
    cJSON_ReplaceItemInObject(inside, "ACME_HEADERS", cJSON_CreateString("changed inside"));
    cJSON_AddStringToObject(inside, "ACME_GONE", "set inside");
    expect_users(inside, "{\"NO_PROXY\": \"intra\", \"ACME_HEADERS\": \"changed inside\", \"ACME_KEY\": \"k\", "
                         "\"ACME_GONE\": \"set inside\", \"ACME_EMPTY\": \"\"}",
                 "an emptied variable the system passed on as none, and two changed since");
    cJSON_Delete(inside);
    cJSON_Delete(before);
}

static void expect_unrestored(const cJSON *environment, const char *expected_json, const char *label) {
    cJSON *unrestored = runtime_unrestored_names(environment);
    cJSON *expected = cJSON_Parse(expected_json);
    if (!cJSON_Compare(unrestored, expected, 1)) {
        fprintf(stderr, "%s: not what is named to the user\n", label);
        check_failures++;
    }
    cJSON_Delete(expected);
    cJSON_Delete(unrestored);
}

static void an_environment_without_a_note_is_the_users(void) {
    cJSON *plain = cJSON_Parse("{\"ACME_WINDOW\": \"64000\"}");
    expect_users(plain, "{\"ACME_WINDOW\": \"64000\"}", "no note");
    expect_unrestored(plain, "[]", "no note");
    cJSON_AddStringToObject(plain, RUNTIME_LAUNCH_NOTE, "");
    expect_users(plain, "{\"ACME_WINDOW\": \"64000\"}", "an empty note, which a system may make of none");
    expect_unrestored(plain, "[]", "an empty note");
    cJSON_Delete(plain);
}

#define UNREAD_NOTE "{\\\"changed\\\":{},\\\"unreadable\\\":true}"

/** Launches twice inside what noted unreadable: neither may note in clear what may be a secret of the launch around. */
static void expect_names_alone_after(const char *unreadable, const char *label) {
    cJSON *environment = cJSON_Parse("{\"ACME_KEY\": \"outer-secret\", \"ACME_WINDOW\": \"64000\"}");
    cJSON_AddStringToObject(environment, RUNTIME_LAUNCH_NOTE, unreadable);
    expect_users(environment, "{\"ACME_KEY\": \"outer-secret\", \"ACME_WINDOW\": \"64000\", \"SPISOR_LAUNCH\": \"" UNREAD_NOTE "\"}", label);
    expect_unrestored(environment, "[\"SPISOR_LAUNCH\"]", label);
    static const char *const REPLACED[] = {"ACME_WINDOW", "ACME_KEY"};
    static const char *const UNRESTORED[] = {"[\"SPISOR_LAUNCH\"]", "[\"ACME_WINDOW\"]"};
    static const char *const NOTES[] = {
        "{\"changed\":{\"ACME_WINDOW\":{\"secret\":true}},\"unread\":true,\"loader\":\"acme-loader\"}",
        "{\"changed\":{\"ACME_WINDOW\":{\"secret\":true},\"ACME_KEY\":{\"secret\":true}},\"unread\":true,\"loader\":\"acme-loader\"}"};
    for (size_t depth = 0; depth < 2; depth++) {
        cJSON *users = runtime_users_environment(environment);
        expect_unrestored(users, UNRESTORED[depth], "what a launch tells from the environment its session keeps");
        cJSON_Delete(environment);
        environment = cJSON_Duplicate(users, 1);
        cJSON_ReplaceItemInObject(environment, REPLACED[depth], cJSON_CreateString("inner"));
        CHECK(runtime_add_launch_note(environment, users, NULL, "acme-loader"));
        check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, RUNTIME_LAUNCH_NOTE)), NOTES[depth], label);
        cJSON_Delete(users);
    }
    expect_unrestored(environment, "[\"ACME_WINDOW\", \"ACME_KEY\"]", "the note is told of once");
    cJSON_Delete(environment);
}

static void beside_a_note_nobody_can_read_names_alone_are_noted(void) {
    static const char *const UNREADABLE[] = {"{\"set\": [", "{\"changed\": [{\"set\": \"64000\"}]}", "{\"changed\": \"ACME_WINDOW\"}",
                                             "{\"changed\": {\"ACME_KEY\": \"outer-secret\"}}", "{}", "[1]", "3"};
    for (size_t index = 0; index < sizeof UNREADABLE / sizeof *UNREADABLE; index++) {
        expect_names_alone_after(UNREADABLE[index], UNREADABLE[index]);
    }
    static char nested[10001];
    memset(nested, '[', 5000);
    memset(nested + 5000, ']', 5000);
    expect_names_alone_after(nested, "a note nested 5,000 deep");
}

static void what_a_launch_told_is_read_by_its_own_loader_alone(void) {
    cJSON *inside = inside_a_launch();
    char *told = host_told_at_launch(inside, "acme-loader");
    check_text(told, "spisor: one\nspisor: two\n", "what was told");
    CHECK(host_told_at_launch(inside, "other-loader") == NULL);
    spisor_memory_release(told);
    cJSON_Delete(inside);
}

/** One variable too long keeps the application from starting at all. */
static void what_was_told_is_noted_up_to_a_few_thousand_bytes_and_the_rest_counted(void) {
    cJSON *before = cJSON_CreateObject();
    cJSON *environment = cJSON_CreateObject();
    cJSON *told = cJSON_CreateArray();
    for (int index = 0; index < 500; index++) {
        char line[128];
        snprintf(line, sizeof line, "spisor: line %03d %080d\n", index, 0);
        cJSON_AddItemToArray(told, cJSON_CreateString(line));
    }
    CHECK(runtime_add_launch_note(environment, before, NULL, "acme-loader") && host_add_told_lines(environment, told));
    CHECK(strlen(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(environment, RUNTIME_LAUNCH_NOTE))) < 5000);
    char *noted = host_told_at_launch(environment, "acme-loader");
    size_t lines = 0;
    for (const char *at = noted; *at != '\0'; at++) {
        lines += *at == '\n';
    }
    char expected[64];
    snprintf(expected, sizeof expected, "\nspisor: and %u more\n", (unsigned)(500 - (lines - 1)));
    CHECK(strncmp(noted, "spisor: line 000 ", 17) == 0);
    CHECK(strlen(noted) > strlen(expected) && check_text(noted + strlen(noted) - strlen(expected), expected, "the last line"));
    spisor_memory_release(noted);
    cJSON_Delete(told);
    cJSON_Delete(environment);
    cJSON_Delete(before);
}

int main(void) {
    what_was_told_is_noted_up_to_a_few_thousand_bytes_and_the_rest_counted();
    what_a_launch_set_is_not_the_users_own_inside_it();
    what_a_launch_replaced_is_the_users_own_again_inside_it();
    a_secret_is_noted_by_its_name_alone_and_stays_as_the_launch_left_it();
    a_secret_of_a_launch_around_is_noted_by_its_name_however_deep();
    an_environment_without_a_note_is_the_users();
    beside_a_note_nobody_can_read_names_alone_are_noted();
    a_users_variable_named_like_the_note_but_for_its_case_stays();
    what_a_launch_told_is_read_by_its_own_loader_alone();
    return check_summary("launch_note_test");
}
