#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "asker.h"

#include <stdio.h>
#include <string.h>

#include "allocation_failure.h"
#include "allocation.h"
#include "check.h"
#include "file_times.h"
#include "pause.h"
#include "spisor/file.h"
#include "spisor/json_allocation.h"
#include "spisor/mutex.h"
#include "thread.h"

#if defined(_WIN32)
#define open_run(command) _popen(command, "rb")
#define close_run(run) _pclose(run)
#else
#define open_run(command) popen(command, "r")
#define close_run(run) pclose(run)
#endif

/** @file One question of a page: that its answer is never mixed up with an earlier one, and that it can be left. */

#define PATIENT_MILLISECONDS 60000
#define STARTED SCRATCH_PATH "/started"
#define SAY(output, errors, code) "[\"say\", \"" output "\", \"" errors "\", \"" code "\"]"
#define OUTLIVED SCRATCH_PATH "/outlived"
#define LET_GO SCRATCH_PATH "/go"
#define OUTLIVE "[\"outlive-until-go\", \"" SCRATCH_PATH "\"]"
/** Far below what a command that outlives takes. */
#define AT_ONCE_MILLISECONDS 3000
#define SAID_ON SCRATCH_PATH "/said-on"
#define SAID_ON_BESIDE SCRATCH_PATH "/said-on-beside"
#define SAY_ON "[\"say-on\", \"" SCRATCH_PATH "\"]"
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
static const spisor_program_question QUESTION = {NO_WORDS, PATIENT_MILLISECONDS, read_said, 0, 0};
static const spisor_program_question CHANGE = {NO_WORDS, PATIENT_MILLISECONDS, read_said, 1, 0};
static const spisor_program_question LASTING_QUESTION = {NO_WORDS, PATIENT_MILLISECONDS, read_said, 0, 1};
static const spisor_program_question LASTING_CHANGE = {NO_WORDS, PATIENT_MILLISECONDS, read_said, 1, 1};
static const spisor_program_question SHORT_QUESTION = {NO_WORDS, 1500, read_said, 0, 0};
static const spisor_program_question SHORT_CHANGE = {NO_WORDS, 1500, read_said, 1, 0};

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

static void wait_for_mark(const char *path) {
    double end = runtime_now_milliseconds() + PATIENT_MILLISECONDS;
    while (spisor_probe_file(path) != SPISOR_FILE_PRESENT && runtime_now_milliseconds() < end) {
        runtime_pause_milliseconds(1);
    }
    CHECK(spisor_probe_file(path) == SPISOR_FILE_PRESENT);
}

static void forget_what_outlived(void) {
    remove(OUTLIVED);
    remove(LET_GO);
}

static void let_the_command_go(void) {
    FILE *go = fopen(LET_GO, "wb");
    CHECK(go != NULL && fclose(go) == 0);
}

static void expect_the_command_to_go_on_until_let_go(void) {
    CHECK(spisor_probe_file(OUTLIVED) != SPISOR_FILE_PRESENT);
    let_the_command_go();
    wait_for_mark(OUTLIVED);
}

/** An asker of question that is running words, which mark that they started. */
static spisor_program_asker *open_running(const spisor_program_asked_place *place, const spisor_program_question *question,
                                          const char *words) {
    remove(STARTED);
    spisor_program_asker *asker = spisor_program_open_asker(place, question);
    CHECK(ask(asker, words));
    wait_for_mark(STARTED);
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
    const spisor_program_question question = {WORDS, PATIENT_MILLISECONDS, read_said, 0, 0};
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
    CHECK(!ask(asker, SAY("plum", "", "0")));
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

/** Leaves by leave a question whose command goes on, which takes no time, and waits for the command to come to its end. */
static void goes_on_without_the_asker(void (*leave)(spisor_program_asker *asker)) {
    const spisor_program_asked_place place = {GRAFT_PATH, NULL, NULL, NULL, NULL};
    forget_what_outlived();
    spisor_program_asker *asker = open_running(&place, &LASTING_QUESTION, OUTLIVE);
    double left_at = runtime_now_milliseconds();
    leave(asker);
    CHECK(runtime_now_milliseconds() - left_at < AT_ONCE_MILLISECONDS);
    expect_the_command_to_go_on_until_let_go();
}

static void ask_another_and_close(spisor_program_asker *asker) {
    spisor_program_leave_asker(asker);
    CHECK(ask(asker, SAY("plum", "", "0")));
    spisor_program_answer answer = settled(asker);
    expect_said(&answer, "plum", "asked anew while the one before goes on");
    spisor_program_free_answer(&answer);
    spisor_program_close_asker(asker);
}

static void a_command_that_goes_on_outlives_its_question(void) {
    goes_on_without_the_asker(ask_another_and_close);
    goes_on_without_the_asker(spisor_program_close_asker);
}

static void what_goes_on_can_still_say_something(void) {
    const spisor_program_asked_place place = {GRAFT_PATH, NULL, NULL, NULL, NULL};
    remove(SAID_ON);
    remove(SAID_ON_BESIDE);
    spisor_program_asker *asker = open_running(&place, &LASTING_QUESTION, SAY_ON);
    spisor_program_leave_asker(asker);
    CHECK(spisor_probe_file(SAID_ON) != SPISOR_FILE_PRESENT);
    wait_for_mark(SAID_ON);
    wait_for_mark(SAID_ON_BESIDE);
    spisor_program_close_asker(asker);
}

static void one_that_may_go_on_is_answered_as_any_other(void) {
    const spisor_program_asked_place place = {GRAFT_PATH, NULL, NULL, NULL, NULL};
    spisor_program_asker *asker = spisor_program_open_asker(&place, &LASTING_QUESTION);
    CHECK(ask(asker, SAY("plum", "", "0")));
    spisor_program_answer answer = settled(asker);
    expect_said(&answer, "plum", "one that may go on");
    spisor_program_free_answer(&answer);
    CHECK(ask(asker, SAY("", "no plums left", "1")));
    answer = settled(asker);
    expect_failed(&answer, "no plums left", "ask graft");
    spisor_program_free_answer(&answer);
    spisor_program_close_asker(asker);
}

#define LEAVE_ONE "leave-one"

/** What this test does when it is started with LEAVE_ONE: it ends while a question of its own goes on. */
static int leave_one(void) {
    const spisor_program_asked_place place = {GRAFT_PATH, NULL, NULL, NULL, NULL};
    spisor_program_close_asker(open_running(&place, &LASTING_QUESTION, OUTLIVE));
    return check_failures;
}

typedef struct read_pipe {
    FILE *output;
    bell ended;
} read_pipe;

static void read_to_the_end(void *context) {
    read_pipe *piped = context;
    while (fgetc(piped->output) != EOF) {
    }
    ring(&piped->ended);
}

/** Whether output ends while the command still waits; when it does not, lets the command go, so that it ends at all. */
static int ends_while_the_command_waits(FILE *output) {
    read_pipe piped = {output, {SPISOR_MUTEX_INIT, 0}};
    runtime_thread reader;
    if (!runtime_thread_start(&reader, read_to_the_end, &piped)) {
        fputs("no thread to read the pipe on\n", stderr);
        let_the_command_go();
        return 0;
    }
    double end = runtime_now_milliseconds() + PATIENT_MILLISECONDS;
    while (times_rung(&piped.ended) == 0 && runtime_now_milliseconds() < end) {
        runtime_pause_milliseconds(1);
    }
    int has_ended = times_rung(&piped.ended) != 0;
    if (!has_ended) {
        fputs("the output is held: the pipe of the program that left did not end while its command waits\n", stderr);
        let_the_command_go();
    }
    runtime_thread_join(&reader);
    return has_ended;
}

/** @implNote The pipe ends only once no process holds the output of the one that left, as a terminal waits for it too. */
static void what_goes_on_holds_nothing_of_the_program_that_left_it(const char *this_program) {
    char command[1024];
    CHECK((size_t)snprintf(command, sizeof command, "\"%s\" " LEAVE_ONE, this_program) < sizeof command);
    forget_what_outlived();
    FILE *output = open_run(command);
    int is_unheld = output != NULL && ends_while_the_command_waits(output);
    CHECK(is_unheld);
    CHECK(output != NULL && close_run(output) == 0);
    if (is_unheld) {
        expect_the_command_to_go_on_until_let_go();
    }
}

static void a_change_ended_for_what_it_wrote_says_to_look_again(void) {
    const spisor_program_asked_place place = {GRAFT_PATH, NULL, NULL, NULL, NULL};
    spisor_program_asker *asker = spisor_program_open_asker(&place, &LASTING_CHANGE);
    CHECK(ask(asker, "[\"flood-on\", \"160000000\"]"));
    spisor_program_answer answer = settled(asker);
    expect_failed(&answer, "wrote more than anybody reads", SPISOR_PROGRAM_LOOK_AGAIN);
    spisor_program_free_answer(&answer);
    spisor_program_close_asker(asker);
}

static void a_change_that_goes_on_says_to_look_again(void) {
    const spisor_program_asked_place place = {GRAFT_PATH, NULL, NULL, NULL, NULL};
    forget_what_outlived();
    spisor_program_asker *asker = open_running(&place, &LASTING_CHANGE, OUTLIVE);
    spisor_program_stop_asker(asker);
    spisor_program_answer answer = look(asker);
    expect_failed(&answer, "goes on by itself", SPISOR_PROGRAM_LOOK_AGAIN);
    spisor_program_free_answer(&answer);
    spisor_program_close_asker(asker);
    let_the_command_go();
    wait_for_mark(OUTLIVED);
}

static void what_was_answered_stays_after_a_stop(const spisor_program_question *question) {
    bell bell = {SPISOR_MUTEX_INIT, 0};
    const spisor_program_asked_place place = {GRAFT_PATH, NULL, NULL, &bell, ring};
    spisor_program_asker *asker = spisor_program_open_asker(&place, question);
    CHECK(ask(asker, SAY("plum", "", "0")));
    spisor_program_answer answer = settled(asker);
    spisor_program_free_answer(&answer);
    spisor_program_stop_asker(asker);
    answer = look(asker);
    expect_said(&answer, "plum", "stopped after its end");
    spisor_program_free_answer(&answer);
    spisor_program_close_asker(asker);
    CHECK(times_rung(&bell) == 1);
}

static void a_change_cut_short_says_to_look_again(void) {
    bell bell = {SPISOR_MUTEX_INIT, 0};
    const spisor_program_asked_place place = {GRAFT_PATH, NULL, NULL, &bell, ring};
    spisor_program_asker *asker = open_running(&place, &CHANGE, STAY);
    spisor_program_stop_asker(asker);
    CHECK(spisor_program_wait_for_asker(asker, 0));
    spisor_program_answer answer = look(asker);
    expect_failed(&answer, "stopped", SPISOR_PROGRAM_LOOK_AGAIN);
    spisor_program_free_answer(&answer);
    CHECK(times_rung(&bell) == 1);
    spisor_program_close_asker(asker);
    CHECK(times_rung(&bell) == 1);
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
static void answers_or_fails_without_memory(const spisor_program_question *question, allocation_failure_mode mode) {
    const spisor_program_asked_place place = {GRAFT_PATH, NULL, NULL, NULL, NULL};
    cJSON *words = cJSON_Parse(SAY("plum", "", "0"));
    int has_failed = 1;
    for (uint64_t attempt = 1; has_failed && check_failures == 0; attempt++) {
        spisor_program_answer answer;
        memset(&answer, 0, sizeof answer);
        int64_t blocks = spisor_memory_live_blocks();
        fail_allocation(mode, attempt);
        spisor_program_asker *asker = spisor_program_open_asker(&place, question);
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

int main(int count, char **arguments) {
    spisor_json_use_library_allocator();
    if (count == 2 && strcmp(arguments[1], LEAVE_ONE) == 0) {
        return leave_one();
    }
    int64_t blocks = spisor_memory_live_blocks();
    an_answer_comes_with_its_time_and_is_told();
    the_words_of_the_question_come_first();
    a_failure_keeps_the_last_answer_as_an_earlier_one();
    a_question_that_is_left_was_never_asked();
    a_change_ends_beside_a_page_that_is_left();
    a_command_that_goes_on_outlives_its_question();
    what_goes_on_holds_nothing_of_the_program_that_left_it(arguments[0]);
    what_goes_on_can_still_say_something();
    one_that_may_go_on_is_answered_as_any_other();
    a_change_ended_for_what_it_wrote_says_to_look_again();
    a_change_that_goes_on_says_to_look_again();
    what_was_answered_stays_after_a_stop(&QUESTION);
    what_was_answered_stays_after_a_stop(&CHANGE);
    a_change_cut_short_says_to_look_again();
    what_takes_too_long_has_failed();
    a_program_that_is_not_there_has_failed();
    answers_or_fails_without_memory(&QUESTION, FAIL_ONE_ALLOCATION);
    answers_or_fails_without_memory(&QUESTION, FAIL_EVERY_LATER_ALLOCATION);
    answers_or_fails_without_memory(&LASTING_QUESTION, FAIL_ONE_ALLOCATION);
    answers_or_fails_without_memory(&LASTING_QUESTION, FAIL_EVERY_LATER_ALLOCATION);
    CHECK(spisor_memory_live_blocks() == blocks);
    return check_summary("asker_test");
}
