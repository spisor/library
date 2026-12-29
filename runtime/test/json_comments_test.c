#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "allocation_failure.h"
#include "check.h"
#include "failure_parts.h"
#include "json_edit.h"
#include "json_reread.h"
#include "naula/json.h"
#include "spisor/allocation.h"
#include "spisor/json_allocation.h"

/**
 * @file
 * json_edit over files with comments and trailing commas: what is asked for changes, and every comment that does not stand
 * inside a removed member or a replaced value is still there, in its order and byte for byte.
 */

#define LONGEST_TEXT 512

/** `text` as strict JSON and its comments apart, read by a lexer of the test's own. */
typedef struct plain_text {
    char json[LONGEST_TEXT];
    char comments[LONGEST_TEXT];
} plain_text;

static size_t comment_length(const char *at) {
    if (at[0] == '/' && at[1] == '/') {
        return strcspn(at, "\r\n");
    }
    const char *end = at[0] == '/' && at[1] == '*' ? strstr(at + 2, "*/") : NULL;
    return end == NULL ? 0 : (size_t)(end + 2 - at);
}

static size_t string_length(const char *at) {
    size_t length = 1;
    while (at[length] != '"') {
        length += at[length] == '\\' ? 2 : 1;
    }
    return length + 1;
}

static void drop_trailing_comma(char *json, char closing) {
    size_t last = strlen(json);
    while (last > 0 && strchr(" \t\r\n", json[last - 1]) != NULL) {
        last--;
    }
    if ((closing == '}' || closing == ']') && last > 0 && json[last - 1] == ',') {
        json[last - 1] = ' ';
    }
}

static plain_text plain_of(const char *text) {
    plain_text plain = {"", ""};
    while (*text != '\0') {
        size_t comment = comment_length(text);
        size_t taken = comment > 0 ? comment : *text == '"' ? string_length(text) : 1;
        if (comment == 0) {
            drop_trailing_comma(plain.json, *text);
        }
        strncat(comment > 0 ? plain.comments : plain.json, text, taken);
        text += taken;
        if (comment > 0) {
            strcat(plain.comments, "|");
        }
    }
    return plain;
}

static cJSON *tree_of(const char *text) {
    cJSON *tree = NULL;
    const char *reason = NULL;
    naula_json_parse_keeping_last_value((const uint8_t *)text, strlen(text), &tree, &reason);
    return tree;
}

static int is_tree(const char *json, const char *expected) {
    cJSON *left = tree_of(json);
    cJSON *right = tree_of(expected);
    int same = left != NULL && right != NULL && cJSON_Compare(left, right, 1);
    cJSON_Delete(left);
    cJSON_Delete(right);
    return same;
}

/** What setting `key` to `value`, or removing it for a value of NULL, makes of text; NULL when it refuses. */
static char *edited_text(const char *text, const char *key_json, const char *value_json, int created_from) {
    cJSON *key = tree_of(key_json);
    cJSON *value = value_json == NULL ? NULL : tree_of(value_json);
    json_edit_text edited = {NULL, 0, {0, 0, 0}};
    json_edit_outcome outcome = value == NULL ? json_edit_remove(text, strlen(text), key, created_from, &edited)
                                              : json_edit_set(text, strlen(text), key, value, &edited);
    CHECK((outcome == JSON_EDIT_DONE) == (edited.bytes != NULL));
    cJSON_Delete(key);
    cJSON_Delete(value);
    return edited.bytes;
}

static void expect_set(const char *text, const char *key, const char *value, const char *expected, const char *label) {
    char *edited = edited_text(text, key, value, 0);
    check_text(edited, expected, label);
    spisor_memory_release(edited);
}

static void expect_removed(const char *text, const char *key, int created_from, const char *expected, const char *label) {
    char *edited = edited_text(text, key, NULL, created_from);
    check_text(edited, expected, label);
    spisor_memory_release(edited);
}

static void a_change_keeps_every_comment_around_the_value(void) {
    expect_set("{\n  \"a\": /* one */ 1, // why a\n  \"b\": 2, /* , } */\n}\n", "[\"a\"]", "3",
               "{\n  \"a\": /* one */ 3, // why a\n  \"b\": 2, /* , } */\n}\n", "between a key and its value and after it");
    expect_set("/* top */ {\"a\" // it's \"a\"\n: 1} // end", "[\"a\"]", "true",
               "/* top */ {\"a\" // it's \"a\"\n: true} // end", "around the document and before a colon");
    expect_set("{\"u\": \"http://x/*y*/\", \"a\": \"\\\"//\"}", "[\"a\"]", "1", "{\"u\": \"http://x/*y*/\", \"a\": 1}",
               "comment signs in strings are text");
}

static void an_added_member_leaves_a_comment_with_the_member_it_follows(void) {
    expect_set("{\n  \"a\": 1 // why a\n}\n", "[\"b\"]", "2", "{\n  \"a\": 1, // why a\n  \"b\": 2\n}\n", "a line comment");
    expect_set("{\r\n  \"a\": 1 // why a\r\n}\r\n", "[\"b\"]", "2", "{\r\n  \"a\": 1, // why a\r\n  \"b\": 2\r\n}\r\n",
               "a line comment and CRLF");
    expect_set("{\n  \"a\": 1 /* why\n a */\n}\n", "[\"b\"]", "2", "{\n  \"a\": 1 /* why\n a */,\n  \"b\": 2\n}\n",
               "a block comment");
    expect_set("{\"a\": 1 // why a\n}", "[\"b\"]", "2", "{\"a\": 1,\"b\": 2 // why a\n}", "a member on the brace's line");
    expect_set("{\n  \"a\": 1\n  // \"old\": 1\n}\n", "[\"b\"]", "2", "{\n  \"a\": 1,\n  \"b\": 2\n  // \"old\": 1\n}\n",
               "a comment on a line of its own stays below");
    expect_set("{\n  /* first */ \"a\": 1\n}\n", "[\"b\"]", "2", "{\n  /* first */ \"a\": 1,\n  \"b\": 2\n}\n",
               "a comment before the first key hides no indentation");
}

static void a_trailing_comma_stays_the_last_thing_of_the_object(void) {
    expect_set("{\n  \"a\": 1, // why a\n}\n", "[\"b\"]", "2", "{\n  \"a\": 1, // why a\n  \"b\": 2,\n}\n", "with a comment");
    expect_set("{ \"a\": 1, }", "[\"b\"]", "2", "{ \"a\": 1, \"b\": 2, }", "on one line");
    expect_set("{\n  \"a\": [1, 2, ], // list\n  \"b\": 1,\n}\n", "[\"b\"]", "2",
               "{\n  \"a\": [1, 2, ], // list\n  \"b\": 2,\n}\n", "in a list before the key");
    expect_removed("{\n  \"a\": 1,\n  \"b\": 2,\n}\n", "[\"b\"]", 0, "{\n  \"a\": 1,\n}\n", "the last member removed");
    expect_removed("{\n  \"a\": 1,\n}\n", "[\"a\"]", 0, "{}\n", "the only member removed");
}

static void a_removal_keeps_the_comments_beside_the_member(void) {
    expect_removed("{\n  \"a\": 1, // why a\n  \"b\": 2, // why b\n  \"c\": 3 // why c\n}\n", "[\"b\"]", 0,
                   "{\n  \"a\": 1, // why a\n  // why b\n  \"c\": 3 // why c\n}\n", "a member between two");
    expect_removed("{\n  \"a\": 1, // why a\n  \"b\": 2 // why b\n}\n", "[\"b\"]", 0,
                   "{\n  \"a\": 1 // why a\n  // why b\n}\n", "the last member");
    expect_removed("{\n  // why a\n  \"a\": 1, /* and */\n  \"b\": 2\n}\n", "[\"a\"]", 0,
                   "{\n  // why a\n  /* and */\n  \"b\": 2\n}\n", "the first member");
    expect_removed("{\n  \"a\": 1 // why a\n  , \"b\": 2}", "[\"b\"]", 0, "{\n  \"a\": 1 // why a\n  }",
                   "a line comment never swallows the brace");
    expect_removed("{\n  \"a\": 1, // why a  \n  \"b\": 2\n}\n", "[\"b\"]", 0, "{\n  \"a\": 1 // why a  \n}\n",
                   "the blanks a comment ends with are the comment's");
    expect_removed("{\n  \"m\": {\n    // mine\n    \"k\": 1\n  }\n}\n", "[\"m\",\"k\"]", 0,
                   "{\n  \"m\": {\n    // mine\n  }\n}\n", "an object left with a comment is not empty");
}

static void an_object_with_only_comments_takes_a_member(void) {
    expect_set("{\n  \"m\": { /* a\n b */ }\n}\n", "[\"m\",\"k\"]", "1",
               "{\n  \"m\": { /* a\n b */ \n    \"k\": 1\n  }\n}\n", "a line break inside a comment is none");
    expect_set("{ // note\n}", "[\"k\"]", "1", "{\"k\":1 // note\n}", "a file with only a comment");
}

static void what_no_reader_agrees_on_is_refused(void) {
    static const char *const refused[] = {
        "{\"a\": 1 /* open }",   "{\"a\": 1} /* open", "{\"a\": 1 / 2}",    "{\"a\": 1,, \"b\": 2}", "{,}",
        "{, \"a\": 1}",          "{\"a\": [,]}",       "{\"a\": 1 /*/ }",   "{\"a\": 1, // cut",      "{\"a\": \"cut",
        "{\"a\": 1 // x\r, \"b\": 2\n}", "{\"a\": 1",  "{\"a\" /* : 1 */}", "{\"a\": 1} # note",
    };
    for (size_t index = 0; index < sizeof refused / sizeof refused[0]; index++) {
        char *set = edited_text(refused[index], "[\"a\"]", "3", 0);
        char *added = edited_text(refused[index], "[\"z\"]", "3", 0);
        char *removed = edited_text(refused[index], "[\"a\"]", NULL, 0);
        if (set != NULL || added != NULL || removed != NULL) {
            fprintf(stderr, "changed although it cannot be read: %s\n", refused[index]);
            check_failures++;
        }
        spisor_memory_release(set);
        spisor_memory_release(added);
        spisor_memory_release(removed);
    }
}

static const char *const fillers[] = {"", " ", "\n  ", " // x, } \t\n  ", " /* \"y\": { */ ", "/* z\r\n */", "\r\n\t", " // \"\r\n"};
#define FILLER_COUNT (sizeof fillers / sizeof fillers[0])
#define GAP_COUNT 5

typedef struct layout {
    size_t gap[GAP_COUNT];
    int has_trailing_comma;
} layout;

static void write_layout(const layout *made, char *text) {
    const char *gaps[GAP_COUNT];
    for (size_t index = 0; index < GAP_COUNT; index++) {
        gaps[index] = fillers[made->gap[index]];
    }
    snprintf(text, LONGEST_TEXT, "{%s\"a\": 1%s,%s\"b\": 2%s%s%s}", gaps[0], gaps[1], gaps[2], gaps[3],
             made->has_trailing_comma ? "," : "", made->has_trailing_comma ? gaps[4] : "");
}

static int is_strict(const char *text) {
    cJSON *tree = tree_of(text);
    cJSON_Delete(tree);
    return tree != NULL;
}

/** Whether the edit made JSON of `expected` with all comments of text, and strict JSON of strict JSON; tells the first few that did not. */
static int holds(const char *text, const char *edited, const char *expected, const char *what) {
    static int told = 0;
    plain_text before = plain_of(text);
    plain_text after = plain_of(edited == NULL ? "" : edited);
    int is_held = edited != NULL && is_tree(after.json, expected) && strcmp(before.comments, after.comments) == 0 &&
                  (!is_strict(text) || is_strict(edited));
    if (!is_held && told++ < 6) {
        fprintf(stderr, "%s: <<%s>> became <<%s>>\n", what, text, edited == NULL ? "(refused)" : edited);
    }
    return is_held;
}

static int is_layout_safe(const char *text) {
    char *changed = edited_text(text, "[\"a\"]", "3", 0);
    char *first = edited_text(text, "[\"a\"]", NULL, 0);
    char *last = edited_text(text, "[\"b\"]", NULL, 0);
    char *none = first == NULL ? NULL : edited_text(first, "[\"b\"]", NULL, 0);
    char *added = edited_text(text, "[\"c\"]", "{\"d\":4}", 0);
    char *undone = added == NULL ? NULL : edited_text(added, "[\"c\",\"d\"]", NULL, 0);
    int is_safe = holds(text, changed, "{\"a\":3,\"b\":2}", "changed") && holds(text, first, "{\"b\":2}", "first removed") &&
                  holds(text, last, "{\"a\":1}", "last removed") && holds(text, none, "{}", "both removed") &&
                  holds(text, added, "{\"a\":1,\"b\":2,\"c\":{\"d\":4}}", "added") &&
                  check_text(undone, text, "added and removed");
    char *const made[] = {changed, first, last, none, added, undone};
    for (size_t index = 0; index < sizeof made / sizeof made[0]; index++) {
        spisor_memory_release(made[index]);
    }
    return is_safe;
}

static int next_layout(layout *made) {
    for (size_t index = 0; index < GAP_COUNT; index++) {
        if (++made->gap[index] < FILLER_COUNT) {
            return 1;
        }
        made->gap[index] = 0;
    }
    return made->has_trailing_comma++ == 0;
}

static void every_comment_at_every_place_survives_every_edit(void) {
    layout made = {{0}, 0};
    char text[LONGEST_TEXT];
    int unsafe = 0;
    do {
        write_layout(&made, text);
        unsafe += !is_layout_safe(text);
    } while (unsafe < 6 && next_layout(&made));
    CHECK(unsafe == 0);
}

static json_reread_answer answer_to(const char *before, const char *key_json, const char *value_json, const char *after) {
    cJSON *root = tree_of(before);
    cJSON *key = tree_of(key_json);
    cJSON *value = value_json == NULL ? NULL : tree_of(value_json);
    const json_edit_text edited = {(char *)after, strlen(after), {0, 0, 0}};
    json_reread_answer answer = value == NULL ? json_reread_removal(root, key, 0, &edited)
                                              : json_reread_set(root, key, value, &edited);
    cJSON_Delete(root);
    cJSON_Delete(key);
    cJSON_Delete(value);
    return answer;
}

static void only_an_edit_that_says_what_was_asked_for_passes(void) {
    static const char *const before = "{\"a\": 1, \"m\": {\"k\": 1}}";
    CHECK(answer_to(before, "[\"a\"]", "2", "{\"a\": 2, \"m\": {\"k\": 1}} // x") == JSON_REREAD_AS_ASKED);
    CHECK(answer_to(before, "[\"n\",\"o\"]", "2", "{\"a\": 1, \"m\": {\"k\": 1}, \"n\": {\"o\": 2}}") ==
          JSON_REREAD_AS_ASKED);
    CHECK(answer_to(before, "[\"a\"]", "2", "{\"a\": 1, \"m\": {\"k\": 1}}") == JSON_REREAD_DIFFERENT);
    CHECK(answer_to(before, "[\"a\"]", "2", "{\"a\": 2}") == JSON_REREAD_DIFFERENT);
    CHECK(answer_to(before, "[\"a\"]", "2", "{\"a\": 2, \"m\": {\"k\": 1}") == JSON_REREAD_DIFFERENT);
    CHECK(answer_to(before, "[\"m\",\"k\"]", NULL, "{\"a\": 1}") == JSON_REREAD_AS_ASKED);
    CHECK(answer_to(before, "[\"m\",\"k\"]", NULL, "{\"a\": 1, \"m\": {/* x */}}") == JSON_REREAD_AS_ASKED);
    CHECK(answer_to(before, "[\"m\",\"k\"]", NULL, before) == JSON_REREAD_DIFFERENT);
    CHECK(answer_to(before, "[\"m\",\"k\"]", NULL, "{}") == JSON_REREAD_DIFFERENT);
    CHECK(answer_to(before, "[\"a\"]", NULL, "{} // \"m\": {\"k\": 1}") == JSON_REREAD_DIFFERENT);
}

static void out_of_memory_is_told_and_leaves_nothing(allocation_failure_mode mode) {
    static const char *const text = "{\n  \"a\": 1, // why a\n  \"b\": 2 // why b\n}\n";
    cJSON *keys[2] = {tree_of("[\"c\"]"), tree_of("[\"b\"]")};
    cJSON *value = tree_of("{\"d\":4}");
    for (int is_removal = 0; is_removal < 2; is_removal++) {
        json_edit_outcome outcome;
        uint64_t allocations = 0;
        int ran_whole = 0;
        for (uint64_t attempt = 0; !ran_whole; attempt++) {
            json_edit_text edited = {NULL, 0, {0, 0, 0}};
            int64_t live = spisor_memory_live_blocks();
            fail_allocation(mode, attempt);
            outcome = is_removal ? json_edit_remove(text, strlen(text), keys[1], 0, &edited)
                                 : json_edit_set(text, strlen(text), keys[0], value, &edited);
            if (attempt == 0) {
                allocations = spisor_memory_attempts();
            } else {
                ran_whole = ends_failure_loop(is_removal ? "a removal" : "a set", attempt, allocations,
                                              spisor_memory_failed());
            }
            CHECK(outcome == (attempt == 0 || ran_whole ? JSON_EDIT_DONE : JSON_EDIT_OUT_OF_MEMORY));
            fail_allocation(mode, 0);
            CHECK((outcome == JSON_EDIT_DONE) == (edited.bytes != NULL));
            spisor_memory_release(edited.bytes);
            CHECK(spisor_memory_live_blocks() == live);
        }
        CHECK(allocations > 0);
    }
    cJSON_Delete(keys[0]);
    cJSON_Delete(keys[1]);
    cJSON_Delete(value);
}

int main(void) {
    spisor_json_use_library_allocator();
    a_change_keeps_every_comment_around_the_value();
    an_added_member_leaves_a_comment_with_the_member_it_follows();
    a_trailing_comma_stays_the_last_thing_of_the_object();
    a_removal_keeps_the_comments_beside_the_member();
    an_object_with_only_comments_takes_a_member();
    what_no_reader_agrees_on_is_refused();
    every_comment_at_every_place_survives_every_edit();
    only_an_edit_that_says_what_was_asked_for_passes();
    in_every_failure_mode(out_of_memory_is_told_and_leaves_nothing);
    return check_summary("json_comments_test");
}
