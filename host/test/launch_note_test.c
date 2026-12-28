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
    CHECK(runtime_add_launch_note(environment, before, "acme-loader") && host_add_told_lines(environment, told));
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

/** Else a launch inside a launch passes over what the user set, as a proxy they need or headers of their own. */
static void what_a_launch_replaced_is_the_users_own_again_inside_it(void) {
    cJSON *before = cJSON_Parse("{\"NO_PROXY\": \"intra\", \"ACME_HEADERS\": \"mine\", \"ACME_KEY\": \"k\", "
                                "\"ACME_GONE\": \"g\", \"ACME_EMPTY\": \"\"}");
    cJSON *inside = cJSON_Parse("{\"NO_PROXY\": \"intra,local\", \"ACME_HEADERS\": \"ours\", \"ACME_KEY\": \"\", "
                                "\"ACME_EMPTY\": \"full\"}");
    CHECK(runtime_add_launch_note(inside, before, "acme-loader") && runtime_add_launch_note(inside, before, "acme-loader"));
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

static void an_environment_without_a_note_or_with_a_broken_one_is_the_users(void) {
    cJSON *plain = cJSON_Parse("{\"ACME_WINDOW\": \"64000\"}");
    expect_users(plain, "{\"ACME_WINDOW\": \"64000\"}", "no note");
    cJSON_AddStringToObject(plain, RUNTIME_LAUNCH_NOTE, "{\"set\": [");
    expect_users(plain, "{\"ACME_WINDOW\": \"64000\"}", "a broken note");
    cJSON_Delete(plain);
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
    CHECK(runtime_add_launch_note(environment, before, "acme-loader") && host_add_told_lines(environment, told));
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
    an_environment_without_a_note_or_with_a_broken_one_is_the_users();
    what_a_launch_told_is_read_by_its_own_loader_alone();
    return check_summary("launch_note_test");
}
