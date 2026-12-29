#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#define CURRENT_PROCESS_ID _getpid()
#else
#include <unistd.h>
#define CURRENT_PROCESS_ID getpid()
#endif

#include "change_kinds.h"
#include "spisor/allocation.h"
#include "check.h"
#include "scratch_directory.h"
#include "spisor/file.h"

/** A json-key change applied as runtime applies it, in its two steps, so a test can act between them. */
typedef struct two_step {
    char file[1200];
    cJSON *change;
    cJSON *record;
} two_step;

static void fresh_file(two_step *step, const char *label, const char *text) {
    char directory[1024];
    snprintf(directory, sizeof directory, RUNTIME_SCRATCH_PATH "/json-key-%d-%s", (int)CURRENT_PROCESS_ID, label);
    start_empty_directory(directory);
    snprintf(step->file, sizeof step->file, "%s/settings.json", directory);
    CHECK(spisor_replace_file(step->file, (const uint8_t *)text, strlen(text)) == SPISOR_OK);
}

static void write_file(const two_step *step, const char *text) {
    CHECK(spisor_replace_file(step->file, (const uint8_t *)text, strlen(text)) == SPISOR_OK);
}

static void file_is(const two_step *step, const char *expected, const char *label) {
    size_t length = 0;
    char *actual = (char *)spisor_read_file_reporting(step->file, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    check_text(actual, expected, label);
    spisor_memory_release(actual);
}

static void prepare(two_step *step, const char *key_json, const char *value_json) {
    step->change = cJSON_CreateObject();
    cJSON_AddStringToObject(step->change, "kind", "json-key");
    cJSON_AddStringToObject(step->change, "file", step->file);
    cJSON_AddItemToObject(step->change, "key", cJSON_Parse(key_json));
    cJSON_AddItemToObject(step->change, "value", cJSON_Parse(value_json));
    runtime_change_note note = {""};
    CHECK(runtime_change_prepare(step->change, NULL, &step->record, &note) == RUNTIME_CHANGE_DONE);
    cJSON_AddStringToObject(step->record, "kind", "json-key");
}

static void perform(two_step *step) {
    runtime_change_note note = {""};
    CHECK(step->record != NULL && runtime_change_perform(step->change, step->record, &note) == RUNTIME_CHANGE_DONE);
}

static void reverse(two_step *step, runtime_change_reversal expected) {
    runtime_change_note note = {""};
    CHECK(runtime_change_reverse(step->record, 0, &note) == expected);
    cJSON_Delete(step->change);
    cJSON_Delete(step->record);
}

static const char *const original = "{\n  \"a\": 1.50\n}\n";

static void a_member_added_between_the_reads_survives_the_reverse(void) {
    two_step step;
    fresh_file(&step, "between-reads", original);
    prepare(&step, "[\"b\"]", "2");
    const char *changed = "{\n  \"a\": 1.50,\n  \"c\": \"\\u00e9\"\n}\n";
    write_file(&step, changed);
    perform(&step);
    file_is(&step, "{\n  \"a\": 1.50,\n  \"c\": \"\\u00e9\",\n  \"b\": 2\n}\n", "edited the bytes perform read");
    reverse(&step, RUNTIME_CHANGE_REVERSED);
    file_is(&step, changed, "reversed to the bytes really edited");
}

static void a_key_that_appeared_between_the_reads_is_restored_not_deleted(void) {
    two_step step;
    fresh_file(&step, "appeared", original);
    prepare(&step, "[\"b\"]", "2");
    const char *changed = "{\n  \"a\": 1.50,\n  \"b\": 5.0\n}\n";
    write_file(&step, changed);
    perform(&step);
    file_is(&step, "{\n  \"a\": 1.50,\n  \"b\": 2\n}\n", "replaced the key that appeared");
    reverse(&step, RUNTIME_CHANGE_REVERSED);
    file_is(&step, changed, "the appeared key comes back as it was");
}

static void the_record_holds_none_of_the_users_bytes(void) {
    two_step step;
    const char *secret_file = "{\n  \"oauthAccount\": {\"token\": \"SECRET-TOKEN-0123456789\"},\n  \"theme\": \"dark\"\n}\n";
    fresh_file(&step, "no-copy", secret_file);
    prepare(&step, "[\"theme\"]", "\"light\"");
    perform(&step);
    char *record = cJSON_PrintUnformatted(step.record);
    CHECK(record != NULL && strstr(record, "SECRET-TOKEN") == NULL && strstr(record, "oauthAccount") == NULL);
    spisor_memory_release(record);
    reverse(&step, RUNTIME_CHANGE_REVERSED);
    file_is(&step, secret_file, "exact reverse from the inverse splice");
}

static void created_objects_the_user_emptied_go_on_reverse(void) {
    two_step step;
    fresh_file(&step, "emptied-created", original);
    prepare(&step, "[\"m\",\"n\",\"o\"]", "1");
    perform(&step);
    write_file(&step, "{\n  \"a\": 1.50,\n  \"m\": {\n    \"n\": {}\n  }\n}\n");
    reverse(&step, RUNTIME_CHANGE_REVERSED);
    file_is(&step, original, "the created objects are gone with the leaf");
}

static void a_file_with_a_bom_and_a_comment_line_is_edited_and_restored(void) {
    two_step step;
    const char *marked = "\xEF\xBB\xBF// note\n{\n  \"a\": 1E+5\n}\n";
    fresh_file(&step, "bom", marked);
    prepare(&step, "[\"b\"]", "true");
    perform(&step);
    file_is(&step, "\xEF\xBB\xBF// note\n{\n  \"a\": 1E+5,\n  \"b\": true\n}\n", "BOM kept");
    reverse(&step, RUNTIME_CHANGE_REVERSED);
    file_is(&step, marked, "BOM file restored");
}

static void an_inverse_that_misses_the_pre_image_is_not_trusted(void) {
    two_step step;
    fresh_file(&step, "untrusted-inverse", original);
    prepare(&step, "[\"b\"]", "2");
    perform(&step);
    cJSON_ReplaceItemInObjectCaseSensitive(step.record, "spliceAt", cJSON_CreateNumber(1));
    reverse(&step, RUNTIME_CHANGE_REVERSED);
    file_is(&step, original, "the member is removed in place instead");
}

static const char *const commented = "\xEF\xBB\xBF{\n  \"a\": 1, /* one */\n  \"list\": [1, 2,], // NOTE-0123\n}\n";

static void a_file_with_every_kind_of_comment_is_edited_and_restored(void) {
    two_step step;
    fresh_file(&step, "commented", commented);
    prepare(&step, "[\"b\"]", "2");
    perform(&step);
    file_is(&step, "\xEF\xBB\xBF{\n  \"a\": 1, /* one */\n  \"list\": [1, 2,], // NOTE-0123\n  \"b\": 2,\n}\n", "added");
    CHECK(runtime_change_is_on_disk(step.record) == RUNTIME_CHANGE_PRESENT);
    reverse(&step, RUNTIME_CHANGE_REVERSED);
    file_is(&step, commented, "added and restored");
    fresh_file(&step, "commented-value", commented);
    prepare(&step, "[\"a\"]", "2");
    perform(&step);
    reverse(&step, RUNTIME_CHANGE_REVERSED);
    file_is(&step, commented, "changed and restored");
}

/** A comment may hold a key somebody took out of use, and the record is kept longer than the file. */
static void the_record_holds_no_comment_that_stands_beside_the_member(void) {
    two_step step;
    const char *text = "{\n  \"a\": 1 // SECRET-0123\n}\n";
    fresh_file(&step, "comment-record", text);
    prepare(&step, "[\"b\"]", "2");
    perform(&step);
    file_is(&step, "{\n  \"a\": 1, // SECRET-0123\n  \"b\": 2\n}\n", "behind the comment");
    char *record = cJSON_PrintUnformatted(step.record);
    CHECK(record != NULL && strstr(record, "SECRET-0123") == NULL);
    spisor_memory_release(record);
    reverse(&step, RUNTIME_CHANGE_REVERSED);
    file_is(&step, text, "the comment and no comma are back");
}

static void a_comment_written_meanwhile_survives_the_reverse(void) {
    two_step step;
    fresh_file(&step, "comment-later", original);
    prepare(&step, "[\"m\",\"n\"]", "1");
    perform(&step);
    write_file(&step, "{\n  \"a\": 1.50,\n  \"m\": {\n    // mine\n    \"n\": 1\n  }\n}\n");
    reverse(&step, RUNTIME_CHANGE_REVERSED);
    file_is(&step, "{\n  \"a\": 1.50,\n  \"m\": {\n    // mine\n  }\n}\n", "the object with a comment stays");
}

static void expect_refused(const char *label, const char *text, const char *reason) {
    two_step step;
    runtime_change_note note = {""};
    fresh_file(&step, label, text);
    step.change = cJSON_CreateObject();
    cJSON_AddStringToObject(step.change, "kind", "json-key");
    cJSON_AddStringToObject(step.change, "file", step.file);
    cJSON_AddItemToObject(step.change, "key", cJSON_Parse("[\"b\"]"));
    cJSON_AddItemToObject(step.change, "value", cJSON_Parse("2"));
    CHECK(runtime_change_prepare(step.change, NULL, &step.record, &note) == RUNTIME_CHANGE_REFUSED);
    if (strstr(note.detail, reason) == NULL || strstr(note.detail, step.file) == NULL) {
        check_text(note.detail, reason, label);
    }
    file_is(&step, text, label);
    cJSON_Delete(step.change);
}

static void a_file_that_cannot_be_read_is_refused_by_its_reason(void) {
    expect_refused("open-comment", "{\"a\": 1 /* open }", "a comment in the file is not closed; it was left unchanged");
    expect_refused("lone-return", "{\"a\": 1 // x\r, \"c\": 2\n}", "a comment in the file holds a carriage return alone");
    expect_refused("no-value", "{\"a\": nul, // x\n}", "the file is not a readable JSON object");
    expect_refused("only-comma", "{,}", "the file is not a readable JSON object");
    expect_refused("empty-list", "{\"a\": [,]}", "the file is not a readable JSON object");
    expect_refused("two-commas", "{\"a\": [1,,]}", "the file is not a readable JSON object");
    expect_refused("no-member-value", "{\"a\":,}", "the file is not a readable JSON object");
    expect_refused("cut", "{\"a\": \"b", "the file is not a readable JSON object");
    expect_refused("cut-escape", "{\"a\": \"b\\", "the file is not a readable JSON object");
    expect_refused("only-a-comment", "// nothing\n", "the file is not a readable JSON object");
    expect_refused("a-list", "[1, /* x */]", "the file is not a readable JSON object");
}

static void expect_a_way_back(const char *label, const char *text) {
    two_step step;
    fresh_file(&step, label, text);
    prepare(&step, "[\"m\",\"n\"]", "1");
    perform(&step);
    char *changed = (char *)spisor_read_file_reporting(step.file, &(size_t){0}, &(spisor_read_outcome){SPISOR_READ_FAILED});
    char *later = changed == NULL ? NULL : spisor_memory_allocate(strlen(changed) + 2);
    CHECK(later != NULL);
    if (later != NULL) {
        strcat(strcpy(later, changed), "\n");
        write_file(&step, later);
        reverse(&step, RUNTIME_CHANGE_REVERSED);
        later[strlen(later) - 1] = '\0';
        strcat(strcpy(later, text), "\n");
        file_is(&step, later, label);
    }
    spisor_memory_release(later);
    spisor_memory_release(changed);
}

static void a_removal_leaves_the_file_as_it_was_before_the_member(void) {
    expect_a_way_back("blanks-of-a-comment", "{\n  \"a\": 1, // why a  \n  // old \t\n}\n");
    expect_a_way_back("past-every-double", "{\n  \"a\": 1e999\n}\n");
}

/** Without the member the lone carriage return behind it would stand in the comment, which readers do not agree on. */
static void a_change_whose_outcome_does_not_read_is_refused(void) {
    static const char *const text = "{\"a\": 1, // x\n\"b\": 2\r}";
    two_step step;
    runtime_change_note note = {""};
    fresh_file(&step, "outcome-unread", "{\"a\": 1}");
    prepare(&step, "[\"b\"]", "2");
    perform(&step);
    write_file(&step, text);
    CHECK(runtime_change_reverse(step.record, 0, &note) == RUNTIME_CHANGE_DRIFTED);
    CHECK(strstr(note.detail, "b in ") != NULL && strstr(note.detail, "it was left") != NULL);
    file_is(&step, text, "the file nobody could read without the member");
    cJSON_Delete(step.change);
    cJSON_Delete(step.record);
}

/** A key somebody took out of a file with comments is known to be gone, and is set again beside them. */
static void a_key_taken_out_of_a_commented_file_is_set_again(void) {
    two_step step;
    runtime_change_note note = {""};
    int out_of_memory = 0;
    fresh_file(&step, "again-commented", commented);
    prepare(&step, "[\"b\"]", "2");
    perform(&step);
    CHECK(!runtime_change_is_taken_out(step.record, &out_of_memory) && !out_of_memory);
    write_file(&step, commented);
    CHECK(runtime_change_is_taken_out(step.record, &out_of_memory) && !out_of_memory);
    CHECK(runtime_change_set_again(step.record, &note) == RUNTIME_CHANGE_DONE);
    file_is(&step, "\xEF\xBB\xBF{\n  \"a\": 1, /* one */\n  \"list\": [1, 2,], // NOTE-0123\n  \"b\": 2,\n}\n",
            "set again");
    reverse(&step, RUNTIME_CHANGE_REVERSED);
    file_is(&step, commented, "set again and restored");
}

static void a_file_nobody_can_read_is_not_set_again(void) {
    static const char *const text = "{\"a\": 1 /* open }";
    two_step step;
    runtime_change_note note = {""};
    int out_of_memory = 0;
    fresh_file(&step, "again-unread", original);
    prepare(&step, "[\"b\"]", "2");
    perform(&step);
    write_file(&step, text);
    CHECK(!runtime_change_is_taken_out(step.record, &out_of_memory) && !out_of_memory);
    CHECK(runtime_change_set_again(step.record, &note) == RUNTIME_CHANGE_REFUSED);
    CHECK(strstr(note.detail, "a comment in the file is not closed") != NULL);
    file_is(&step, text, "the file nobody could read");
    cJSON_Delete(step.change);
    cJSON_Delete(step.record);
}

static void a_value_kept_to_come_back_is_given_back_beside_comments(void) {
    two_step step;
    fresh_file(&step, "back-commented", "{\n  \"a\": 1, // one\n  \"b\": 5\n}\n");
    prepare(&step, "[\"b\"]", "2");
    perform(&step);
    write_file(&step, "{\n  \"a\": 1, // mine\n}\n");
    reverse(&step, RUNTIME_CHANGE_REVERSED);
    file_is(&step, "{\n  \"a\": 1, // mine\n  \"b\": 5,\n}\n", "the value from before is back");
}

/** Where a value stands in the place of the object, the key is gone, whatever comments are around it. */
static void a_commented_value_in_the_place_of_the_object_stays(void) {
    static const char *const text = "{\n  \"m\": false, // off\n}\n";
    two_step step;
    fresh_file(&step, "blocked-commented", original);
    prepare(&step, "[\"m\",\"n\"]", "1");
    perform(&step);
    write_file(&step, text);
    reverse(&step, RUNTIME_CHANGE_REVERSED);
    file_is(&step, text, "what stands in the place of the object");
}

int main(void) {
    a_key_taken_out_of_a_commented_file_is_set_again();
    a_file_nobody_can_read_is_not_set_again();
    a_value_kept_to_come_back_is_given_back_beside_comments();
    a_commented_value_in_the_place_of_the_object_stays();
    a_removal_leaves_the_file_as_it_was_before_the_member();
    a_change_whose_outcome_does_not_read_is_refused();
    a_file_with_every_kind_of_comment_is_edited_and_restored();
    the_record_holds_no_comment_that_stands_beside_the_member();
    a_comment_written_meanwhile_survives_the_reverse();
    a_file_that_cannot_be_read_is_refused_by_its_reason();
    an_inverse_that_misses_the_pre_image_is_not_trusted();
    a_file_with_a_bom_and_a_comment_line_is_edited_and_restored();
    a_member_added_between_the_reads_survives_the_reverse();
    a_key_that_appeared_between_the_reads_is_restored_not_deleted();
    the_record_holds_none_of_the_users_bytes();
    created_objects_the_user_emptied_go_on_reverse();
    return check_summary("json_key_change_test");
}
