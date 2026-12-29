#include "program/asker.h"

#include <string.h>

#include "cli/refusal.h"
#include "file_times.h"
#include "spisor/allocation.h"
#include "spisor/mutex.h"
#include "thread.h"

#define MOST_BYTES ((size_t)8 * 1024 * 1024)

/** @implNote `lock` holds `known` and the two ends alone: the rest is the asking thread's, or the runner's while it runs. */
struct spisor_program_asker {
    const spisor_program_asked_place *place;
    const spisor_program_question *question;
    spisor_mutex lock;
    runtime_condition is_settled;
    spisor_program_answer known;
    int is_left;
    int is_stopped;
    int is_started;
    runtime_thread runner;
    cli_quiet_stop *stop;
    cJSON *arguments;
};

spisor_program_asker *spisor_program_open_asker(const spisor_program_asked_place *place,
                                                const spisor_program_question *question) {
    static const spisor_mutex UNHELD = SPISOR_MUTEX_INIT;
    spisor_program_asker *asker = spisor_memory_allocate_zeroed(1, sizeof *asker);
    if (asker != NULL) {
        asker->place = place;
        asker->question = question;
        asker->lock = UNHELD;
        runtime_condition_init(&asker->is_settled);
    }
    return asker;
}

void spisor_program_free_answer(spisor_program_answer *answer) {
    cJSON_Delete(answer->value);
    cJSON_Delete(answer->refusal);
    cJSON_Delete(answer->earlier);
    memset(answer, 0, sizeof *answer);
}

/** Puts the value there was behind what comes now, or drops one that must not be kept. The lock is held. */
static void set_value_aside(spisor_program_answer *known, int is_kept) {
    if (known->value != NULL && is_kept) {
        cJSON_Delete(known->earlier);
        known->earlier = known->value;
        known->earlier_at = known->answered_at;
    } else {
        cJSON_Delete(known->value);
    }
    known->value = NULL;
    known->answered_at = 0;
    cJSON_Delete(known->refusal);
    known->refusal = NULL;
}

static void set_answered(spisor_program_answer *known, cJSON *value) {
    cJSON_Delete(known->earlier);
    known->earlier = NULL;
    known->earlier_at = 0;
    known->value = value;
    known->answered_at = (int64_t)runtime_now_milliseconds();
    known->state = SPISOR_PROGRAM_ANSWERED;
}

/** Takes value or refusal, either NULL, as what came of the run; 0 when it was left, and nobody wants it. */
static int settle(spisor_program_asker *asker, cJSON *value, cJSON *refusal) {
    spisor_mutex_lock(&asker->lock);
    int is_left = asker->is_left;
    if (!is_left && value != NULL) {
        set_answered(&asker->known, value);
    } else if (!is_left) {
        asker->known.refusal = refusal;
        asker->known.state = SPISOR_PROGRAM_ASKING_FAILED;
    }
    runtime_condition_wake_all(&asker->is_settled);
    spisor_mutex_unlock(&asker->lock);
    if (is_left || value != NULL) {
        cJSON_Delete(refusal);
    }
    if (is_left) {
        cJSON_Delete(value);
    }
    return !is_left;
}

static int is_stopped(spisor_program_asker *asker) {
    spisor_mutex_lock(&asker->lock);
    int is_stopped = asker->is_stopped;
    spisor_mutex_unlock(&asker->lock);
    return is_stopped;
}

/** refusal, why the run from started_at on gave no answer, with the way out of a change that was cut short. */
static cJSON *refusal_of_run(spisor_program_asker *asker, cJSON *refusal, double started_at) {
    unsigned most = asker->question->timeout_milliseconds;
    int is_cut_short = is_stopped(asker) || (most != 0 && runtime_clock_milliseconds() - started_at >= most);
    if (!asker->question->is_change || !is_cut_short || refusal == NULL) {
        return refusal;
    }
    const char *message = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(refusal, "message"));
    cJSON *changed = cli_refusal(&message, 1, SPISOR_PROGRAM_LOOK_AGAIN);
    cJSON_Delete(refusal);
    return changed;
}

static void run_question(void *argument) {
    spisor_program_asker *asker = argument;
    const spisor_program_asked_place *place = asker->place;
    cli_quiet_run run = {.executable = place->binary,
                         .arguments = asker->arguments,
                         .environment = place->environment,
                         .directory = place->directory,
                         .timeout_milliseconds = asker->question->timeout_milliseconds,
                         .most_bytes = MOST_BYTES,
                         .stop = asker->stop,
                         .may_be_left = asker->question->goes_on};
    double started_at = runtime_clock_milliseconds();
    cli_quiet_answer said;
    cJSON *refusal = NULL;
    cJSON *value = NULL;
    if (cli_run_quietly(&run, &said, &refusal)) {
        value = asker->question->read(place, &said, &refusal);
        cli_free_quiet_answer(&said);
    } else {
        refusal = refusal_of_run(asker, refusal, started_at);
    }
    if (settle(asker, value, refusal) && place->changed != NULL) {
        place->changed(place->context);
    }
}

/** Waits for the runner's end and frees what its run held. */
static void end_run(spisor_program_asker *asker) {
    if (asker->is_started) {
        runtime_thread_join(&asker->runner);
        asker->is_started = 0;
    }
    cli_free_quiet_stop(asker->stop);
    asker->stop = NULL;
    cJSON_Delete(asker->arguments);
    asker->arguments = NULL;
}

static int add_text(cJSON *list, const char *text) {
    cJSON *item = cJSON_CreateString(text);
    if (item != NULL && cJSON_AddItemToArray(list, item)) {
        return 1;
    }
    cJSON_Delete(item);
    return 0;
}

static cJSON *arguments_of(const spisor_program_question *question, const cJSON *more) {
    cJSON *arguments = cJSON_CreateArray();
    int is_whole = arguments != NULL;
    for (const char *const *word = question->words; is_whole && *word != NULL; word++) {
        is_whole = add_text(arguments, *word);
    }
    const cJSON *item;
    cJSON_ArrayForEach(item, more) {
        is_whole = is_whole && add_text(arguments, cJSON_GetStringValue(item));
    }
    if (!is_whole) {
        cJSON_Delete(arguments);
        return NULL;
    }
    return arguments;
}

static int is_asking(spisor_program_asker *asker) {
    spisor_mutex_lock(&asker->lock);
    int is_asking = asker->known.state == SPISOR_PROGRAM_ASKING;
    spisor_mutex_unlock(&asker->lock);
    return is_asking;
}

static void set_asking(spisor_program_asker *asker) {
    spisor_mutex_lock(&asker->lock);
    set_value_aside(&asker->known, !asker->question->is_change);
    asker->known.state = SPISOR_PROGRAM_ASKING;
    asker->known.asked_at = (int64_t)runtime_now_milliseconds();
    asker->is_left = 0;
    asker->is_stopped = 0;
    spisor_mutex_unlock(&asker->lock);
}

static cJSON *no_thread_refusal(void) {
    const char *message = "the system started no thread to ask on";
    return cli_refusal(&message, 1, "close other programs, then ask again");
}

int spisor_program_ask(spisor_program_asker *asker, const cJSON *more) {
    if (is_asking(asker)) {
        return 0;
    }
    end_run(asker);
    set_asking(asker);
    asker->arguments = arguments_of(asker->question, more);
    asker->stop = cli_open_quiet_stop();
    if (asker->arguments == NULL || asker->stop == NULL) {
        settle(asker, NULL, NULL);
        return 1;
    }
    asker->is_started = runtime_thread_start(&asker->runner, run_question, asker);
    if (!asker->is_started) {
        settle(asker, NULL, no_thread_refusal());
    }
    return 1;
}

static cJSON *copy_of(const cJSON *value, int *is_whole) {
    cJSON *copy = value == NULL ? NULL : cJSON_Duplicate(value, 1);
    *is_whole = *is_whole && (value == NULL || copy != NULL);
    return copy;
}

int spisor_program_look_at_answer(spisor_program_asker *asker, spisor_program_answer *answer) {
    int is_whole = 1;
    spisor_mutex_lock(&asker->lock);
    *answer = asker->known;
    answer->value = copy_of(asker->known.value, &is_whole);
    answer->refusal = copy_of(asker->known.refusal, &is_whole);
    answer->earlier = copy_of(asker->known.earlier, &is_whole);
    spisor_mutex_unlock(&asker->lock);
    if (!is_whole) {
        spisor_program_free_answer(answer);
    }
    return is_whole;
}

/**
 * Ends the run there is, or lets its command go on without it; what then becomes of it is told by is_left and is_stopped,
 * which the caller has set.
 */
static void cut_short(spisor_program_asker *asker) {
    if (asker->stop != NULL && asker->question->goes_on) {
        cli_leave_quiet_run(asker->stop);
    } else if (asker->stop != NULL) {
        cli_request_quiet_stop(asker->stop);
    }
    end_run(asker);
}

static void leave_question(spisor_program_asker *asker) {
    spisor_mutex_lock(&asker->lock);
    asker->is_left = asker->known.state == SPISOR_PROGRAM_ASKING;
    if (asker->is_left) {
        asker->known.state = SPISOR_PROGRAM_NOT_ASKED;
        asker->known.asked_at = 0;
    }
    spisor_mutex_unlock(&asker->lock);
    cut_short(asker);
}

static void stop_change(spisor_program_asker *asker) {
    spisor_mutex_lock(&asker->lock);
    asker->is_stopped = 1;
    spisor_mutex_unlock(&asker->lock);
    cut_short(asker);
}

void spisor_program_leave_asker(spisor_program_asker *asker) {
    if (!asker->question->is_change) {
        leave_question(asker);
    }
}

int spisor_program_wait_for_asker(spisor_program_asker *asker, unsigned milliseconds) {
    double end = runtime_clock_milliseconds() + milliseconds;
    double left = milliseconds;
    spisor_mutex_lock(&asker->lock);
    while (asker->known.state == SPISOR_PROGRAM_ASKING && left > 0) {
        runtime_condition_wait_for(&asker->is_settled, &asker->lock, left);
        left = end - runtime_clock_milliseconds();
    }
    int is_over = asker->known.state != SPISOR_PROGRAM_ASKING;
    spisor_mutex_unlock(&asker->lock);
    return is_over;
}

void spisor_program_stop_asker(spisor_program_asker *asker) {
    if (asker->question->is_change) {
        stop_change(asker);
    } else {
        leave_question(asker);
    }
}

void spisor_program_close_asker(spisor_program_asker *asker) {
    if (asker == NULL) {
        return;
    }
    spisor_program_stop_asker(asker);
    spisor_program_free_answer(&asker->known);
    runtime_condition_destroy(&asker->is_settled);
    spisor_memory_release(asker);
}
