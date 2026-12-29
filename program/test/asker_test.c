#include "asker.h"

#include <stdio.h>
#include <string.h>

#include "allocation_failure.h"
#include "allocation.h"
#include "check.h"
#include "file_times.h"
#include "spisor/file.h"
#include "spisor/json_allocation.h"
#include "spisor/mutex.h"

/** @file One question of a page: that its answer is never mixed up with an earlier one, and that it can be left. */

#define PATIENT_MILLISECONDS 60000
#define STARTED SCRATCH_PATH "/started"
#define SAY(output, errors, code) "[\"say\", \"" output "\", \"" errors "\", \"" code "\"]"
#define STAY "[\"stay\", \"" SCRATCH_PATH "\"]"
#define SAY_LATE "[\"say-late\", \"" SCRATCH_PATH "\", \"3\"]"

typedef struct bell {
    spisor_mutex lock;
    int rung;
} bell;

static void ring(void *context) {
    bell *bell = context;
    spisor_mutex_lock(&bell->lock);
    bell->rung++;
    spisor_mutex_unlock(&bell->lock);
}

static int times_rung(bell *bell) {
    spisor_mutex_lock(&bell->lock);
    int rung = bell->rung;
    spisor_mutex_unlock(&bell->lock);
    return rung;
}

static cJSON *read_said(const spisor_program_asked_place *place, const cli_quiet_answer *said, cJSON **refusal) {
    CHECK(strcmp(place->binary, GRAFT_PATH) == 0);
    if (said->exit_code == 0) {
        return cJSON_CreateString(said->output);
    }
    *refusal = cJSON_CreateObject();
    cJSON_AddStringToObject(*refusal, "message", said->errors);
    cJSON_AddStringToObject(*refusal, "fix", "ask graft");
    return NULL;
}

static const char *const NO_WORDS[] = {NULL};
static const spisor_program_question QUESTION = {NO_WORDS, PATIENT_MILLISECONDS, read_said, 0};
static const spisor_program_question CHANGE = {NO_WORDS, PATIENT_MILLISECONDS, read_said, 1};
static const spisor_program_question SHORT_QUESTION = {NO_WORDS, 1500, read_said, 0};
static const spisor_program_question SHORT_CHANGE = {NO_WORDS, 1500, read_said, 1};

static int ask(spisor_program_asker *asker, const char *words) {
    cJSON *more = cJSON_Parse(words);
    int is_asked = spisor_program_ask(asker, more);
    cJSON_Delete(more);
    return is_asked;
}

static spisor_program_answer look(spisor_program_asker *asker) {
    spisor_program_answer answer;
    CHECK(spisor_program_look_at_answer(asker, &answer));
    return answer;
}

static spisor_program_answer settled(spisor_program_asker *asker) {
    CHECK(spisor_program_wait_for_asker(asker, PATIENT_MILLISECONDS));
    return look(asker);
}

static void expect_said(const spisor_program_answer *answer, const char *said, const char *label) {
    const char *value = cJSON_GetStringValue(answer->value);
    CHECK(answer->state == SPISOR_PROGRAM_ANSWERED && answer->refusal == NULL);
    check_text(value == NULL ? "(none)" : value, said, label);
}

static void expect_failed(const spisor_program_answer *answer, const char *said, const char *fix) {
    const char *message = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(answer->refusal, "message"));
    const char *told = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(answer->refusal, "fix"));
    CHECK(answer->state == SPISOR_PROGRAM_ASKING_FAILED && answer->value == NULL && answer->answered_at == 0);
    if (message == NULL || strstr(message, said) == NULL) {
        check_text(message == NULL ? "(none)" : message, said, "the failure");
    }
    CHECK(fix == NULL || (told != NULL && strcmp(told, fix) == 0));
}

static void wait_until_started(void) {
    double end = runtime_now_milliseconds() + PATIENT_MILLISECONDS;
    while (spisor_probe_file(STARTED) != SPISOR_FILE_PRESENT && runtime_now_milliseconds() < end) {
    }
    CHECK(spisor_probe_file(STARTED) == SPISOR_FILE_PRESENT);
}

/** An asker of question that is running words, which mark that they started. */
static spisor_program_asker *open_running(const spisor_program_asked_place *place, const spisor_program_question *question,
                                          const char *words) {
    remove(STARTED);
    spisor_program_asker *asker = spisor_program_open_asker(place, question);
    CHECK(ask(asker, words));
    wait_until_started();
    return asker;
}

static void an_answer_comes_with_its_time_and_is_told(void) {
    bell bell = {SPISOR_MUTEX_INIT, 0};
    const spisor_program_asked_place place = {GRAFT_PATH, NULL, NULL, &bell, ring};
    spisor_program_asker *asker = spisor_program_open_asker(&place, &QUESTION);
    spisor_program_answer answer = look(asker);
    CHECK(answer.state == SPISOR_PROGRAM_NOT_ASKED && answer.value == NULL && answer.asked_at == 0);
    CHECK(ask(asker, SAY("plum", "", "0")));
    answer = settled(asker);
    expect_said(&answer, "plum", "the first answer");
    CHECK(answer.asked_at > 1700000000000 && answer.answered_at >= answer.asked_at && answer.earlier == NULL);
    spisor_program_free_answer(&answer);
    spisor_program_close_asker(asker);
    CHECK(times_rung(&bell) == 1);
}

static void the_words_of_the_question_come_first(void) {
    static const char *const WORDS[] = {"say", "pear", NULL};
    const spisor_program_question question = {WORDS, PATIENT_MILLISECONDS, read_said, 0};
    const spisor_program_asked_place place = {GRAFT_PATH, NULL, NULL, NULL, NULL};
    spisor_program_asker *asker = spisor_program_open_asker(&place, &question);
    CHECK(ask(asker, "[\"\", \"0\"]"));
    spisor_program_answer answer = settled(asker);
    expect_said(&answer, "pear", "words of its own and more");
    spisor_program_free_answer(&answer);
    spisor_program_close_asker(asker);
}

static void a_failure_keeps_the_last_answer_as_an_earlier_one(void) {
    const spisor_program_asked_place place = {GRAFT_PATH, NULL, NULL, NULL, NULL};
    spisor_program_asker *asker = spisor_program_open_asker(&place, &QUESTION);
    CHECK(ask(asker, SAY("plum", "", "0")));
    spisor_program_answer first = settled(asker);
    for (int times = 0; times < 2; times++) {
        CHECK(ask(asker, SAY("", "no plums left", "1")));
        spisor_program_answer second = settled(asker);
        expect_failed(&second, "no plums left", "ask graft");
        CHECK(second.earlier != NULL && second.earlier_at == first.answered_at);
        spisor_program_free_answer(&second);
    }
    CHECK(ask(asker, SAY("pear", "", "0")));
    spisor_program_answer third = settled(asker);
    expect_said(&third, "pear", "after a failure");
    CHECK(third.earlier == NULL && third.earlier_at == 0);
    spisor_program_free_answer(&third);
    spisor_program_free_answer(&first);
    spisor_program_close_asker(asker);
}

static void a_question_that_is_left_was_never_asked(void) {
    bell bell = {SPISOR_MUTEX_INIT, 0};
    const spisor_program_asked_place place = {GRAFT_PATH, NULL, NULL, &bell, ring};
    spisor_program_asker *asker = open_running(&place, &QUESTION, STAY);
    CHECK(!ask(asker, SAY("plum", "", "0")));
    spisor_program_answer answer = look(asker);
    CHECK(answer.state == SPISOR_PROGRAM_ASKING && answer.value == NULL && answer.asked_at != 0);
    spisor_program_free_answer(&answer);
    spisor_program_leave_asker(asker);
    answer = look(asker);
    CHECK(answer.state == SPISOR_PROGRAM_NOT_ASKED && answer.refusal == NULL && answer.asked_at == 0);
    CHECK(times_rung(&bell) == 0);
    CHECK(ask(asker, SAY("plum", "", "0")));
    answer = settled(asker);
    expect_said(&answer, "plum", "asked anew");
    spisor_program_free_answer(&answer);
    spisor_program_close_asker(asker);
}

static void a_change_ends_beside_a_page_that_is_left(void) {
    bell bell = {SPISOR_MUTEX_INIT, 0};
    const spisor_program_asked_place place = {GRAFT_PATH, NULL, NULL, &bell, ring};
    spisor_program_asker *asker = open_running(&place, &CHANGE, SAY_LATE);
    spisor_program_leave_asker(asker);
    CHECK(!spisor_program_wait_for_asker(asker, 0));
    spisor_program_answer answer = settled(asker);
    expect_said(&answer, "aaa", "a change beside a page that is left");
    spisor_program_free_answer(&answer);
    CHECK(ask(asker, STAY));
    answer = look(asker);
    CHECK(answer.earlier == NULL && answer.earlier_at == 0);
    spisor_program_free_answer(&answer);
    spisor_program_close_asker(asker);
    CHECK(times_rung(&bell) == 2);
}

static void a_change_cut_short_says_to_look_again(void) {
    const spisor_program_asked_place place = {GRAFT_PATH, NULL, NULL, NULL, NULL};
    spisor_program_asker *asker = open_running(&place, &CHANGE, STAY);
    spisor_program_stop_asker(asker);
    CHECK(spisor_program_wait_for_asker(asker, 0));
    spisor_program_answer answer = look(asker);
    expect_failed(&answer, "stopped", SPISOR_PROGRAM_LOOK_AGAIN);
    spisor_program_free_answer(&answer);
    spisor_program_close_asker(asker);
}

static void what_takes_too_long_has_failed(void) {
    const spisor_program_asked_place place = {GRAFT_PATH, NULL, NULL, NULL, NULL};
    spisor_program_asker *question = open_running(&place, &SHORT_QUESTION, STAY);
    spisor_program_answer answer = settled(question);
    const cJSON *fix = cJSON_GetObjectItemCaseSensitive(answer.refusal, "fix");
    expect_failed(&answer, "took longer than 1500 ms", NULL);
    CHECK(cJSON_IsString(fix) && strcmp(fix->valuestring, SPISOR_PROGRAM_LOOK_AGAIN) != 0);
    spisor_program_free_answer(&answer);
    spisor_program_close_asker(question);
    spisor_program_asker *change = open_running(&place, &SHORT_CHANGE, STAY);
    answer = settled(change);
    expect_failed(&answer, "took longer than 1500 ms", SPISOR_PROGRAM_LOOK_AGAIN);
    spisor_program_free_answer(&answer);
    spisor_program_close_asker(change);
}

static void a_program_that_is_not_there_has_failed(void) {
    const spisor_program_asked_place place = {SCRATCH_PATH "/nowhere.exe", NULL, NULL, NULL, NULL};
    spisor_program_asker *asker = spisor_program_open_asker(&place, &QUESTION);
    CHECK(ask(asker, SAY("plum", "", "0")));
    spisor_program_answer answer = settled(asker);
    expect_failed(&answer, "nowhere", NULL);
    spisor_program_free_answer(&answer);
    spisor_program_close_asker(asker);
    spisor_program_close_asker(NULL);
}

/** Fails each allocation in turn: the question is answered, or has failed or was never opened, and nothing is left. */
static void answers_or_fails_without_memory(allocation_failure_mode mode) {
    const spisor_program_asked_place place = {GRAFT_PATH, NULL, NULL, NULL, NULL};
    cJSON *words = cJSON_Parse(SAY("plum", "", "0"));
    int has_failed = 1;
    for (uint64_t attempt = 1; has_failed && check_failures == 0; attempt++) {
        spisor_program_answer answer;
        memset(&answer, 0, sizeof answer);
        int64_t blocks = spisor_memory_live_blocks();
        fail_allocation(mode, attempt);
        spisor_program_asker *asker = spisor_program_open_asker(&place, &QUESTION);
        if (asker != NULL) {
            spisor_program_ask(asker, words);
            spisor_program_wait_for_asker(asker, PATIENT_MILLISECONDS);
        }
        int is_known = asker != NULL && spisor_program_look_at_answer(asker, &answer);
        has_failed = spisor_memory_failed();
        spisor_memory_fail_at(0);
        CHECK(has_failed || (is_known && answer.state == SPISOR_PROGRAM_ANSWERED));
        CHECK(!is_known || answer.state == SPISOR_PROGRAM_ANSWERED || answer.state == SPISOR_PROGRAM_ASKING_FAILED);
        spisor_program_free_answer(&answer);
        spisor_program_close_asker(asker);
        CHECK(spisor_memory_live_blocks() == blocks);
    }
    cJSON_Delete(words);
}

int main(void) {
    spisor_json_use_library_allocator();
    int64_t blocks = spisor_memory_live_blocks();
    an_answer_comes_with_its_time_and_is_told();
    the_words_of_the_question_come_first();
    a_failure_keeps_the_last_answer_as_an_earlier_one();
    a_question_that_is_left_was_never_asked();
    a_change_ends_beside_a_page_that_is_left();
    a_change_cut_short_says_to_look_again();
    what_takes_too_long_has_failed();
    a_program_that_is_not_there_has_failed();
    answers_or_fails_without_memory(FAIL_ONE_ALLOCATION);
    answers_or_fails_without_memory(FAIL_EVERY_LATER_ALLOCATION);
    CHECK(spisor_memory_live_blocks() == blocks);
    return check_summary("asker_test");
}
