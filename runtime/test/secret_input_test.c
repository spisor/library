#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "action_inputs.h"
#include "allocation.h"
#include "held_secrets.h"
#include "json_members.h"
#include "standard_input.h"

#if defined(__linux__)
#include <errno.h>
#endif

/**
 * @file
 * What keeps a secret an action takes off its command line: the manifest's declaration of it, the pipe that hands it
 * to the action's process, and the texts it is taken out of.
 */

#define SECRET "sk-not-a-real-key-0123456789"
#define KEYED(inputs) "{\"id\":\"p\",\"actions\":{\"set\":{\"inputs\":" inputs "}}}"

static cJSON *parsed(const char *json) {
    cJSON *value = cJSON_Parse(json);
    CHECK(value != NULL);
    return value;
}

static void expect_json(const cJSON *actual, const char *expected, const char *label) {
    char *text = cJSON_PrintUnformatted(actual);
    check_text(text, expected, label);
    cJSON_free(text);
}

static void expect_fault(const char *manifest, const char *input, const char *problem) {
    cJSON *description = parsed(manifest);
    runtime_action_input_fault fault = {NULL, NULL, NULL, NULL};
    CHECK(!runtime_are_action_inputs(description, &fault));
    check_text(fault.action, "set", "the action at fault");
    if (input != NULL) {
        check_text(fault.input, input, "the input at fault");
    }
    check_text(fault.problem, problem, "what is wrong");
    CHECK(fault.fix != NULL);
    cJSON_Delete(description);
}

static void refuses_inputs_that_do_not_say_plainly_whether_they_are_secret(void) {
    expect_fault(KEYED("[]"), NULL, "with inputs that are not a record");
    expect_fault(KEYED("{\"key\":\"secret\"}"), "key", "as something other than a record");
    expect_fault(KEYED("{\"key\":{}}"), "key", "with a type that is none of text, secret, choice and list");
    expect_fault(KEYED("{\"ok\":{\"type\":\"text\"},\"key\":{\"type\":\"Secret\"}}"), "key",
                 "with a type that is none of text, secret, choice and list");
    expect_fault(KEYED("{\"key\":{\"type\":\"secret\",\"label\":1}}"), "key", "with a label that is not text");
    expect_fault(KEYED("{\"key\":{\"type\":\"secret\",\"optional\":\"no\"}}"), "key",
                 "with an optional that is neither true nor false");
    expect_fault(KEYED("{\"key\":{\"type\":\"secret\",\"asked\":\"no\"}}"), "key",
                 "with an asked that is neither true nor false");
}

static void takes_an_action_that_declares_its_inputs_or_none(void) {
    static const char *const manifests[] = {"{\"id\":\"p\"}", "{\"id\":\"p\",\"actions\":{\"set\":{}}}", KEYED("{}"),
                                            KEYED("{\"key\":{\"type\":\"secret\",\"label\":\"Key\"},\"at\":{\"type\":\"text\"}}")};
    for (size_t index = 0; index < sizeof manifests / sizeof *manifests; index++) {
        cJSON *description = parsed(manifests[index]);
        runtime_action_input_fault fault;
        CHECK(runtime_are_action_inputs(description, &fault));
        CHECK(runtime_takes_secrets(description, "set") == (index == 3));
        cJSON_Delete(description);
    }
}

static void moves_the_secrets_alone_out_of_the_input_in_the_order_declared(void) {
    cJSON *description = parsed(KEYED("{\"second\":{\"type\":\"secret\"},\"at\":{\"type\":\"text\"},\"first\":{\"type\":\"secret\"}}"));
    cJSON *input = parsed("{\"first\":\"1\",\"at\":\"here\",\"second\":\"2\"}");
    cJSON *secrets = runtime_take_secret_inputs(description, "set", input);
    expect_json(secrets, "{\"second\":\"2\",\"first\":\"1\"}", "the secrets");
    expect_json(input, "{\"at\":\"here\"}", "what is left");
    cJSON_Delete(secrets);
    cJSON_Delete(input);
    cJSON_Delete(description);
}

static void hands_a_child_the_secrets_and_then_the_end(void) {
    cJSON *refusal = NULL;
    hand_over("{\"key\":\"" SECRET "\",\"other\":\"two\\nlines \\u00fc\"}");
    cJSON *secrets = runtime_read_secret_pipe(&refusal);
    CHECK(refusal == NULL);
    expect_json(secrets, "{\"key\":\"" SECRET "\",\"other\":\"two\\nlines \xc3\xbc\"}", "the secrets handed over");
    cJSON_Delete(secrets);
    hand_over_nothing();
}

static cJSON *secret_of(size_t length) {
    char *value = spisor_memory_allocate(length + 1);
    memset(value, 'k', length);
    value[length] = 0;
    cJSON *secrets = cJSON_CreateObject();
    cJSON_AddStringToObject(secrets, "key", value);
    spisor_memory_release(value);
    return secrets;
}

static void hands_over_the_longest_secrets_whole_and_refuses_longer_ones(void) {
    cJSON *refusal = NULL;
    runtime_secret_pipe pipe;
    cJSON *longest = secret_of(RUNTIME_SECRETS_LIMIT - 64);
    CHECK(runtime_open_secret_pipe(longest, &pipe, &refusal));
    read_from_pipe(&pipe);
    cJSON *read = runtime_read_secret_pipe(&refusal);
    CHECK(cJSON_Compare(read, longest, 1));
    cJSON *longer = secret_of(RUNTIME_SECRETS_LIMIT + 64);
    CHECK(!runtime_open_secret_pipe(longer, &pipe, &refusal));
    check_text(runtime_json_text(refusal, "message"),
               "the secrets given to the action are longer than 65536 bytes together", "a secret too long");
    cJSON_Delete(refusal);
    cJSON_Delete(longer);
    cJSON_Delete(read);
    cJSON_Delete(longest);
    hand_over_nothing();
}

static void expect_not_handed(const char *label) {
    cJSON *refusal = NULL;
    CHECK(runtime_read_secret_pipe(&refusal) == NULL);
    check_text(runtime_json_text(refusal, "message"),
               "the action takes a secret, and none was handed to it through its standard input", label);
    cJSON_Delete(refusal);
}

static void takes_no_secret_from_a_standard_input_that_was_not_handed_over(void) {
    hand_over_nothing();
    expect_not_handed("the null device");
    hand_over("{\"key\":1}");
    expect_not_handed("a value that is no text");
    hand_over_nothing();
}

#if defined(__linux__)
/** Every process of the user may open another's pipe through /proc, and no one a socket. */
static void lets_no_other_process_open_the_pipe_through_proc(void) {
    cJSON *secrets = parsed("{\"key\":\"" SECRET "\"}");
    cJSON *refusal = NULL;
    runtime_secret_pipe pipe;
    char path[64];
    CHECK(runtime_open_secret_pipe(secrets, &pipe, &refusal));
    snprintf(path, sizeof path, "/proc/self/fd/%d", pipe.read_end);
    CHECK(open(path, O_RDONLY) < 0 && errno == ENXIO);
    runtime_close_secret_pipe(&pipe);
    cJSON_Delete(secrets);
}
#endif

static void expect_hidden(const char *text, const char *secrets_json, const char *expected) {
    cJSON *secrets = parsed(secrets_json);
    char *hidden = runtime_text_without(text, secrets);
    check_text(hidden, expected, "the text without its secrets");
    spisor_memory_release(hidden);
    cJSON_Delete(secrets);
}

static void takes_a_secret_out_of_a_text_as_it_stands_and_as_json_writes_it(void) {
    expect_hidden("401 for " SECRET ", " SECRET, "{\"key\":\"" SECRET "\"}", "401 for <key>, <key>");
    expect_hidden("{\"at\":\"a\\\"quoted\\\\one\"}", "{\"key\":\"a\\\"quoted\\\\one\"}", "{\"at\":\"<key>\"}");
    expect_hidden("nothing here", "{\"key\":\"" SECRET "\"}", "nothing here");
    expect_hidden("asked with sk-abcdefgh-LONGTAIL and sk-abcdefgh",
                  "{\"user\":\"sk-abcdefgh\",\"key\":\"sk-abcdefgh-LONGTAIL\"}", "asked with <key> and <user>");
    expect_hidden("sk-abcdefgh-LONGTAIL", "{\"key\":\"sk-abcdefgh-LONGTAIL\",\"user\":\"sk-abcdefgh\"}", "<key>");
    expect_hidden("12345678 87654321", "{\"a\":\"87654321\",\"b\":\"12345678\"}", "<b> <a>");
    expect_hidden("a short one", "{\"key\":\"short\"}", "a short one");
    runtime_hold_secrets(parsed("{\"key\":\"" SECRET "\"}"));
    char *hidden = runtime_text_without_held_secrets("it was " SECRET);
    check_text(hidden, "it was <key>", "a secret held");
    spisor_memory_release(hidden);
    runtime_forget_held_secrets();
    hidden = runtime_text_without_held_secrets("it was " SECRET);
    check_text(hidden, "it was " SECRET, "a secret forgotten");
    spisor_memory_release(hidden);
}

int main(void) {
    refuses_inputs_that_do_not_say_plainly_whether_they_are_secret();
    takes_an_action_that_declares_its_inputs_or_none();
    moves_the_secrets_alone_out_of_the_input_in_the_order_declared();
    hands_a_child_the_secrets_and_then_the_end();
    hands_over_the_longest_secrets_whole_and_refuses_longer_ones();
    takes_no_secret_from_a_standard_input_that_was_not_handed_over();
#if defined(__linux__)
    lets_no_other_process_open_the_pipe_through_proc();
#endif
    takes_a_secret_out_of_a_text_as_it_stands_and_as_json_writes_it();
    return check_summary("secret_input_test");
}
