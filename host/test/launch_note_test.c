#include <stdio.h>
#include <string.h>

#include "check.h"
#include "launch_note.h"
#include "spisor/allocation.h"

/**
 * @file
 * A program started inside an application inherits what its launch set, which is not what the user set: a launch inside a
 * launch starts from the user's own environment, and the application's start hook tells what the launch told.
 */

static void expect_users(const cJSON *inside, const char *expected_json, const char *label) {
    cJSON *users = host_users_environment(inside);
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
    CHECK(host_add_launch_note(environment, before, "acme-loader", told));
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

static void an_environment_without_a_note_or_with_a_broken_one_is_the_users(void) {
    cJSON *plain = cJSON_Parse("{\"ACME_WINDOW\": \"64000\"}");
    expect_users(plain, "{\"ACME_WINDOW\": \"64000\"}", "no note");
    cJSON_AddStringToObject(plain, HOST_LAUNCH_NOTE, "{\"set\": [");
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

int main(void) {
    what_a_launch_set_is_not_the_users_own_inside_it();
    an_environment_without_a_note_or_with_a_broken_one_is_the_users();
    what_a_launch_told_is_read_by_its_own_loader_alone();
    return check_summary("launch_note_test");
}
